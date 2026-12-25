#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the real broker/PTY protocol on Linux; no mocked shells."""
import base64
import json
import os
from pathlib import Path
import selectors
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]


def main():
    with tempfile.TemporaryDirectory(prefix='harmosail-pty-test-') as directory:
        Path(directory, '.bashrc').write_text("PS1='HS> '\nbind 'set enable-bracketed-paste off'\n")
        env = dict(os.environ, HOME=directory, SHELL='/bin/bash', PS1='HS> ')
        process = subprocess.Popen(['python3', str(ROOT / 'native/terminal/session_agent.py')],
                                   stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                   env=env, cwd=directory)
        selector = selectors.DefaultSelector()
        selector.register(process.stdout, selectors.EVENT_READ)
        pending = bytearray()
        output = {}
        events = []

        def send(op, ident, text=None, **fields):
            request = dict(op=op, id=ident, **fields)
            if text is not None:
                request['data'] = base64.b64encode(text.encode()).decode()
            process.stdin.write(json.dumps(request).encode() + b'\n')
            process.stdin.flush()

        def wait(predicate, seconds=12):
            deadline = time.monotonic() + seconds
            while not predicate():
                assert process.poll() is None, 'broker exited unexpectedly'
                assert time.monotonic() < deadline, 'PTY response timed out'
                if not selector.select(0.1):
                    continue
                pending.extend(os.read(process.stdout.fileno(), 65536))
                while b'\n' in pending:
                    line, _, tail = pending.partition(b'\n')
                    pending[:] = tail
                    assert line.startswith(b'\x1eHS1 '), 'unframed broker output'
                    event = json.loads(line[5:])
                    events.append(event)
                    if event['kind'] == 'output':
                        output[event['id']] = output.get(event['id'], b'') + base64.b64decode(event['data'])

        def seen(kind, ident=''):
            return any(e['kind'] == kind and e['id'] == ident for e in events)

        def reject_size(op, **fields):
            send(op, '1', **fields)
            wait(lambda: seen('error'))
            error = next(e for e in events if e['kind'] == 'error')
            assert error['message'] == 'Invalid terminal size'
            events.remove(error)

        def run(ident, command, expected):
            output[ident] = b''
            send('write', ident, command + '\n')
            wait(lambda: expected in output.get(ident, b''))
            return output[ident]

        try:
            wait(lambda: seen('ready'))
            send('system_info', '0');wait(lambda: seen('system_info'))
            info = next(e['info'] for e in events if e['kind']=='system_info')
            assert info['architecture'] and info['kernel'] and info['totalBytes'] >= info['usedBytes']
            assert info['memoryBytes'] >= info['memoryUsedBytes'] > 0 and info['cpus'] > 0
            reject_size('open', rows=25)  # A rejected open must leave the ID available.
            for ident, size in (('1', dict(rows=25, cols=44)), ('2', {})):
                send('open', ident, **size)
                wait(lambda: seen('opened', ident) and b'HS> ' in output.get(ident, b''))
                run(ident, 'stty -echo', b'HS> ')
                opened = next(e for e in events if e['kind'] == 'opened' and e['id'] == ident)
                assert (opened.get('rows'), opened.get('cols')) == ((25, 44) if size else (30, 160))
            run('1', 'stty size', b'25 44\r\nHS> ')
            run('2', 'stty size', b'30 160\r\nHS> ')
            send('resize', '1', rows=48, cols=81)
            wait(lambda: seen('resized', '1'))
            resized = next(e for e in events if e['kind'] == 'resized' and e['id'] == '1')
            assert (resized['rows'], resized['cols']) == (48, 81)
            run('1', 'stty size', b'48 81\r\nHS> ')
            run('2', 'stty size', b'30 160\r\nHS> ')
            for invalid in ({}, dict(rows=25), dict(cols=44), dict(rows=1, cols=44),
                            dict(rows=201, cols=44), dict(rows=25, cols=1), dict(rows=25, cols=501),
                            dict(rows=25.0, cols=44), dict(rows=25, cols=44.0),
                            dict(rows=25, cols='44'), dict(rows=True, cols=44)):
                reject_size('resize', **invalid)
            run('1', 'stty size', b'48 81\r\nHS> ')
            first = run('1', 'export HS_ONE=one; mkdir one; cd one; tty; pwd; echo ${HS_ONE}', b'one\r\nHS> ')
            second = run('2', 'tty; pwd; printf "ISOLATED=%s\\n" "${HS_ONE-unset}"', b'ISOLATED=unset')
            tty1 = next(l for l in first.splitlines() if l.startswith(b'/dev/pts/'))
            tty2 = next(l for l in second.splitlines() if l.startswith(b'/dev/pts/'))
            assert tty1 != tty2
            assert (directory + '/one').encode() in first
            assert (directory + '\r\n').encode() in second
            run('1', 'printf "shared" > ../shared-file; echo written', b'written')
            assert b'shared' in run('2', 'cat shared-file; echo READ', b'READ')
            output['1'] = b''
            send('write', '1', 'sleep 0.3; echo ASYNC-COMPLETED\n')
            run('2', 'echo SECOND-ACTIVE', b'SECOND-ACTIVE')
            wait(lambda: b'ASYNC-COMPLETED' in output.get('1', b''))
            colors = run('2', 'printf "\\033[31m红色\\033[0m\\n"', '红色'.encode())
            assert b'\x1b[31m' in colors and b'\x1b[0m' in colors
            send('write', '1', 'sleep 30\n')
            time.sleep(.2)
            send('check', '1')
            wait(lambda: seen('status', '1'))
            assert next(e for e in events if e['kind']=='status' and e['id']=='1')['busy']
            output['1'] = b''
            send('write', '1', '\x03')
            wait(lambda: b'HS> ' in output['1'])
            run('1', 'echo INTERRUPTED', b'INTERRUPTED')
            send('close', '1');wait(lambda: seen('closed', '1') and seen('exited', '1'))
            run('2', 'echo STILL-ALIVE', b'STILL-ALIVE')
            send('write', '2', 'exit\n');wait(lambda: seen('exited','2'))
            # Close while the PTY is producing output; stale readiness from the
            # same select batch must not terminate the broker or its other PTYs.
            for i in range(20,40):
                ident=str(i)
                send('open',ident)
                wait(lambda: seen('opened',ident) and b'HS> ' in output.get(ident,b''))
                send('write',ident,'while :; do printf x; done\n')
                wait(lambda: b'x' in output.get(ident,b''))
                send('close',ident)
                wait(lambda: seen('closed',ident) and seen('exited',ident))
            for i in range(3,11):send('open',str(i))
            wait(lambda: seen('opened','10'))
            send('open','11');wait(lambda: seen('error'))
            assert len([e for e in events if e['kind']=='error'])==1
            print('PASS: independent PTYs/cwd/environment, initial size and resize, shared files, inactive output, ANSI/UTF-8, interrupt, busy-close, exit, session limit')
        finally:
            process.stdin.close()
            try:process.wait(timeout=5)
            except subprocess.TimeoutExpired:process.kill();process.wait()
            selector.close()
        assert process.returncode==0, process.stderr.read().decode()


if __name__=='__main__':main()
