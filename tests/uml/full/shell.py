#!/usr/bin/env python3
"""Boot the native scheduler and interact through the UML console descriptors."""
import base64
import gzip
import os
from pathlib import Path
import re
import secrets
import selectors
import subprocess
import sys
import time

runner, library, output = sys.argv[1:]
value = secrets.randbelow(100000) + 10000
transcript = bytearray()
with subprocess.Popen([runner, library], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                      stderr=subprocess.STDOUT, bufsize=0) as proc, selectors.DefaultSelector() as poll:
    poll.register(proc.stdout, selectors.EVENT_READ)

    def until(pattern, start=0):
        deadline = time.monotonic() + 40
        while not re.search(pattern, transcript[start:].replace(b'\r', b'').replace(b'\x1b[6n', b''), re.M):
            if time.monotonic() >= deadline or proc.poll() is not None:
                raise RuntimeError(f'Guest did not produce {pattern!r}\n' +
                                   transcript[-3000:].decode(errors='replace'))
            if poll.select(.5):
                chunk = os.read(proc.stdout.fileno(), 65536)
                if not chunk:
                    raise RuntimeError('Guest console closed\n' + transcript[-3000:].decode(errors='replace'))
                transcript.extend(chunk)

    try:
        until(rb'Run /init as init process')
        until(rb'Alpine Linux 3\.24\.2 on aarch64')
        until(rb'# $')
        for command, pattern in [
            ('uname -a', rb'^Linux harmosail 6\.18\.60\S* .+ aarch64'),
            ('cat /proc/1/comm', rb'^sh$'),
            ('apk --print-arch', rb'^aarch64$'),
            (f'echo HARMOSAIL-$(({value}+7))', f'^HARMOSAIL-{value+7}$'.encode()),
        ]:
            offset = len(transcript)
            proc.stdin.write((command + '\n').encode())
            until(pattern, offset)
            until(rb'# $', offset)
        if affinity := os.environ.get('HARMOSAIL_AFFINITY'):
            payload = base64.b64encode(gzip.compress(Path(affinity).read_bytes())).decode()
            for pos in range(0, len(payload), 512):
                offset = len(transcript)
                proc.stdin.write(f"echo '{payload[pos:pos+512]}' >> /tmp/affinity.b64\n".encode())
                until(rb'# $', offset)
            offset = len(transcript)
            proc.stdin.write(b'base64 -d /tmp/affinity.b64 | gzip -dc > /tmp/affinity; chmod 700 /tmp/affinity; /tmp/affinity\n')
            until(rb'^AFFINITY parent=0 child=1$', offset)
            until(rb'# $', offset)
        # The init shell is PID 1 and exits on EOF. Keep stdin open while
        # Linux handles the syscall and tears down its virtual devices.
        proc.stdin.write(b'reboot -f\n')
        proc.wait(timeout=45)
        transcript.extend(proc.stdout.read())
        if proc.returncode != 1 or b'HarmoSail guest end kind 3, status 1' not in transcript:
            raise RuntimeError(transcript[-3000:].decode(errors='replace'))
    finally:
        proc.kill()
        Path(output).write_bytes(transcript)
print(transcript[-600:].decode(errors='replace'))
