#!/usr/bin/env python3
"""Force-stop one guest, boot another on the same image, test TCP through eth0."""
import gzip
import http.client
import http.server
import os
from pathlib import Path
import re
import tempfile
import secrets
import selectors
import socket
import subprocess
import sys
import threading
import time

runner, library, dest = sys.argv[1:]
token = secrets.token_hex(6)
body = 'SLIRP-' + secrets.token_hex(12)
seen = threading.Event()
payloads = {'/vsock': Path(dest, 'vsock-test.elf').read_bytes(), '/binder': Path(dest, 'binder-test.elf').read_bytes(),
            '/armv7': Path(dest, 'armv7-test.elf').read_bytes(),
            '/debug-stop': Path(dest, 'debug-stop.elf').read_bytes(),
            '/kms': Path(dest, 'kms-test.elf').read_bytes(), '/audio': Path(dest, 'audio-test.elf').read_bytes(), '/user-memory': Path(dest, 'user-memory.elf').read_bytes()}


venus = Path(dest, 'venus-test.elf')
if venus.is_file():
    payloads['/venus'] = venus.read_bytes()
    payloads['/kms-blob'] = Path(dest, 'kms-blob-test.elf').read_bytes()

virgl = Path(dest, 'virgl-test.elf')
if virgl.is_file():
    payloads['/virgl'] = virgl.read_bytes()


class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path in payloads:
            payload = payloads[self.path]
            self.send_response(200)
            self.send_header('Content-Length', str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)
            return
        if self.path != '/' + token:
            self.send_error(404)
            return
        self.send_response(200)
        self.send_header('Content-Length', str(len(body) + 1))
        self.end_headers()
        self.wfile.write((body + '\n').encode())
        seen.set()


def fetch_guest_page():
    # Use loopback directly, independent of any HTTP proxy on the runner.
    conn = http.client.HTTPConnection('127.0.0.1', 8080, timeout=12)
    try:
        conn.request('GET', '/' + token)
        response = conn.getresponse()
        if response.status != 200 or response.read() != body.encode():
            raise RuntimeError('Unexpected response from the forwarded guest port')
    finally:
        conn.close()


def boot(number, steps):
    log = bytearray()
    with subprocess.Popen([runner, library], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, bufsize=0) as proc, selectors.DefaultSelector() as poll:
        poll.register(proc.stdout, selectors.EVENT_READ)
        def until(pattern, start=0):
            end = time.monotonic() + 35
            while not re.search(pattern, bytes(log[start:]).replace(b'\r', b'').replace(b'\x1b[6n', b''), re.M):
                if time.monotonic() >= end or proc.poll() is not None:
                    raise RuntimeError(f'Guest {number}: {pattern!r}\n' + log[-3500:].decode(errors='replace'))
                if poll.select(.5):
                    log.extend(os.read(proc.stdout.fileno(), 32768))
        try:
            until(rb'Alpine Linux 3\.24\.2 on aarch64')
            until(rb'# $')
            for cmd, expected in steps:
                offset = len(log)
                if callable(cmd):
                    cmd()
                else:
                    proc.stdin.write((cmd + '\n').encode())
                until(expected, offset)
        finally:
            proc.kill()
            Path(dest, f'devices-boot{number}.txt').write_bytes(log)


# Use enough compressible data to exercise the compressed filesystem readers.
with tempfile.TemporaryDirectory() as directory:
    base = Path(directory)
    source = base/'tree'
    source.mkdir()
    (source/'proof').write_text((token + '\n') * 4096)
    image = base/'fixture.erofs'
    subprocess.run(['mkfs.erofs', '-zlz4', image, source], check=True,
                   stdout=subprocess.DEVNULL)
    payloads['/erofs'] = image.read_bytes()
    squashfs = base/'fixture.squashfs'
    subprocess.run(['mksquashfs', source, squashfs, '-comp', 'zstd', '-noappend', '-no-progress'],
                   check=True, stdout=subprocess.DEVNULL)
    payloads['/squashfs'] = squashfs.read_bytes()
    optical = base/'disc.iso'
    subprocess.run(['genisoimage', '-quiet', '-R', '-J', '-udf', '-o', optical, source], check=True)
    payloads['/disc'] = optical.read_bytes()
    for fmt, mkfs in [('fat', 'mkfs.fat'), ('exfat', 'mkfs.exfat')]:
        blank = base/(fmt + '.img')
        with blank.open('wb') as f:
            f.truncate(16 * 1024 * 1024)
        subprocess.run([mkfs, blank], check=True, stdout=subprocess.DEVNULL)
        payloads['/' + fmt] = gzip.compress(blank.read_bytes(), compresslevel=1)

