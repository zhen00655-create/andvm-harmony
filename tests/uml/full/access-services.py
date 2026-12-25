# SPDX-License-Identifier: GPL-2.0-only
"""Real SSH and Weston authorization checks inside the production UML guest."""
import base64
from pathlib import Path
import shlex
import select
import socket
import subprocess
import time


def verify(command, control, scratch, desktop_ready):
    def host_control(value):
        pending = control.with_suffix('.pending')
        pending.write_text(value + '\n')
        pending.replace(control)
        deadline = time.monotonic() + 10
        while control.exists():
            if time.monotonic() > deadline:
                raise RuntimeError('Host control did not complete')
            time.sleep(.05)

    def port_closed():
        try:
            with socket.create_connection(('127.0.0.1', 2222), timeout=1):
                raise AssertionError('SSH listener remains open')
        except ConnectionRefusedError:
            pass

    port_closed()
    command('test "$(cat /proc/harmosail_capture_allowed)" = 0 && echo HS_CAPTURE_DEFAULT_OFF', rb'^HS_CAPTURE_DEFAULT_OFF$')
    command("sudo sh -c 'echo 1 > /proc/harmosail_capture_allowed' 2>/dev/null; test \"$(cat /proc/harmosail_capture_allowed)\" = 0 && echo HS_CAPTURE_READ_ONLY", rb'^HS_CAPTURE_READ_ONLY$')
    key = scratch/'client-key'
    subprocess.run(['ssh-keygen', '-q', '-t', 'ed25519', '-N', '', '-f', str(key)], check=True)
    public = key.with_suffix('.pub').read_text().strip()
    source = Path('native/terminal/ssh_service.py').read_bytes()
    encoded = base64.b64encode(source).decode()
    command(': > /tmp/hs-ssh.b64; echo HS_UPLOAD_READY', rb'^HS_UPLOAD_READY$')
    for pos in range(0, len(encoded), 1200):
        command('printf %s ' + shlex.quote(encoded[pos:pos+1200]) + ' >> /tmp/hs-ssh.b64; echo HS_UPLOAD_CHUNK', rb'^HS_UPLOAD_CHUNK$')
    command('base64 -d /tmp/hs-ssh.b64 > /tmp/ssh_service.py; echo HS_UPLOADED', rb'^HS_UPLOADED$')
    command('test ! -e /etc/ssh/ssh_host_ed25519_key && echo HS_NO_BUNDLED_KEY', rb'^HS_NO_BUNDLED_KEY$')
    code = 'from ssh_service import SshService; SshService.apply(True, ' + repr(public) + ')'
    command('cd /tmp; python3 -c ' + shlex.quote(code) + ' && echo HS_SSH_STARTED || cat ~/.local/state/harmosail/ssh-service.log', rb'^HS_SSH_STARTED$')
    host_control('ssh 1')
    options = ['ssh', '-o', 'BatchMode=yes', '-o', 'IdentitiesOnly=yes', '-o', 'ConnectTimeout=15',
               '-o', 'StrictHostKeyChecking=accept-new', '-o', 'UserKnownHostsFile='+str(scratch/'known_hosts'),
               '-i', str(key), '-p', '2222', 'debian@127.0.0.1']
    result = subprocess.run(options + ['printf HS_SSH_LOGIN'], capture_output=True, text=True, timeout=45)
    if result.returncode or result.stdout != 'HS_SSH_LOGIN':
        raise RuntimeError('Real SSH public-key login failed: '+result.stderr)
    wrong = scratch/'wrong-key'
    subprocess.run(['ssh-keygen', '-q', '-t', 'ed25519', '-N', '', '-f', str(wrong)], check=True)
    denied = options.copy();denied[denied.index(str(key))] = str(wrong)
    assert subprocess.run(denied + ['true'], capture_output=True, timeout=45).returncode != 0
    active = subprocess.Popen(options + ['echo $$ > /tmp/hs-ssh-session.pid; echo HS_SSH_CONNECTED; exec sleep 120'],
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        if not select.select([active.stdout], [], [], 30)[0] or active.stdout.readline() != b'HS_SSH_CONNECTED\n':
            raise RuntimeError('Persistent SSH session did not start')
        command("python3 -c 'from ssh_service import SshService; SshService.apply(False, \"\")' && echo HS_SSH_STOPPED", rb'^HS_SSH_STOPPED$')
        if active.wait(timeout=15) == 0:
            raise RuntimeError('SSH session completed instead of being terminated')
        command('! kill -0 "$(cat /tmp/hs-ssh-session.pid)" 2>/dev/null && echo HS_SSH_SESSION_TERMINATED', rb'^HS_SSH_SESSION_TERMINATED$')
    finally:
        if active.poll() is None:
            active.kill()
        active.communicate(timeout=5)
    host_control('ssh 0')
    port_closed()
    fixture = '[Desktop Entry]\nType=Application\nName=000 HarmoSail Fixture\nExec=/bin/sh -c "printf launched > /tmp/hs-launch-result; exec mousepad /tmp/hs-launch-note > /tmp/hs-launch.log 2>&1"\nIcon=accessories-text-editor\nTerminal=false\n'
    encoded_fixture = base64.b64encode(fixture.encode()).decode()
    command('mkdir -p ~/.local/share/applications; printf %s ' + shlex.quote(encoded_fixture) + ' | base64 -d > ~/.local/share/applications/harmosail-fixture.desktop; printf sample > /tmp/hs-launch-note; echo HS_ENTRY_REGISTERED', rb'^HS_ENTRY_REGISTERED$')
    command("sudo sed -i '2a export HARMOSAIL_DESKTOP_DIAGNOSTICS=1\\nexec 2>/tmp/hs-desktop-stderr.log' /run/harmosail/start-desktop; echo HS_DESKTOP_DIAGNOSTICS", rb'^HS_DESKTOP_DIAGNOSTICS$')
    host_control('mode 640 480')
    host_control('desktop')
    command('/run/harmosail/start-app desktop >/tmp/desktop-start.log 2>&1 & sleep 2; echo HS_DESKTOP_REQUESTED', rb'^HS_DESKTOP_REQUESTED$')
    command('for i in $(seq 1 60); do test -S /run/user/1000/harmosail-wayland && break; sleep 1; done; test -S /run/user/1000/harmosail-wayland && echo HS_WAYLAND_READY', rb'^HS_WAYLAND_READY$')
    command('for i in $(seq 1 90); do test -s /run/user/1000/harmosail-desktop-renderer && break; sleep 1; done; test -s /run/user/1000/harmosail-desktop-renderer && echo HS_DESKTOP_PAINTED', rb'^HS_DESKTOP_PAINTED$')
    # Weston 14 ignores argv (including -f) and creates dated PNGs here.
    capture_dir = '/tmp/hs-capture-test'
    command('mkdir -p '+capture_dir+'; rm -f '+capture_dir+'/*.png; echo HS_CAPTURE_DIR', rb'^HS_CAPTURE_DIR$')
    shot = 'timeout 60 env XDG_RUNTIME_DIR=/run/user/1000 WAYLAND_DISPLAY=harmosail-wayland XDG_PICTURES_DIR='+capture_dir+' weston-screenshooter >/tmp/hs-capture.log 2>&1'
    absent = 'test -z "$(find '+capture_dir+' -name \'*.png\' -print -quit)"'
    # Screenshooter also returns zero for denial; inspect the actual event.
    command(shot+'; '+absent+' && grep -q unauthorized /tmp/hs-capture.log && echo HS_CAPTURE_DENIED', rb'^HS_CAPTURE_DENIED$')
    host_control('capture 1')
    png_check = "import glob,struct; files=glob.glob('/tmp/hs-capture-test/*.png'); assert len(files)==1; data=open(files[0],'rb').read(); assert data[:8]==bytes([137,80,78,71,13,10,26,10]); assert struct.unpack('>II',data[16:24])==(640,480); print('HS_CAPTURE_ALLOWED')"
    command('test "$(cat /proc/harmosail_capture_allowed)" = 1 && '+shot+' && python3 -c '+shlex.quote(png_check), rb'^HS_CAPTURE_ALLOWED$')
    host_control('capture 0')
    command('rm -f '+capture_dir+'/*.png; '+shot+'; '+absent+' && grep -q unauthorized /tmp/hs-capture.log && echo HS_CAPTURE_REVOKED', rb'^HS_CAPTURE_REVOKED$')
    desktop_ready()
    host_control('tap '+str(round(180/640*32767))+' '+str(round(52/480*32767)))
    command('for i in $(seq 1 30); do test -s /tmp/hs-launch-result && pgrep -x mousepad >/dev/null && break; sleep 1; done; test -s /tmp/hs-launch-result && pgrep -x mousepad >/dev/null && echo HS_DESKTOP_ENTRY_LAUNCHED', rb'^HS_DESKTOP_ENTRY_LAUNCHED$')
