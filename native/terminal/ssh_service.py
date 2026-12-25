# SPDX-License-Identifier: GPL-2.0-only
"""Opt-in, key-only SSH service controlled over the private serial broker."""
import base64
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import subprocess

# The console user already has sudo. Keep all privileged paths and commands fixed,
# and send the public key on stdin, never via a shell or process arguments.
ROOT_HELPER = r'''
import json, os, pathlib, subprocess, sys
request = json.load(sys.stdin)
unit = 'harmosail-ssh.service'
def run(args):
    return subprocess.run(args, check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=25)
if not request['enabled']:
    subprocess.run(['systemctl', 'stop', unit], check=False, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=25)
    active = subprocess.run(['systemctl', 'is-active', '--quiet', unit], timeout=25)
    if active.returncode == 0: raise RuntimeError('SSH did not stop')
    sys.exit(0)
root = pathlib.Path('/run/harmosail-ssh')
root.mkdir(mode=0o755, exist_ok=True)
key = root/'authorized_keys'
key.write_text(request['key'] + '\n')
key.chmod(0o644)
run(['ssh-keygen', '-l', '-f', str(key)])
if not pathlib.Path('/etc/ssh/ssh_host_ed25519_key').exists():
    run(['ssh-keygen', '-q', '-t', 'ed25519', '-N', '', '-f', '/etc/ssh/ssh_host_ed25519_key'])
pathlib.Path('/run/sshd').mkdir(mode=0o755, exist_ok=True)
# Keep SSH children in this service's cgroup. The ordinary SSH PAM session
# stack moves them into logind scopes that survive stopping the service.
# Retain the system authentication/account checks and session limits.
pathlib.Path('/etc/pam.d/harmosail-ssh').write_text(''' + repr('''@include common-auth
account required pam_nologin.so
@include common-account
session required pam_loginuid.so
session required pam_limits.so
@include common-session-noninteractive
@include common-password
''') + r''')
config = root/'sshd_config'
config.write_text(''' + repr('''Port 22
ListenAddress 10.0.2.15
HostKey /etc/ssh/ssh_host_ed25519_key
AuthorizedKeysFile /run/harmosail-ssh/authorized_keys
AllowUsers debian
PermitRootLogin no
PasswordAuthentication no
KbdInteractiveAuthentication no
PubkeyAuthentication yes
AuthenticationMethods publickey
PermitEmptyPasswords no
UsePAM yes
PAMServiceName harmosail-ssh
StrictModes yes
AllowAgentForwarding no
X11Forwarding no
Subsystem sftp internal-sftp
''') + r''')
run(['/usr/sbin/sshd', '-t', '-f', str(config)])
subprocess.run(['systemctl', 'stop', unit], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=25)
subprocess.run(['systemctl', 'reset-failed', unit], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=25)
run(['systemd-run', '--quiet', '--collect', '--unit=harmosail-ssh', '--property=Type=exec', '--property=KillMode=control-group', '/usr/sbin/sshd', '-D', '-e', '-f', str(config)])
run(['systemctl', 'is-active', '--quiet', unit])
print(run(['ssh-keygen', '-lf', '/etc/ssh/ssh_host_ed25519_key.pub']).stdout.decode().strip())
'''


def public_key(value):
    if not isinstance(value, str) or len(value) > 8192 or '\n' in value.strip():
        raise ValueError('请输入一行 SSH 公钥')
    parts = value.strip().split()
    if len(parts) < 2 or parts[0] not in ('ssh-ed25519', 'ssh-rsa', 'ecdsa-sha2-nistp256', 'ecdsa-sha2-nistp384', 'ecdsa-sha2-nistp521'):
        raise ValueError('请输入 OpenSSH 公钥，不能使用私钥')
    try:
        raw = base64.b64decode(parts[1], validate=True)
        size = int.from_bytes(raw[:4], 'big')
        if raw[4:4+size].decode('ascii') != parts[0] or len(raw) < size+12:
            raise ValueError()
    except (ValueError, UnicodeError):
        raise ValueError('SSH 公钥格式不正确') from None
    return parts[0] + ' ' + parts[1]


class SshService:
    def __init__(self):
        self.enabled = False
        self.message = ''
        self.fingerprint = ''
        self.executor = ThreadPoolExecutor(max_workers=1)
        self.job = None
        self.requested = False

    def request(self, enabled, key=''):
        if type(enabled) is not bool:
            raise ValueError('Invalid SSH switch')
        if self.job is not None:
            raise ValueError('SSH 正在切换，请稍候')
        try:
            key = public_key(key) if enabled else ''
        except ValueError as error:
            self.message = str(error)
            return self.snapshot()
        self.requested = enabled
        self.message = ''
        self.job = self.executor.submit(self.apply, enabled, key)
        return self.snapshot()

    @staticmethod
    def apply(enabled, key):
        result = subprocess.run(['sudo', '-n', 'python3', '-c', ROOT_HELPER],
                                input=json.dumps(dict(enabled=enabled, key=key)), text=True,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=100)
        if result.returncode:
            state = Path.home()/'.local/state/harmosail'
            state.mkdir(parents=True, exist_ok=True, mode=0o700)
            (state/'ssh-service.log').write_text(result.stderr)
            if enabled:
                subprocess.run(['sudo', '-n', 'python3', '-c', ROOT_HELPER],
                               input=json.dumps(dict(enabled=False, key='')), text=True,
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=35)
            # Do not forward sshd paths, keys or logs to public diagnostics.
            raise RuntimeError('SSH 服务切换失败，请确认系统已安装 openssh-server')
        return result.stdout.strip() if enabled else ''

    def poll(self):
        if self.job is not None and self.job.done():
            try:
                self.fingerprint = self.job.result() or ''
                self.enabled = self.requested
            except Exception:
                self.message = 'SSH 服务切换失败，请重试；旧系统盘可能需要安装 openssh-server'
            self.job = None

    def snapshot(self):
        return dict(enabled=self.enabled, busy=self.job is not None, message=self.message, fingerprint=self.fingerprint)

    def close(self):
        self.executor.shutdown(wait=False, cancel_futures=True)