with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as route:
    route.connect(('192.0.2.1', 9))
    addr = route.getsockname()[0]
with http.server.HTTPServer((addr, 0), Handler) as server:
    threading.Thread(target=server.serve_forever, daemon=True).start()
    os.environ['HARMOSAIL_TEST_MAX_RAM'] = '1'
    boot(1, [('gzip -dc /proc/config.gz | grep -x CONFIG_IKCONFIG_PROC=y', rb'^CONFIG_IKCONFIG_PROC=y\n'),
             ("awk '/^MemTotal:/ && $2>1900000 && $2<2097152 {print $2}' /proc/meminfo", rb'^\d{7}\n'),
             ('pwd', rb'^/data\n# '), ('echo ' + token + ' >proof', rb'\n# '),
             ('echo ' + token + ' >/root/before-grow', rb'\n# ')])
    del os.environ['HARMOSAIL_TEST_MAX_RAM']
    os.environ['HARMOSAIL_TEST_GROW_ROOT'] = '1'
    mirror = f'http://{addr}:{server.server_port}'
    mounts = []
    for filesystem, fixture in [('erofs', 'erofs'), ('squashfs', 'squashfs'), ('iso9660', 'disc'), ('udf', 'disc')]:
        line = (f'wget -qO /tmp/disk.img {mirror}/{fixture} && mount -t {filesystem} -o loop,ro /tmp/disk.img /tmp/ro && '
                'value=$(tail -n 1 /tmp/ro/proof) && umount /tmp/ro && echo "$value"')
        mounts.append((line, ('^' + token + '\n# ').encode()))
    for filesystem, fixture, filename in [('msdos', 'fat', 'proof.txt'), ('vfat', 'fat', 'Long file.txt'),
                                          ('exfat', 'exfat', 'Long file.txt')]:
        mount = f'losetup "$d" /tmp/rw.img && mount -t {filesystem} "$d" /tmp/ro'
        unmount = 'umount /tmp/ro && losetup -d "$d"'
        file = f'"/tmp/ro/{filename}"'
        mounts.extend([
            (f'wget -qO /tmp/disk.gz {mirror}/{fixture} && gzip -dc /tmp/disk.gz >/tmp/rw.img && d=$(losetup -f) && {mount} && '
             f'echo {token} >{file} && {unmount} && echo saved', rb'^saved\n'),
            (f'{mount} && value=$(cat {file}) && {unmount} && echo "$value"', ('^'+token+'\n# ').encode()),
        ])
    colors = [secrets.token_hex(3), secrets.token_hex(3)]
    capture = Path(dest, 'kms-frame.bgra').resolve()
    capture.unlink(missing_ok=True)
    os.environ.update(HARMOSAIL_FRAME_CAPTURE=str(capture), HARMOSAIL_FRAME_TOP=colors[0], HARMOSAIL_FRAME_BOTTOM=colors[1])
    resize_trigger = Path(dest, 'portrait-request').resolve()
    resize_trigger.unlink(missing_ok=True)
    portrait_capture = Path(dest, 'kms-portrait.bgra').resolve()
    portrait_capture.unlink(missing_ok=True)
    os.environ['HARMOSAIL_PORTRAIT_TRIGGER'] = str(resize_trigger)
    os.environ['HARMOSAIL_PORTRAIT_CAPTURE'] = str(portrait_capture)
    os.environ['HARMOSAIL_TEST_SUSPEND'] = '1'
    graphics = []
    if virgl.is_file():
        color = secrets.token_hex(3)
        graphics.append((f'wget -qO /tmp/virgl {mirror}/virgl && chmod +x /tmp/virgl && /tmp/virgl {color}',
                         f'^DRM Virgl2 clear read back 64 pixels RGB #{color}\n'.encode()))
    if venus.is_file():
        seed = secrets.token_hex(4)
        graphics.append((f'wget -qO /tmp/venus {mirror}/venus && chmod +x /tmp/venus && /tmp/venus {seed}',
                         f'^DRM Venus mapped and verified 65536 bytes seed {seed}\n'.encode()))
    vsock_receipt = Path(dest, 'vsock-host.txt').resolve()
    vsock_receipt.unlink(missing_ok=True)
    os.environ['HARMOSAIL_VSOCK_RECEIPT'] = str(vsock_receipt)
    os.environ['HARMOSAIL_TEST_VSOCK'] = token
    # A real guest TCP listener must receive and answer the host browser's request.
    forward_steps = [
        (f"printf 'HTTP/1.1 200 OK\\r\\nContent-Length: {len(body)}\\r\\nConnection: close\\r\\n\\r\\n%s' "
         f"'{body}' > /tmp/http-response; nc -l -p 8080 </tmp/http-response >/tmp/http-request & "
         "while ! grep -q ':1F90 .* 0A ' /proc/net/tcp*; do sleep 1; done; echo web-listening",
         rb'^web-listening\n'),
        (fetch_guest_page, rb''),
        (f"grep -F 'GET /{token} HTTP/' /tmp/http-request && echo host-browser-ok", rb'^host-browser-ok\n'),
    ]
    boot(2, [*forward_steps, (f'wget -qO /tmp/vsock {mirror}/vsock && chmod +x /tmp/vsock && /tmp/vsock {token}',
              f'^Linux received vsock challenge {token} from CID 2\n'.encode()), *graphics, ('cat proof', ('^' + token + '\n# ').encode()),
             ('cat /root/before-grow', ('^' + token + '\n# ').encode()),
             (f'wget -qO /tmp/debug-stop {mirror}/debug-stop && chmod +x /tmp/debug-stop && /tmp/debug-stop',
              rb'^ARM64 received BUS_ADRALN and stepped one NOP with TRAP_TRACE\n'),
             (f'wget -qO /tmp/user-memory {mirror}/user-memory && chmod +x /tmp/user-memory && /tmp/user-memory',
              rb'^user-memory 13a65c01\n'),
             (f'wget -qO /tmp/kms {mirror}/kms && chmod +x /tmp/kms && /tmp/kms {colors[0]} {colors[1]} && echo drm-done',
              rb'^KMS frame presented\n(?:.*\n)*?drm-done\n'),
             (f'wget -qO /tmp/pcm {mirror}/audio && chmod +x /tmp/pcm && /tmp/pcm', rb'^ALSA drained 15360 stereo frames\n'),
             ('cat /sys/class/gnss/gnss0/type && head -n 6 /dev/gnss0',
              rb'^NMEA\n(?:.*\n)*?\$PKRNF,N,,,,\*23\n'),
             ('/tmp/pcm --capture-silence', rb'^ALSA captured 7680 silent stereo frames\n'),
             ('sh -c "while :; do :; done" </dev/null & hog=$!; echo cpu-busy', rb'^cpu-busy\n'),
             (f'wget -qO - {mirror}/{token} && /tmp/pcm', ('^' + body + '\n(?:.*\n)*?ALSA drained 15360 stereo frames\n').encode()),
             ('kill "$hog" && echo cpu-released', rb'^cpu-released\n'),
             ('test -c /dev/snd/pcmC0D0p && test -c /dev/snd/pcmC0D0c && echo alsa-pcm-ready',
              rb'^alsa-pcm-ready\n'),
             ('cat /sys/class/input/event*/device/name', rb'^Kernarium Keyboard\n'),
             ('cat /sys/class/input/event*/device/name', rb'^Kernarium Mouse\n'),
             ('cat /sys/class/input/event*/device/name', rb'^Kernarium Touchscreen\n'),
             ('cat /sys/class/graphics/fb0/virtual_size', rb'^640,480\n'),
             ('dd if=/dev/zero of=/dev/fb0 bs=2560 count=480 && echo fb-written', rb'^fb-written\n'),
             ('cat /sys/class/power_supply/battery/capacity', rb'^73\n'),
             ('readlink -f /sys/class/drm/card0; readlink -f /sys/class/power_supply/battery',
              rb'^/sys/devices/virtio-uml-cmdline/virtio-uml\.0/[^\n]*/card0\n'
              rb'/sys/devices/virtio-uml-cmdline/virtio-uml\.1/virtio1/power_supply/battery\n'),
             ("df -Pk / | awk 'NR==2 && $2>800000 {print \"root-grown\"}'", rb'^root-grown\n'),
             (f'wget -qO /tmp/armv7 {mirror}/armv7 && chmod +x /tmp/armv7 && /tmp/armv7; echo arm-status=$?',
              rb'^harmosail-armv7\narm-status=42\n'),
             ('echo mem >/sys/power/state && echo linux-resumed',
              rb'Host observed Linux suspended[\s\S]*^linux-resumed\n'),
             (f'wget -qO /tmp/binder-test {mirror}/binder && chmod +x /tmp/binder-test && mkdir /tmp/binderfs && '
              'mount -t binder binder /tmp/binderfs && /tmp/binder-test /tmp/binderfs && umount /tmp/binderfs',
              rb'^Binder protocol 8: client [0-9]+, server [0-9]+, HarmoSail reply\n'),
             ('mkdir /tmp/ro', rb'# '),
             *mounts,
             ('z=/sys/block/zram0; grep -q zstd $z/comp_algorithm && echo zstd >$z/comp_algorithm && '
              'echo 8388608 >$z/disksize && mkswap /dev/zram0 && swapon /dev/zram0 && '
              'grep -w /dev/zram0 /proc/swaps && swapoff /dev/zram0 && echo 1 >$z/reset && echo zram-released',
              rb'^/dev/zram0\s+partition\s+[1-9][0-9]*[\s\S]*^zram-released\n'),
             ('fstrim -v /', rb'[0-9]+ bytes trimmed'),
             ('mount -t binfmt_misc binfmt_misc /proc/sys/fs/binfmt_misc && cat /proc/sys/fs/binfmt_misc/status',
              rb'^enabled\n'),
             ('grep -w autofs /proc/filesystems', rb'^nodev\s+autofs\n'),
             ('cd /sys/fs/cgroup && echo +cpu >cgroup.subtree_control && mkdir hartest && '
              'echo "50000 100000" >hartest/cpu.max && cat hartest/cpu.max && rmdir hartest && cd /data',
              rb'^50000 100000\n'),
             ('mkdir -p /tmp/selinux && mount -t selinuxfs selinuxfs /tmp/selinux && cat /tmp/selinux/policyvers && echo && umount /tmp/selinux', rb'^[0-9]{2}\n'),
             ('unshare -u sh -c "hostname guest-ns && hostname"; hostname', rb'^guest-ns\nharmosail\n'),
             (f'wget -q -O - http://{addr}:{server.server_port}/{token}', ('^'+body+'\n# ').encode()),
             (f'/tmp/kms {colors[0]} {colors[1]} --wait-portrait && echo portrait-done',
              rb'^Listening for DRM hotplug\n'),
             (resize_trigger.touch, rb'^Linux received DRM hotplug\nDRM EDID 480x800 60 Hz 76x127 mm\nKMS frame presented\n[\s\S]*?^portrait-done\n')])
    del os.environ['HARMOSAIL_PORTRAIT_TRIGGER']
    del os.environ['HARMOSAIL_PORTRAIT_CAPTURE']
    resize_trigger.unlink()
    del os.environ['HARMOSAIL_TEST_VSOCK']
    del os.environ['HARMOSAIL_VSOCK_RECEIPT']
    if not vsock_receipt.exists() or vsock_receipt.read_text() != f'Host received vsock reply {token[::-1]}\n':
        raise RuntimeError('The application did not receive the guest vsock response')

    # XRGB8888 is B,G,R,X in memory. The fourth byte is unspecified.
    for path, width, height in ((capture, 640, 480), (portrait_capture, 480, 800)):
        frame = path.read_bytes()
        if len(frame) != width * height * 4:
            raise RuntimeError(f'Incomplete {width}x{height} host scanout')
        band_size = width * (height // 2)
        for band, color in enumerate(colors):
            expected = bytes.fromhex(color)[::-1]
            stripe = frame[band * band_size * 4:(band + 1) * band_size * 4]
            if any(stripe[channel::4] != bytes([v]) * band_size for channel, v in enumerate(expected)):
                raise RuntimeError(f'{width}x{height} scanout differs from the two guest colors')
    if not seen.is_set():
        raise RuntimeError('Guest did not reach test HTTP server')
    if venus.is_file():
        color = secrets.token_hex(3)
        capture = Path(dest, 'kms-blob-frame.bgra').resolve()
        capture.unlink(missing_ok=True)
        os.environ.update(HARMOSAIL_FRAME_CAPTURE=str(capture), HARMOSAIL_FRAME_TOP=color, HARMOSAIL_FRAME_BOTTOM=color)
        boot(3, [(f'wget -qO /tmp/blob {mirror}/kms-blob && chmod +x /tmp/blob && '
                  f'/tmp/blob --blob {color} && echo blob-finished', rb'^blob-finished\n')])
        pixels = capture.read_bytes()
        if len(pixels) != 640 * 480 * 4 or any(
                pixels[channel::4] != bytes([value]) * (640 * 480)
                for channel, value in enumerate(bytes.fromhex(color)[::-1])):
            raise RuntimeError('The Virgl blob flush did not present the guest texture')
    server.shutdown()
