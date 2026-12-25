#!/usr/bin/env python3
"""Boot a writable private copy of a Kernarium starter image and use its serial login."""
import argparse
import base64
import gzip
import os
from pathlib import Path
import re
import secrets
import selectors
import signal
import subprocess
import time

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('runner', type=Path)
parser.add_argument('library', type=Path)
parser.add_argument('image', type=Path)
parser.add_argument('log', type=Path)
parser.add_argument('--distribution', choices=('debian', 'debian-armhf', 'debian-plasma', 'debian-venus', 'alpine'), default='debian')
parser.add_argument('--vulkan-probe', type=Path, help='ARM64 transfer fixture for the Debian Venus starter')
parser.add_argument('--vulkan-draw', type=Path, help='ARM64 indirect-draw fixture for the Debian Venus starter')
parser.add_argument('--check-venus-profile', action='store_true', help='verify the stock-feedback Venus login environment')
parser.add_argument('--expanded', action='store_true', help='verify ext4 has grown to fill the 1 GiB disk')
parser.add_argument('--package-step', choices=('install', 'reopen'),
                    help='verify an online Debian install or the same disk after process exit')
parser.add_argument('--overlay-marker', help='write this fresh hex marker, or read it after a cold boot')
parser.add_argument('--overlay-reopen', action='store_true')
args = parser.parse_args()
layered = args.image.suffix == '.erofs'
if args.overlay_marker and (not layered or not re.fullmatch(r'[0-9a-f]{16}', args.overlay_marker)):
    parser.error('--overlay-marker requires an EROFS disk and 16 hex digits')
if args.overlay_reopen and not args.overlay_marker:
    parser.error('--overlay-reopen requires --overlay-marker')
if args.package_step and args.distribution not in ('debian', 'debian-venus'):
    parser.error('--package-step requires an ARM64 Debian minimal or Venus disk')
if (args.distribution == 'debian-venus') != bool(args.vulkan_probe):
    parser.error('the Debian Venus starter and its Vulkan fixture must be selected together')
if args.check_venus_profile and not args.vulkan_probe:
    parser.error('--check-venus-profile requires --vulkan-probe')
if args.vulkan_draw and not args.vulkan_probe:
    parser.error('--vulkan-draw requires --vulkan-probe')
checks = [('tty', rb'^/dev/hvc0$'), ('df -Pk /', rb'^overlay\s' if layered else rb'^/dev/ubda1\s')]
if layered:
    checks.extend([('cat /proc/mounts', rb'^/dev/ubda /\.uml-lower erofs ro[, ]'),
                   ('cat /proc/mounts', rb'^/dev/ubdb /\.uml-state ext4 rw[, ]')])
if args.overlay_marker:
    path = '/root/.harmosail-overlay-' + args.overlay_marker
    if not args.overlay_reopen:
        checks.append((f'test ! -e {path} && echo {args.overlay_marker} >{path} && sync && cat {path}',
                       ('^' + args.overlay_marker + '$').encode()))
    else:
        checks.append((f'cat {path}', ('^' + args.overlay_marker + '$').encode()))
if args.distribution.startswith('debian'):
    architecture = rb'^armhf$' if args.distribution == 'debian-armhf' else rb'^arm64$'
    prompt = rb'root@debian[^\n]*# '
    checks.extend([('cat /proc/1/comm', rb'^systemd$'), ('cat /etc/debian_version', rb'^13\.\d+$'),
                   ('dpkg --print-architecture', architecture)])
else:
    prompt = rb'alpine:[^\n]*# '
    checks.extend([('cat /proc/1/comm', rb'^init$'), ('cat /etc/alpine-release', rb'^3\.24\.2$'),
                   ('apk --print-arch', rb'^aarch64$'), ('rc-status', rb'Runlevel: default')])
if args.distribution == 'debian-plasma':
    prompt = rb'debian@debian[^\n]*\$ '
    checks.extend([('id -un', rb'^debian$'), ('cat /sys/class/tty/tty0/active', rb'^tty[0-9]+$')])
if args.expanded:
    checks.append(("df -Pk / | awk 'NR==2 && $2>800000 {print \"expanded\"}'", rb'^expanded$'))
