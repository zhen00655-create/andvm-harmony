#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise GIO desktop discovery, live changes and argv-safe process launch."""
import json
import os
from pathlib import Path
import selectors
import subprocess
import sys
import tempfile
import time

binary = str(Path(sys.argv[1]).resolve())
with tempfile.TemporaryDirectory(prefix='harmosail-apps-') as tmp:
    root=Path(tmp);user=root/'user/applications';system=root/'system/applications'
    user.mkdir(parents=True);system.mkdir(parents=True)
    env=dict(os.environ, XDG_DATA_HOME=str(user.parent), XDG_DATA_DIRS=str(system.parent),
             XDG_CURRENT_DESKTOP='HarmoSail', LANGUAGE='zh_CN', LC_ALL='C.UTF-8',
             HS_LAUNCH_RESULT=str(root/'result.json'))
    def entry(path, name, extra='', command='/bin/true'):
        path.write_text('[Desktop Entry]\nType=Application\nName='+name+'\nExec='+command+'\n'+extra)
    entry(system/'override.desktop','System')
    entry(user/'override.desktop','User')
    entry(system/'hidden.desktop','System visible')
    entry(user/'hidden.desktop','User hidden','Hidden=true\n')
    entry(user/'nodisplay.desktop','Hidden','NoDisplay=true\n')
    entry(user/'other.desktop','Other','OnlyShowIn=GNOME;\n')
    entry(user/'not.desktop','Not','NotShowIn=HarmoSail;\n')
    entry(user/'missing.desktop','Missing','TryExec=harmosail-nonexistent-fixture\n')
    entry(user/'local.desktop','English','Name[zh_CN]=计算器\nOnlyShowIn=HarmoSail;\n')
    icon=root/'icon.svg';icon.write_text('<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32"><rect width="32" height="32" fill="blue"/></svg>')
    script=root/'record arguments.py';script.write_text('import os,sys,json\nopen(os.environ["HS_LAUNCH_RESULT"],"w").write(json.dumps({"args":sys.argv[1:],"cwd":os.getcwd()}))\n')
    working=root/'working directory';working.mkdir()
    command='/usr/bin/python3 "'+str(script)+'" %c %k %% %f %U "literal;touch NOT_EXECUTED"'
    entry(user/'launch.desktop','Launch','Path='+str(working)+'\nIcon='+str(icon)+'\n',command)
    terminal=root/'bin';terminal.mkdir()
    helper=terminal/'xdg-terminal-exec'
    helper.write_text('#!/bin/sh\nprintf terminal > "'+str(root/'terminal-used')+'"\nexec "$@"\n');helper.chmod(0o755)
    env['PATH']=str(terminal)+':'+env['PATH']
    entry(user/'terminal.desktop','Terminal test','Terminal=true\nIcon='+str(icon)+'\n',command+' %i')
    def listing():
        output=subprocess.check_output([binary],env=env,text=True)
        return {p[0]:p[1:] for line in output.splitlines() if len(p:=line.split('\t'))==3}
    rows=listing()
    assert set(rows)=={'override.desktop','local.desktop','launch.desktop','terminal.desktop'},rows
    assert rows['override.desktop'][0]=='User'
    assert rows['local.desktop'][0]=='计算器'
    assert rows['launch.desktop'][1]==str(icon)
    subprocess.run([binary,'launch','launch.desktop'],env=env,check=True,timeout=15)
    deadline=time.monotonic()+5
    while not (root/'result.json').exists() and time.monotonic()<deadline:time.sleep(.05)
    result=json.loads((root/'result.json').read_text())
    assert result['cwd']==str(working)
    assert result['args']==['Launch',str(user/'launch.desktop'),'%', 'literal;touch NOT_EXECUTED'],result
    assert not (working/'NOT_EXECUTED').exists()
    (root/'result.json').unlink()
    subprocess.run([binary,'launch','terminal.desktop'],env=env,check=True,timeout=15)
    deadline=time.monotonic()+5
    while not (root/'result.json').exists() and time.monotonic()<deadline:time.sleep(.05)
    assert (root/'terminal-used').read_text()=='terminal'
    terminal_result=json.loads((root/'result.json').read_text())
    assert terminal_result['args'][-2:]==['--icon',str(icon)]
    assert subprocess.run([binary,'launch','absent.desktop'],env=env,capture_output=True).returncode!=0
    with subprocess.Popen([binary,'watch'],env=env,stdout=subprocess.PIPE,text=False) as process, selectors.DefaultSelector() as poll:
        poll.register(process.stdout,selectors.EVENT_READ);buffer=b''
        def snapshot():
            global buffer
            end=time.monotonic()+10
            while b'END\n' not in buffer:
                assert time.monotonic()<end,'application monitor timed out'
                if poll.select(.1):buffer+=os.read(process.stdout.fileno(),65536)
            data,buffer=buffer.split(b'END\n',1)
            return data.decode()
        snapshot()
        entry(user/'added.desktop','Added')
        while 'added.desktop' not in snapshot():pass
        (user/'added.desktop').unlink()
        while 'added.desktop' in snapshot():pass
        process.terminate();process.wait(timeout=5)
print('Desktop entry discovery, precedence, localization, icons, argv, working directory and live updates passed.')
