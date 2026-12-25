#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Send the product's bootstrap over a real raw TTY, including chunk boundaries."""
import base64,json,os,pty,re,selectors,subprocess,tempfile,time
from pathlib import Path
root=Path(__file__).resolve().parents[1]
source=(root/'entry/src/main/ets/input/TerminalSessions.ets').read_text()
command=json.loads(re.search(r'const command = (".*");',source).group(1))
payload=re.search(r"terminalAgent = '([^']+)'",(root/'entry/src/main/ets/input/TerminalAgent.ts').read_text()).group(1)
assert len(command.encode())<4096
with tempfile.TemporaryDirectory() as home:
    Path(home,'.bashrc').write_text("PS1='BOOT-SHELL> '\n")
    master,slave=pty.openpty()
    child=subprocess.Popen(['/bin/bash','--noprofile','--norc','-i'],stdin=slave,stdout=slave,stderr=slave,
                           env=dict(os.environ,HOME=home,PS1='BOOT-READY> ',SHELL='/bin/bash'),start_new_session=True)
    os.close(slave);poll=selectors.DefaultSelector();poll.register(master,selectors.EVENT_READ)
    raw=bytearray()
    def until(needle,seconds=20):
        deadline=time.monotonic()+seconds
        while needle not in raw:
            assert time.monotonic()<deadline, 'bootstrap timeout'
            if poll.select(.1):raw.extend(os.read(master,65536))
    def send(data):
        while data:
            n=os.write(master,data[:1500]);data=data[n:]
    try:
        until(b'BOOT-READY> ');raw.clear();send(command.encode());until(b'\x1eHSBOOT\n')
        raw.clear();send((payload+'\n').encode());until(b'"kind":"ready"')
        raw.clear();send(b'{"op":"open","id":"1"}\n');until(b'"kind":"output"')
        send((json.dumps({'op':'write','id':'1','data':base64.b64encode(b'printf "BOOTSTRAP_OK\\n"\n').decode()})+'\n').encode())
        deadline=time.monotonic()+20;output=bytearray()
        while b'BOOTSTRAP_OK\r\n' not in output:
            assert time.monotonic()<deadline, 'shell output timeout'
            if poll.select(.1):raw.extend(os.read(master,65536))
            while b'\n' in raw:
                line,_,tail=raw.partition(b'\n');raw[:]=tail
                if line.startswith(b'\x1eHS1 '):
                    event=json.loads(line[5:])
                    if event['kind']=='output':output.extend(base64.b64decode(event['data']))
        send(b'{"op":"close","id":"1"}\n');until(b'"kind":"exited"')
        print('PASS: chunked bootstrap, raw serial handshake and real shell output')
    finally:
        child.kill();child.wait();poll.close();os.close(master)