package = 'vulkan-tools' if args.distribution == 'debian-venus' else 'hello'
if args.package_step == 'install':
    apt = ('LC_ALL=C apt-get -q -o Dir::Etc::sourcelist=/tmp/harmosail-package.list '
           '-o Dir::Etc::sourceparts=- -o Acquire::Languages=none')
    checks.extend([
        (f'dpkg -s {package} >/dev/null 2>&1 || echo package-absent', rb'^package-absent$'),
        ('echo deb https://deb.debian.org/debian trixie main >/tmp/harmosail-package.list && '
         + apt + ' -o APT::Update::Error-Mode=any update && '
         + apt + f' -y --no-install-recommends install {package} && echo package-installed',
         rb'\bGet:\d+ https://deb\.debian\.org/debian/? trixie/main arm64 ' + package.encode() +
         rb' arm64 \S+ \[[^\]\n]+\]\n[\s\S]*^package-installed$'),
    ])
if args.package_step:
    checks.append((f'dpkg-query -W {package}', rb'^' + package.encode() + rb'\s+\S+$'))
    if package == 'hello':
        checks.append(('hello', rb'^Hello, world!$'))
    else:
        checks.append(('vulkaninfo --summary >/tmp/harmosail-package-info 2>&1 && '
                       "grep -E '^[[:space:]]*deviceName[[:space:]]*=' /tmp/harmosail-package-info",
                       rb'^\s*deviceName\s*= Virtio-GPU Venus'))


def stage_executable(path, destination):
    data = gzip.compress(path.read_bytes())
    for offset in range(0, len(data), 1200):
        chunk = base64.b64encode(data[offset:offset + 1200]).decode()
        redirect = '>' if offset == 0 else '>>'
        checks.append((f'echo {chunk} | base64 -d {redirect}{destination}.gz && echo written-{offset}',
                       f'^written-{offset}$'.encode()))
    checks.append((f'gzip -dc {destination}.gz >{destination} && chmod +x {destination} && echo executable-ready',
                   rb'^executable-ready$'))


if args.vulkan_probe:
    icd = 'VK_DRIVER_FILES=/usr/share/vulkan/icd.d/virtio_icd.json '
    if args.check_venus_profile:
        checks.append(('printenv VK_DRIVER_FILES', rb'^/usr/share/vulkan/icd.d/virtio_icd.json$'))
        checks.append(('test -z "${VN_PERF+x}" && echo stock-feedback', rb'^stock-feedback$'))
        icd = ''
    stage_executable(args.vulkan_probe, '/tmp/harmosail-vulkan')
    checks.extend([
        (icd + '/tmp/harmosail-vulkan >/tmp/harmosail-vk.out; '
         'status=$?; cat /tmp/harmosail-vk.out; echo transfer-status=$status', rb'^transfer-status=0$'),
        ('grep "^Vulkan device Virtio-GPU Venus" /tmp/harmosail-vk.out', rb'^Vulkan device Virtio-GPU Venus'),
        ('grep -Fx "Vulkan transfer read back 64 words 43a7c319" /tmp/harmosail-vk.out',
         rb'^Vulkan transfer read back 64 words 43a7c319$'),
    ])
    checks.append((icd + '/tmp/harmosail-vulkan --queue-query',
                   rb'^Vulkan queue fence signaled, GPU timestamps [0-9]+ -> [0-9]+, delta [1-9][0-9]* ticks$'))
    seed = secrets.token_hex(4)
    checks.append((icd + f'/tmp/harmosail-vulkan --mapped-copy {seed}',
                   f'^Vulkan mapped CPU-GPU-CPU copy verified 64 words seed {seed}$'.encode()))
if args.vulkan_draw:
    stage_executable(args.vulkan_draw, '/tmp/harmosail-draw')
    word = secrets.token_hex(4)
    checks.append((icd + f'/tmp/harmosail-draw {word}',
                   f'^Vulkan draw queries reconstructed {word} from 32 indirect draws on Virtio-GPU Venus'.encode()))
env = dict(os.environ, HARMOSAIL_TEST_STARTER=args.image.name, HARMOSAIL_DATA_DIR=str(args.image.resolve().parent))
if args.distribution == 'debian-plasma':
    desktop = args.log.with_suffix('.bgra').resolve()
    env['HARMOSAIL_DESKTOP_FRAME'] = str(desktop)
