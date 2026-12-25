#!/usr/bin/env python3
"""Exercise UBD recovery on a dedicated, bounded Linux tmpfs."""
import argparse
import os
from pathlib import Path
import re
import secrets
import selectors
import subprocess
import tempfile
import time

parser = argparse.ArgumentParser(description=__doc__)
for arg in ('runner', 'library', 'volume', 'log'):
    parser.add_argument(arg, type=Path)
args = parser.parse_args()
volume = args.volume.resolve()
fs = os.statvfs(volume)
if (not volume.is_mount() or volume == Path('/dev/shm') or any(volume.iterdir()) or
        subprocess.check_output(['stat', '-f', '-c', '%T', volume], text=True).strip() != 'tmpfs' or
        fs.f_blocks * fs.f_frsize != 64 * 1024**2):
    parser.error('supply an empty dedicated 64 MiB tmpfs mount')

nonce = secrets.token_hex(8)
guest_file = '/data/pressure-' + nonce
with tempfile.TemporaryDirectory(dir=volume) as disks, args.log.open('wb', buffering=0) as log:
    digest = None
    for boot in range(2):
        with subprocess.Popen([args.runner, args.library], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, bufsize=0,
                              env={**os.environ, 'HARMOSAIL_DATA_DIR': disks}) as proc, selectors.DefaultSelector() as poll:
            poll.register(proc.stdout, selectors.EVENT_READ)
            data = bytearray()

            def wait(pattern, offset=0, timeout=90):
                deadline = time.monotonic() + timeout
                while time.monotonic() < deadline:
                    match = re.search(pattern, data[offset:].replace(b'\x1b[6n', b''), re.M)
                    if match:
                        return match
                    if poll.select(.5):
                        chunk = os.read(proc.stdout.fileno(), 32768)
                        if not chunk:
                            break
                        data.extend(chunk)
                        log.write(chunk)
                raise RuntimeError(f'missing {pattern!r}: '+data[-1600:].decode(errors='replace'))

            def submit(line):
                offset = len(data)
                proc.stdin.write((line+'\n').encode())
                return offset

            try:
                wait(rb'Alpine Linux 3\.24\.2 on aarch64')
                wait(rb'# $')
                if boot == 0:
                    offset = submit('echo 8 > /proc/sys/kernel/printk && sync && echo ready-'+nonce)
                    wait(b'^ready-'+nonce.encode()+rb'\r?$', offset)
                    ballast = Path(disks)/'host-ballast'
                    with ballast.open('xb') as file:
                        space = os.statvfs(volume)
                        os.posix_fallocate(file.fileno(), 0, space.f_bavail * space.f_frsize)
                        if os.statvfs(volume).f_bavail:
                            raise RuntimeError('private volume did not fill')
                    offset = submit(f'dd if=/dev/urandom of={guest_file} bs=4096 count=64 && sync && sha256sum {guest_file}')
                    wait(rb'host storage is full; holding I/O until it has room', offset)
                    ballast.unlink()
                    wait(rb'host storage has room again after [0-9]+ ms; I/O resumed', offset)
                else:
                    offset = submit('sha256sum '+guest_file)
                match = wait(rb'^([0-9a-f]{64})  '+guest_file.encode()+rb'\r?$', offset)
                if boot == 1 and match[1] != digest:
                    raise RuntimeError('the guest read different file contents after reboot')
                digest = match[1]
                submit('reboot -f')
                if proc.wait(timeout=60) != 1:
                    raise RuntimeError('guest did not request a reboot')
            finally:
                proc.kill()
print('UBD resumed after ENOSPC; SHA-256 after cold boot:', digest.decode())
