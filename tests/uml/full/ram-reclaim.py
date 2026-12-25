#!/usr/bin/env python3
"""Check real reductions in the host allocation of the live UML guest RAM file."""
import os
from pathlib import Path
import re
import selectors
import subprocess
import sys
import time

runner, library, destination = sys.argv[1:]
log = bytearray()
with subprocess.Popen([runner, library], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                      stderr=subprocess.STDOUT, bufsize=0) as proc, selectors.DefaultSelector() as poll:
    poll.register(proc.stdout, selectors.EVENT_READ)

    def wait_for(pattern, start=0):
        end = time.monotonic() + 60
        while not re.search(pattern, log[start:], re.M):
            if time.monotonic() >= end or proc.poll() is not None:
                raise RuntimeError(log[-2200:].decode(errors='replace'))
            if poll.select(.3):
                chunk = os.read(proc.stdout.fileno(), 65536)
                if chunk:
                    log.extend(chunk)

    def command(line, marker):
        offset = len(log)
        proc.stdin.write((line+'\n').encode())
        wait_for(b'^'+marker+b'\r?$', offset)

    try:
        wait_for(rb'Alpine Linux 3\.24\.2 on aarch64')
        wait_for(rb'# (?:\x1b\[6n)?$')
        # The runner puts the unlinked tmpfile in /tmp. Other 256 MiB
        # descriptors include the persistent root disk, so match both facts.
        files = Path('/proc')/str(proc.pid)/'fd'
        aliases = {p.stat().st_ino: p for p in files.iterdir() if '(deleted)' in os.readlink(p)
                   and p.stat().st_size == 256 * 1024**2}
        ram, = aliases.values()
        command('mkdir /tmp/reclaim && mount -t tmpfs -o size=80m tmpfs /tmp/reclaim && '
                'echo keep >/tmp/reclaim/keep && dd if=/dev/zero of=/tmp/reclaim/blob bs=1M count=48 && '
                'echo ram-allocated', b'ram-allocated')
        allocated = ram.stat().st_blocks * 512
        command('rm /tmp/reclaim/blob && cat /tmp/reclaim/keep && echo ram-freed', b'ram-freed')
        end = time.monotonic() + 30
        while time.monotonic() < end and allocated - ram.stat().st_blocks * 512 < 8 * 1024**2:
            time.sleep(.25)
        returned = allocated - ram.stat().st_blocks * 512
        if returned < 8 * 1024**2:
            raise RuntimeError(f'Only {returned} bytes of host RAM backing were released')
        command('dd if=/dev/zero of=/tmp/reclaim/blob bs=1M count=48 && '
                'test "$(cat /tmp/reclaim/keep)" = keep && echo ram-reused', b'ram-reused')
        print(f'UML released {returned} backing bytes; a second guest allocation succeeded')
        log.extend(f'\nHost backing released: {returned} bytes\n'.encode())
    finally:
        proc.kill()
        Path(destination).write_bytes(log)