log = bytearray()
ansi = re.compile(rb'\x1b\[[0-9;?]*[ -/]*[@-~]')
with subprocess.Popen([args.runner.resolve(), args.library.resolve()], env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                      stderr=subprocess.STDOUT, bufsize=0) as p, selectors.DefaultSelector() as poll:
    poll.register(p.stdout, selectors.EVENT_READ)
    def read_serial(timeout):
        if poll.select(timeout):
            data = os.read(p.stdout.fileno(), 32768)
            if not data:
                raise RuntimeError('Unexpected end of guest console')
            log.extend(data)

    def until(pattern, offset=0, seconds=60):
        deadline = time.monotonic() + seconds
        while not re.search(pattern, ansi.sub(b'', log[offset:]).replace(b'\r', b''), re.M):
            if time.monotonic() > deadline or p.poll() is not None:
                raise RuntimeError(log[-3500:].decode(errors='replace'))
            read_serial(.5)
    try:
        until(b'HarmoSail: starting /sbin/init on EROFS' if layered else b'HarmoSail: starting /sbin/init on the imported GPT disk')
        until(prompt, seconds=720 if args.distribution in ('debian-armhf', 'debian-plasma') else 240)
        for line, pattern in checks:
            offset = len(log)
            p.stdin.write((line+'\n').encode())
            timeout = 900 if args.package_step == 'install' else (300 if args.distribution == 'debian-plasma' else 60)
            until(pattern, offset, seconds=timeout)
        if args.distribution == 'debian-plasma':
            # Query the image-owned VT login session from its independent serial getty.
            offset = len(log)
            p.stdin.write(b'for i in $(seq 1 180); do pgrep -x plasmashell >/dev/null && break; sleep 3; done; '
                          b'pgrep -ax kwin_wayland; pgrep -ax plasmashell; '
                          b'ls -l /run/user/$(id -u)/wayland-*; journalctl --user -b -n 30 --no-pager; '
                          b'echo desktop-check-ended\n')
            until(rb'^desktop-check-ended$', offset, seconds=720)
            tail = ansi.sub(b'',log[offset:]).replace(b'\r',b'')
            proofs = (rb'^\d+ .*kwin_wayland', rb'^\d+ .*plasmashell', rb'^s[^\n]*/wayland-\d+')
            missing = [proof for proof in proofs if not re.search(proof, tail, re.M)]
            if missing:
                offset = len(log)
                p.stdin.write(b'loginctl list-sessions; loginctl seat-status seat0; ps -t tty1 -o pid,cmd; '
                              b'sudo -n cat /dev/vcs1 | head -c 3000; echo; '
                              b'sudo -n journalctl -b --no-pager -u getty@tty1 -n 25; '
                              b'sudo -n journalctl -b --no-pager -g "kwin|plasma|segfault|pam_systemd" -n 60; '
                              b'echo diagnostic-complete\n')
                until(rb'^diagnostic-complete$', offset, seconds=120)
                raise RuntimeError('Missing Plasma session evidence: ' + repr(missing))
            # The compositor can have a socket a while before the shell paints.
            # Keep the same 2D scanout that the phone's ArkUI view consumes.
            from PIL import Image
            # On a fresh disk KWin and plasmashell start before Mesa finishes
            # populating its shader cache on the interpreted guest userspace.
            render_deadline = time.monotonic() + 600
            while time.monotonic() < render_deadline:
                desktop.unlink(missing_ok=True)
                p.send_signal(signal.SIGUSR1)
                for _ in range(20):
                    if desktop.exists() and desktop.stat().st_size == 640 * 480 * 4:
                        break
                    read_serial(.15)
                if desktop.exists() and desktop.stat().st_size == 640 * 480 * 4:
                    frame = Image.frombytes('RGB', (640, 480), desktop.read_bytes(), 'raw', 'BGRX')
                    sample = frame.resize((80,60), Image.Resampling.NEAREST)
                    if len(set(sample.getdata())) > 128:
                        frame.save(args.log.with_suffix('.png'))
                        break
                # A verbose guest can fill the serial pipe and block the sole
                # kernel thread before it services the next scanout request.
                deadline = time.monotonic() + 2
                while time.monotonic() < deadline:
                    read_serial(max(0, deadline - time.monotonic()))
            else:
                raise RuntimeError('Desktop session did not present a color frame')
    finally:
        p.kill()
        args.log.write_bytes(log)
