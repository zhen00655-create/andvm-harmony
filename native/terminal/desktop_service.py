# SPDX-License-Identifier: GPL-2.0-only
"""Launch fixed Linux applications; the compositor belongs to the existing VT."""
import os
from pathlib import Path
import shutil
import subprocess

class DesktopService:
    def __init__(self):
        self.jobs = []
        self.phase = 'idle'
        self.app = ''
        self.last = None

    def request(self, app):
        if app not in ('desktop','files','editor','console','install'):
            raise ValueError('Unsupported desktop application')
        helper = Path('/run/harmosail')
        if not (helper/'start-app').exists():
            helper = Path('/usr/local/lib/harmosail')
        programs = {'desktop':'weston','files': 'thunar', 'editor': 'mousepad', 'console': 'foot'}
        if app != 'install' and (not shutil.which('weston') or not shutil.which(programs[app]) or not (helper/'start-app').exists()):
            self.phase = 'needs_install'
            self.app = app
            return self.snapshot()
        if app == 'install' and any(name=='install' and process.poll() is None for name,process in self.jobs):
            return self.snapshot()
        command = ['sudo','-n',str(helper/'install-mobile')] if app=='install' else [str(helper/'start-app'),app]
        state = Path.home()/'.local/state/harmosail'
        state.mkdir(parents=True,exist_ok=True,mode=0o700)
        fd = os.open(state/('desktop-'+app+'.log'),os.O_WRONLY|os.O_CREAT|os.O_APPEND,0o600)
        with os.fdopen(fd,'ab') as log:
            process = subprocess.Popen(command,stdin=subprocess.DEVNULL,stdout=log,stderr=subprocess.STDOUT,start_new_session=True)
        self.jobs.append((app,process))
        self.phase = 'installing' if app=='install' else 'launching'
        self.app = app
        return self.snapshot()

    def poll(self):
        for name,process in list(self.jobs):
            code=process.poll()
            if code is not None:
                self.jobs.remove((name,process))
                if name==self.app:
                    self.phase = 'failed' if code else ('installed' if name=='install' else 'idle')

    def snapshot(self):
        return dict(phase=self.phase,app=self.app)
