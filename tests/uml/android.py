#!/usr/bin/env python3
"""Boot stock Android inside UML and accept only the requested init milestone."""
import argparse
import json
import os
from pathlib import Path
import selectors
import subprocess
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[2]/'scripts'))
from android_milestones import LATE_STAGES, STAGES, observe, reached

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('runner', type=Path)
p.add_argument('library', type=Path)
p.add_argument('system', type=Path)
p.add_argument('output', type=Path)
p.add_argument('--until', choices=STAGES, default='second-stage')
p.add_argument('--timeout', type=int, help='wall-clock limit in seconds')
p.add_argument('--memory-mib', type=int, choices=(768, 1024, 1536, 2048),
               help='default 2 GiB for a full framework boot and 768 MiB for early init')
args = p.parse_args()
args.output.mkdir(parents=True, exist_ok=True)
memory = args.memory_mib or (2048 if args.until in LATE_STAGES else 768)
params = ['linux', f'mem={memory}M', 'rdinit=/init', 'console=tty0', 'con0=fd:0,fd:1',
          'con=null', 'lpj=1000000', 'earlyprintk', 'ubd0=harmosail-data']
log = bytearray()
report = {}
observe(report, '')
with subprocess.Popen([args.runner.resolve(), args.library.resolve(), args.system.resolve().parent,
                       args.system.name, *params], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                      stderr=subprocess.STDOUT, bufsize=0) as proc, selectors.DefaultSelector() as poll:
    poll.register(proc.stdout, selectors.EVENT_READ)
    end = time.monotonic() + (args.timeout or (900 if args.until in LATE_STAGES else 240))
    next_query = time.monotonic() + 20
    with (args.output/'android-console.txt').open('wb', buffering=0) as serial:
        try:
            while time.monotonic() < end and not reached(report, args.until):
                if args.until == 'boot-complete' and time.monotonic() >= next_query:
                    if proc.poll() is not None:
                        break
                    proc.stdin.write(b'echo HARMOSAIL_BOOT=$(getprop sys.boot_completed) SYSTEM_SERVER=$(pidof system_server)\n')
                    next_query = time.monotonic() + 15
                if not poll.select(.5):
                    continue
                chunk = os.read(proc.stdout.fileno(), 65536)
                if not chunk:
                    break
                serial.write(chunk)
                log.extend(chunk)
                observe(report, log[-len(chunk)-512:].decode(errors='replace'))
        finally:
            proc.kill()
(args.output/'android-init.json').write_text(json.dumps(report, indent=2)+'\n')
print(json.dumps(report))
if not (reached(report, args.until) and report['system_partitions'] and report['data_partitions']):
    raise RuntimeError(log[-2200:].decode(errors='replace'))
