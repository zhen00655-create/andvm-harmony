#!/usr/bin/env python3
"""Build the signed native UML HAP from an Actions artifact and type into its terminal."""
import argparse
import base64
import gzip
import hashlib
import json
from pathlib import Path
import re
import secrets
import shlex
import shutil
import subprocess
import sys
import time
from uml_device_ui import controls, position
from uml_ram_check import check_backing
from uml_hap import HAP, ROOT, add_build_arguments, build

BUNDLE = 'cn.garychang.harmonsail'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    add_build_arguments(parser)
    parser.add_argument('--target', required=True)
    parser.add_argument('--output', type=Path, help='store this run’s HAP, serial output and report here')
    parser.add_argument('--mesa-probe', type=Path,
                        help='also run the Actions guest-egl shader on a selected Mesa distribution with --virgl-only')
    parser.add_argument('--venus', action='store_true',
                        help='verify shared GPU memory through the guest DRM Venus context with --virgl-only')
    parser.add_argument('--vulkan-probe', type=Path,
                        help='also submit a Vulkan transfer using the selected distribution’s Mesa Virtio ICD')
    parser.add_argument('--apk-mirror', help='HTTPS Alpine mirror base URL for this test session')
    parser.add_argument('--also-test-rv32', action='store_true')
    device_check = parser.add_mutually_exclusive_group()
    device_check.add_argument('--ram-reclaim-only', action='store_true',
                              help='compare live RAM backing before and after freeing guest tmpfs pages')
    device_check.add_argument('--plasma-only', action='store_true',
                              help='verify the rendered desktop and touch launcher on a selected Plasma disk with 1 GiB RAM')
    device_check.add_argument('--swap-only', action='store_true',
                              help='activate and release a new Zstandard zram device inside the selected guest')
    device_check.add_argument('--binder-only', action='store_true',
                              help='run independent Binder client and service processes in a private guest binderfs')
    device_check.add_argument('--suspend-only', action='store_true',
                              help='suspend Linux from the selected root shell and wake it through ArkUI')
    device_check.add_argument('--audio-only', action='store_true',
                              help='play a quiet 320 ms sample and verify the Harmony renderer callback')
    device_check.add_argument('--cpu-only', action='store_true',
                              help='run the ARM64 debugging, cache and page-access checks in Debian')
    device_check.add_argument('--video-encode', action='store_true',
                              help='encode and decode test pictures on both of the guest V4L2 nodes')
    device_check.add_argument('--video-only', action='store_true',
                              help='decode reference AVC and HEVC frames using Debian V4L2 on the phone')
    device_check.add_argument('--virgl-only', action='store_true',
                              help='submit a Virgl clear through the selected Linux render node and compare pixels')
    device_check.add_argument('--pip-only', action='store_true',
                        help='verify live guest scanout in a system PiP window while the application is in the background')
    device_check.add_argument('--display-only', action='store_true',
                        help='verify physical scanout and touch on the currently selected root disk')
    device_check.add_argument('--blob-only', action='store_true',
                        help='verify a Debian Virgl texture reaches the physical display via DRM blob scanout')
    parser.add_argument('--gnss', action='store_true',
                        help='also check the Linux GNSS receiver with location sharing off')
    parser.add_argument('--openrc', action='store_true', help='enable Alpine init and verify its default runlevel after reopening')
    parser.add_argument('--kernel-features', action='store_true',
                        help='also mount and exercise distribution kernel features on the device')
    parser.add_argument('--filesystem-tools', action='store_true',
                        help='install Alpine tools and test writable ext2, ext3, XFS and FUSE')
    parser.add_argument('--oci', action='store_true', help='install runc and start an isolated OCI container')
    parser.add_argument('--memory-setting', action='store_true', help='select a RAM size for the cold boot through ArkUI')
    parser.add_argument('--grow-root', action='store_true', help='select the permanent 1 GiB root expansion on this device')
    parser.add_argument('--docker', action='store_true', help='install Docker and run a local ARM64 image on its bridge')
    args = parser.parse_args()
    if args.mesa_probe and (not args.virgl_only or not args.mesa_probe.is_file()):
        parser.error('--mesa-probe needs --virgl-only and the ARM64 guest-egl executable')
    if args.venus and not args.virgl_only:
        parser.error('--venus needs --virgl-only')
    if args.vulkan_probe and (not args.venus or not args.vulkan_probe.is_file()):
        parser.error('--vulkan-probe needs --venus and the ARM64 native-vulkan executable')
    if args.apk_mirror and not re.fullmatch(r'https://[a-zA-Z0-9.-]+/[a-zA-Z0-9_./-]*', args.apk_mirror):
        parser.error('--apk-mirror must be an HTTPS mirror base URL')
    artifact = args.artifact.resolve()
    alpine = (artifact/'full/sdk/root.seed').is_file()
    if (args.filesystem_tools or args.oci or args.docker or args.grow_root) and not alpine:
        parser.error('the selected workload requires an Alpine artifact')
    dest = ROOT / ('.work/alpine-device' if alpine else '.work/uml-shell-device')
    if args.virgl_only:
        if not (artifact/'full/virgl-test.elf').is_file():
            parser.error('the kernel artifact lacks the guest DRM fixture')
        dest = ROOT/('.work/mesa-phone' if args.mesa_probe else '.work/virgl-phone')
        if args.venus:
            if not (artifact/'full/venus-test.elf').is_file():
                parser.error('the kernel artifact lacks the guest DRM Venus fixture')
            dest = ROOT/('.work/venus-vulkan-phone' if args.vulkan_probe else '.work/venus-phone')
    if args.ram_reclaim_only:
        dest = ROOT/'.work/ram-reclaim-phone'
    if args.blob_only:
        if not (artifact/'full/kms-blob-debian.gz').is_file():
            parser.error('the selected build lacks the Debian DRM scanout blob fixture')
        dest = ROOT/'.work/blob-display-device'
    if args.pip_only or args.display_only or args.plasma_only:
        if not (artifact/'full/sdk/virtio/display.cpp').is_file():
            parser.error('the selected kernel has no Virtio display backend')
        dest = ROOT/('.work/plasma-device' if args.plasma_only else '.work/display-device')
    if args.pip_only:
        dest = ROOT/'.work/pip-device'
    if args.swap_only:
        if 'CONFIG_ZRAM=y' not in (artifact/'full/kernel.config').read_text().splitlines():
            parser.error('the selected kernel lacks zram')
        dest = ROOT/'.work/swap-phone'
    if args.binder_only:
        if not (artifact/'full/binder-test.elf').is_file():
            parser.error('the selected kernel lacks the Binder transaction fixture')
        dest = ROOT/'.work/binder-phone'
    if args.suspend_only:
        if 'CONFIG_SUSPEND=y' not in (artifact/'full/kernel.config').read_text().splitlines():
            parser.error('the selected kernel lacks system suspend')
        dest = ROOT/'.work/suspend-phone'
    if args.audio_only:
        if not (artifact/'full/audio-test.elf').is_file():
            parser.error('the selected kernel lacks the ALSA playback fixture')
        dest = ROOT/'.work/audio-device'
    if args.cpu_only:
        if not (artifact/'full/debian-cpu.tar.gz').is_file():
            parser.error('the selected kernel lacks Debian CPU test executables')
        dest = ROOT/'.work/cpu-device'
    if args.video_encode:
        if not (artifact/'full/video-encode.elf').is_file():
            parser.error('the kernel artifact lacks the V4L2 encoder test')
        dest = ROOT/'.work/video-encoder-device'
    if args.video_only:
        if not (artifact/'full/video-test.tar.gz').is_file():
            parser.error('the selected Actions kernel lacks the V4L2 fixtures')
        dest = ROOT/'.work/video-device'
    if args.output is not None:
        dest = args.output.resolve()
    dest.mkdir(parents=True, exist_ok=True)
    report = dest / 'report.json'
    report.unlink(missing_ok=True)
    for name in ('screen.jpeg', 'storage-report.json', 'network-report.json',
                 'before-restart.txt', 'after-restart.txt', 'package-report.json'):
        (dest/name).unlink(missing_ok=True)
    hashes = build(artifact, args.ndk, args.android_boot, args.desktop_starter)
    if args.pip_only or args.virgl_only or args.blob_only or args.display_only or args.audio_only or args.cpu_only or args.video_only or args.video_encode or args.plasma_only or args.suspend_only or args.binder_only or args.swap_only or args.ram_reclaim_only:
        shutil.copyfile(HAP, dest/'HarmoSail.hap')
    hdc = ['hdc', '-t', args.target]
    def shell(command):
        return subprocess.check_output([*hdc, 'shell', command], text=True, timeout=25).strip()
    if args.also_test_rv32:
        subprocess.run([sys.executable, ROOT/'scripts/test-device.py', '--target', args.target], check=True)
    else:
        reply = subprocess.check_output([*hdc, 'install', HAP], text=True, timeout=90)
        if 'install bundle successfully' not in reply:
            raise RuntimeError(reply)
    nonce = secrets.token_hex(5)
    layout = f'/data/local/tmp/harmosail-shell-{nonce}.json'
    console = ''
    def wait(test, label, seconds=35):
        nonlocal console
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            try:
                if 'saved to' in shell(f'uitest dumpLayout -b {BUNDLE} -p {layout}'):
                    nodes = controls(json.loads(shell(f'cat {layout}')))
                    console = nodes.get('uml-console', {}).get('text', '').replace('\x1b[6n', '')
                    if test(nodes):
                        return nodes
            except (subprocess.TimeoutExpired, json.JSONDecodeError):
                # A delayed layout snapshot is safe to retry without typing twice.
                pass
            time.sleep(.2)
        raise RuntimeError(f'Timed out waiting for {label}: {console[-2000:]}')
    def command(line, response, seconds=35, label=None):
        print('ARM64 terminal input', label or repr(line), flush=True)
        nodes = wait(lambda n: 'uml-command' in n, 'input')
        typed = line
        # The Chinese input method pairs quotes, parentheses and angle brackets.
        # Source these test commands through ash so variables stay in this session.
        if alpine and any(ch in line for ch in ('<', '(', '"', "'")):
            encoded = base64.b64encode((line + '\n').encode()).decode()
            typed = f'echo {encoded} | base64 -d >/tmp/cmd-{nonce}; . /tmp/cmd-{nonce}'
        shell('uitest uiInput inputText ' + position(nodes['uml-command']) + ' ' + shlex.quote(typed))
        nodes = wait(lambda n: n.get('uml-command', {}).get('text') == typed, line)
        before = console
        anchor = before[-120:]
        shell('uitest uiInput click ' + position(nodes['uml-send']))
        def reply():
            if console.startswith(before):
                tail = console[len(before):]
            else:
                # ArkUI scrollback drops the oldest characters at its size limit.
                _, found, tail = console.partition(anchor)
                if not found:
                    return ''
            return tail.partition('\n')[2]
        wait(lambda _: re.search(response, reply(), re.M), response, seconds)
        return reply()

    def configure_apk(community=False):
        if not args.apk_mirror:
            return 'apk'
        base = args.apk_mirror.rstrip('/') + '/v3.24'
        repos = '/tmp/harmosail-apk-repositories'
        line = f'echo {base}/main >{repos}'
        if community:
            line += f'; echo {base}/community >>{repos}'
        command(line, r'# ')
        return 'apk --repositories-file ' + repos

    def write_guest_file(fixture, path):
        # 1800 bytes become 2400 ASCII characters, leaving room for the
        # path and receipt under both the terminal and canonical TTY limits.
        chunk_size = 1800 if args.vulkan_probe or args.cpu_only or args.video_only or args.video_encode or args.blob_only else 768
        for offset in range(0, len(fixture), chunk_size):
            encoded = base64.b64encode(fixture[offset:offset+chunk_size]).decode()
            redirect = '>' if offset == 0 else '>>'
            marker = f'chunk-{nonce}-{offset}'
            command(f'echo {encoded} | base64 -d {redirect}{path} && echo {marker}', '^'+marker+'$',
                    label=f'write {path} at byte {offset} of {len(fixture)}')

    def guest_suite(name, checks, seconds=180):
        path = f'/tmp/harmosail-{name}-{nonce}'
        write_guest_file((ROOT/'tests/guest'/f'{name}.sh').read_bytes(), path)
        reply = command(f'sh {path}; echo suite-status=$?', r'^suite-status=\d+$', seconds=seconds)
        (dest/f'{name}.txt').write_text(reply)
        for check in [*checks, 'suite-status=0']:
            if check not in reply.splitlines():
                raise RuntimeError(reply)

    def select_memory(value):
        nodes = wait(lambda n: 'uml-memory' in n, 'memory menu')
        shell('uitest uiInput click ' + position(nodes['uml-memory']))
        choice = '下次启动使用' + (' ' + value if value != '默认' else '默认内存')
        nodes = wait(lambda n: choice in n, choice)
        shell('uitest uiInput click ' + position(nodes[choice]))
        wait(lambda n: '内存 · ' + value in n, 'saved RAM setting')

    def root_blocks():
        reply = command('df -Pk /', r'^/dev/ubdb\s+\d+\s+')
        return int(re.search(r'^/dev/ubdb\s+(\d+)', reply, re.M).group(1))
    shell(f'aa force-stop {BUNDLE}')
    try:
        if 'successfully' not in shell(f'aa start -b {BUNDLE} -a EntryAbility'):
            raise RuntimeError('Could not launch HarmoSail')
        if args.gnss:
            nodes = wait(lambda n: 'uml-location' in n and re.search(r'(?:^# |root@[^\n]+# )$', console, re.M),
                         'guest shell and location sharing control', 420)
            if nodes['uml-location'].get('text') != '位置共享 · 关':
                raise RuntimeError('The no-fix test requires location sharing to be off')
            reply = command('cat /sys/class/gnss/gnss0/type && timeout 12 head -n 6 /dev/gnss0',
                            r'^\$PKRNF,N,,,,\*23$', seconds=30)
            received = re.findall(r'^\$([^*\n]+)\*([0-9A-F]{2})$', reply, re.M)
            expected = ['GNGGA', 'GNRMC', 'GNGSA', 'GNGST', 'GNVTG', 'PKRNF']
            if 'NMEA' not in reply.splitlines() or [row.split(',')[0] for row, _ in received] != expected:
                raise RuntimeError('Incomplete receiver epoch or unexpected device type')
            for row, checksum in received:
                actual = 0
                for value in row.encode('ascii'):
                    actual ^= value
                if actual != int(checksum, 16):
                    raise RuntimeError('Invalid NMEA checksum')
            gga = received[0][0].split(',')
            rmc = received[1][0].split(',')
            if gga[2:7] != ['', '', '', '', '0'] or rmc[2:7] != ['V', '', '', '', '']:
                raise RuntimeError('Receiver returned position data while sharing was off')
            (dest/'gnss-off.txt').write_text(reply)
            hashes['gnss'] = dict(device='/dev/gnss0', type='NMEA', sharing=False, sentences=expected)
        if args.ram_reclaim_only:
            wait(lambda _: re.search(r'(?:^# |root@[^\n]+# )$', console, re.M), 'root shell', 420)
            result = check_backing(nonce, command, wait, shell)
            report.write_text(json.dumps(dict(passed=True, model=shell('param get const.product.model'),
                                              **result, **hashes), indent=2)+'\n')
            print(report.read_text())
            return
        if args.swap_only:
            wait(lambda _: re.search(r'(?:^# |root@[^\n]+# )$', console, re.M), 'root shell', 420)
            guest_suite('zram', ['zstd-swap-active', 'swap-device-released'])
            report.write_text(json.dumps(dict(passed=True, model=shell('param get const.product.model'),
                                              compression='zstd', size_bytes=8388608, **hashes), indent=2)+'\n')
            print(report.read_text())
            return
        if args.binder_only:
            wait(lambda _: re.search(r'(?:^# |root@[^\n]+# )$', console, re.M), 'root shell', 420)
            scratch = '/tmp/harmosail-binder-'+nonce
            command(f'mkdir -p {scratch}/fs && echo binder-ready', r'^binder-ready$')
            write_guest_file(gzip.compress((artifact/'full/binder-test.elf').read_bytes()), scratch+'/test.gz')
            reply = command(f'cd {scratch} && gzip -dc test.gz >test && chmod +x test && mount -t binder binder fs && '
                            './test fs; result=$?; umount fs; cd /; echo binder-result=$result',
                            r'^binder-result=\d+$')
            receipt = re.search(r'^Binder protocol (\d+): client (\d+), server (\d+), HarmoSail reply$', reply, re.M)
            if 'binder-result=0' not in reply.splitlines() or not receipt or receipt[2] == receipt[3]:
                raise RuntimeError(reply)
            (dest/'binder.txt').write_text(reply)
            report.write_text(json.dumps(dict(passed=True, model=shell('param get const.product.model'),
                                              binder_protocol=int(receipt[1]), client_pid=int(receipt[2]),
                                              service_pid=int(receipt[3]), **hashes), indent=2)+'\n')
            print(report.read_text())
            return
        if args.suspend_only:
            wait(lambda _: re.search(r'(?:^# |root@[^\n]+# )$', console, re.M), 'root shell', 420)
            pid = shell('pidof '+BUNDLE)
            shell_pid = re.search(r'^shell=(\d+)$', command('echo shell=$$', r'^shell=\d+$'), re.M)[1]
            command(f'proof={nonce}; echo entering-{nonce}; echo mem >/sys/power/state && echo woke-$proof-$$',
                    '^entering-'+nonce+'$')
            wait(lambda n: 'uml-wake' in n, 'Linux platform suspend', 90)
            time.sleep(2)
            nodes = wait(lambda n: 'uml-wake' in n, 'Linux still suspended')
            shell('uitest uiInput click ' + position(nodes['uml-wake']))
            resumed = 'woke-'+nonce+'-'+shell_pid
            wait(lambda n: 'uml-wake' not in n and resumed in console.splitlines(), 'same shell resumed', 90)
            if not pid.isdigit() or shell('pidof '+BUNDLE) != pid:
                raise RuntimeError('HarmoSail process changed across suspend')
            reply = command('dmesg | grep "PM: suspend" | tail -4', r'PM: suspend exit')
            if 'PM: suspend entry (deep)' not in reply:
                raise RuntimeError('Linux deep suspend entry missing: '+reply)
            (dest/'resume.txt').write_text(console)
            report.write_text(json.dumps(dict(passed=True, model=shell('param get const.product.model'),
                                              app_pid=pid, shell_pid=shell_pid, marker=nonce, **hashes), indent=2)+'\n')
            print(report.read_text())
            return
        if args.virgl_only:
            wait(lambda _: re.search(r'(?:^# |root@[^\n]+# |debian@debian[^\n]*\$ )$', console, re.M),
                 'Linux shell', 600)
            user = command('id -u', r'^[0-9]+$')
            run_as = '' if '0' in user.splitlines() else 'sudo -n '
            executable = '/tmp/harmosail-virgl-' + nonce
            write_guest_file(gzip.compress((artifact/'full/virgl-test.elf').read_bytes()), executable+'.gz')
            color = secrets.token_hex(3)
            expected = 'DRM Virgl2 clear read back 64 pixels RGB #'+color
            result = command(f'gzip -dc {executable}.gz >{executable} && chmod +x {executable} && '
                             f'{run_as}{executable} {color} && rm {executable} {executable}.gz', '^'+expected+'$', seconds=90)
            (dest/'readback.txt').write_text(result)
            details = dict(rgb=color, pixels=64)
            if args.venus:
                shared = executable+'-venus'
                seed = secrets.token_hex(4)
                write_guest_file(gzip.compress((artifact/'full/venus-test.elf').read_bytes()), shared+'.gz')
                result = command(f'gzip -dc {shared}.gz >{shared} && chmod +x {shared} && '
                                 f'{run_as}{shared} {seed} && rm {shared} {shared}.gz; echo venus-status=$?',
                                 r'^venus-status=\d+$', seconds=120)
                (dest/'venus-shm.txt').write_text(result)
                if (f'DRM Venus mapped and verified 65536 bytes seed {seed}' not in result.splitlines() or
                        'venus-status=0' not in result.splitlines()):
                    raise RuntimeError('Guest Venus shared-memory check failed: '+result[-900:])
                details.update(venus_shared_bytes=65536, venus_seed=seed)
            if args.vulkan_probe:
                probe = executable+'-vulkan'
                write_guest_file(gzip.compress(args.vulkan_probe.read_bytes()), probe+'.gz')
                result = command(f'gzip -dc {probe}.gz >{probe} && chmod +x {probe} && '
                                 'for icd in /usr/share/vulkan/icd.d/virtio_icd*.json; do '
                                 f'test -f "$icd" && {run_as}env VK_DRIVER_FILES="$icd" VK_ICD_FILENAMES="$icd" {probe} && '
                                 f'rm {probe} {probe}.gz && break; done; echo vulkan-status=$?',
                                 r'^vulkan-status=\d+$', seconds=240)
                (dest/'vulkan.txt').write_text(result)
                gpu = re.search(r'^Vulkan device (.+), API ([\d.]+), type (\d+)$', result, re.M)
                if (not gpu or gpu[3] == '4' or any(sw in gpu[1].lower() for sw in
                        ('llvmpipe', 'lavapipe', 'swiftshader', 'softpipe')) or
                        'Vulkan transfer read back 64 words 43a7c319' not in result.splitlines() or
                        'vulkan-status=0' not in result.splitlines()):
                    raise RuntimeError('Guest Virtio Vulkan transfer failed: '+result[-1500:])
                details.update(guest_vulkan_device=gpu[1], guest_vulkan_api=gpu[2], vulkan_words=64)
            if args.mesa_probe:
                shader = executable+'-egl'
                write_guest_file(gzip.compress(args.mesa_probe.read_bytes()), shader+'.gz')
                color = secrets.token_hex(3)
                result = command(f'gzip -dc {shader}.gz >{shader} && chmod +x {shader} && '
                                 f'{run_as}{shader} {color} && rm {shader} {shader}.gz',
                                 '^Guest GLES shaded 64 pixels RGB #'+color+'$', seconds=240)
                renderer = re.search(r'^Guest GL_RENDERER=(virgl[^\n]*)$', result, re.M)
                if not renderer or any(sw in renderer[1].lower() for sw in ('llvmpipe', 'softpipe', 'swiftshader')):
                    raise RuntimeError('The guest did not report a hardware-backed Virgl renderer')
                (dest/'mesa.txt').write_text(result)
                details.update(guest_renderer=renderer[1], shader_rgb=color, shader_pixels=64)
            report.write_text(json.dumps(dict(passed=True, model=shell('param get const.product.model'),
                                              **details, **hashes), indent=2)+'\n')
            print(report.read_text())
            return
        if args.cpu_only:
            wait(lambda _: re.search(r'root@debian:[^\n]+# ', console), 'Debian serial login', 420)
            scratch = '/tmp/harmosail-cpu-'+nonce
            command(f'mkdir {scratch} && echo cpu-ready', '^cpu-ready$')
            fixture = (artifact/'full/debian-cpu.tar.gz').read_bytes()
            checksum = hashlib.sha256(fixture).hexdigest()
            write_guest_file(fixture, scratch+'/tests.tgz')
            reply = command(f'cd {scratch} && echo "{checksum}  tests.tgz" | sha256sum -c - && '
                            'tar -xzf tests.tgz && ./debug-stop && ./user-memory; echo cpu-status=$?',
                            r'^cpu-status=\d+$', seconds=180)
            (dest/'cpu.txt').write_text(reply)
            receipts = ['tests.tgz: OK', 'ARM64 received BUS_ADRALN and stepped one NOP with TRAP_TRACE',
                        'user-memory 13a65c01', 'cpu-status=0']
            if any(line not in reply.splitlines() for line in receipts):
                raise RuntimeError('Guest CPU tests failed: '+reply)
            command(f'cd / && rm -r {scratch} && echo cpu-cleanup-ok', '^cpu-cleanup-ok$')
            report.write_text(json.dumps(dict(passed=True, model=shell('param get const.product.model'),
                                              checks=receipts[1:3], fixture_sha256=checksum, **hashes), indent=2)+'\n')
            print(report.read_text())
            return
        if args.video_encode:
            wait(lambda _: re.search(r'root@debian:[^\n]+# ', console), 'Debian serial login', 420)
            fixture = (artifact/'full/video-encode.elf').read_bytes()
            checksum = hashlib.sha256(fixture).hexdigest()
            binary = '/tmp/harmosail-v4l2-encode-'+nonce
            write_guest_file(gzip.compress(fixture, mtime=0), binary+'.gz')
            reply = command(f'gzip -dc {binary}.gz >{binary} && echo "{checksum}  {binary}" | sha256sum -c - && '
                            f'chmod +x {binary} && {binary}; echo encoder-status=$?', r'^encoder-status=\d+$', seconds=300)
            (dest/'v4l2.txt').write_text(reply)
            receipts = [line for line in reply.splitlines() if line.startswith('PASS encode ')]
            if (len(receipts) != 2 or 'ARM64 Linux V4L2 encoded and decoded AVC and HEVC' not in reply.splitlines()
                    or 'encoder-status=0' not in reply.splitlines()):
                raise RuntimeError('Guest encoder comparison failed: '+reply)
            command(f'rm {binary} {binary}.gz && echo encoder-cleanup-ok', '^encoder-cleanup-ok$')
            report.write_text(json.dumps(dict(passed=True, model=shell('param get const.product.model'),
                                              comparisons=receipts, fixture_sha256=checksum, **hashes), indent=2)+'\n')
            print(report.read_text())
            return
        if args.video_only:
            wait(lambda _: re.search(r'root@debian:[^\n]+# ', console), 'Debian serial login', 420)
            devices = command('for node in /sys/class/video4linux/video*; do '
                              'test -f "$node/name" && echo "${node##*/} $(cat "$node/name")"; done; echo video-list-done',
                              '^video-list-done$')
            (dest/'devices.txt').write_text(devices)
            decoder = re.search(r'^(video[0-9]+) stateful-decoder$', devices, re.M)
            if not decoder:
                raise RuntimeError('Debian has no Virtio video decoder: '+devices)
            device = '/dev/'+decoder[1]
            scratch = '/tmp/harmosail-video-'+nonce
            command(f'mkdir {scratch} && echo scratch-ready', r'^scratch-ready$')
            fixture = (artifact/'full/video-test.tar.gz').read_bytes()
            checksum = hashlib.sha256(fixture).hexdigest()
            write_guest_file(fixture, scratch+'/fixtures.tgz')
            reply = command(f'cd {scratch} && echo "{checksum}  fixtures.tgz" | sha256sum -c - && '
                            f'tar -xzf fixtures.tgz && ./guest-decode {device} .; '
                            'echo video-status=$?', r'^video-status=\d+$', seconds=240)
            (dest/'v4l2.txt').write_text(reply)
            errors = {name: int(value) for name, value in re.findall(
                r'^PASS (h264-baseline|hevc-main) raw=32314d4e memory=mmap max-error=(\d+)$', reply, re.M)}
            if (len(errors) != 2 or 'fixtures.tgz: OK' not in reply.splitlines() or
                    'ARM64 Linux V4L2 decoded the H.264 and HEVC reference frames' not in reply.splitlines() or
                    'video-status=0' not in reply.splitlines()):
                raise RuntimeError('Guest V4L2 reference comparison failed: '+reply)
            command(f'cd / && rm -r {scratch} && echo video-cleanup-ok', '^video-cleanup-ok$')
            report.write_text(json.dumps(dict(passed=True, model=shell('param get const.product.model'),
                                              device=device, codecs=['AVC', 'HEVC'],
                                              max_sample_error=errors, fixture_sha256=checksum, **hashes), indent=2)+'\n')
            print(report.read_text())
            return
        if args.audio_only:
            wait(lambda _: re.search(r'(?:^# |root@[^\n]+# )$', console, re.M), 'distribution login', 420)
            executable = '/tmp/harmosail-audio-' + nonce
            write_guest_file(gzip.compress((artifact/'full/audio-test.elf').read_bytes()), executable+'.gz')
            pid = shell('pidof '+BUNDLE)
            if not pid.isdigit():
                raise RuntimeError('Unknown audio renderer process')
            # Keep the callback receipt while the later capture exercises the same device.
            renderer_log = dest/'renderer.txt'
            with renderer_log.open('w') as output:
                monitor = subprocess.Popen([*hdc, 'shell', f'hilog -P {pid} -T HarmoSailAudio'],
                                           stdout=output, stderr=subprocess.STDOUT)
                try:
                    playback = command(f'gzip -dc {executable}.gz >{executable} && chmod +x {executable} && '
                                       f'{executable}', r'^ALSA drained 15360 stereo frames$')
                    (dest/'playback.txt').write_text(playback)
                    deadline = time.monotonic() + 8
                    while time.monotonic() < deadline:
                        if 'OH_AudioRenderer consumed' in renderer_log.read_text():
                            break
                        time.sleep(0.2)
                finally:
                    monitor.terminate()
                    try:
                        monitor.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        monitor.kill()
                        monitor.wait()
            if (artifact/'full/sdk/virtio/microphone.cpp').is_file():
                nodes = wait(lambda n: 'uml-microphone' in n, 'microphone control')
                if nodes['uml-microphone'].get('text') != '麦克风 · 关':
                    raise RuntimeError('The silent-capture test requires the guest microphone to be switched off')
                capture = command(f'{executable} --capture-silence', r'^ALSA captured 7680 silent stereo frames$')
                (dest/'capture-off.txt').write_text(capture)
            command(f'rm -f {executable} {executable}.gz && echo audio-test-finished', r'^audio-test-finished$')
            log = renderer_log.read_text()
            if 'OH_AudioRenderer consumed' not in log:
                log += shell(f'hilog -x -P {pid} -T HarmoSailAudio')
                renderer_log.write_text(log+'\n')
            receipt = re.search(r'OH_AudioRenderer consumed (\d+) guest PCM frames at 48000 Hz', log)
            if not receipt or int(receipt[1]) <= 0:
                raise RuntimeError('No Harmony callback received guest PCM')
            result = dict(passed=True,model=shell('param get const.product.model'), rate=48000,channels=2,
                          guest_frames=15360, first_completion_frames=int(receipt[1]), **hashes)
            if (artifact/'full/sdk/virtio/microphone.cpp').is_file():
                result.update(capture_frames=7680, microphone_enabled=False)
            report.write_text(json.dumps(result,indent=2)+'\n')
            print(report.read_text())
            return
        if args.plasma_only:
            from uml_display_test import verify_plasma
            wait(lambda nodes: re.search(r'debian@debian[^\n]*\$ ', console) and 'uml-display-toggle' in nodes,
                 'Plasma serial login', 720)
            result = verify_plasma(command, shell, wait, hdc, dest, nonce)
            report.write_text(json.dumps(dict(passed=True, model=shell('param get const.product.model'),
                                              desktop=result, **hashes), indent=2)+'\n')
            print(report.read_text())
            return
        if args.blob_only:
            from uml_display_test import verify_blob
            wait(lambda n: 'root@debian:' in console and 'uml-display-toggle' in n, 'Debian login and display', 420)
            result = verify_blob(command, write_guest_file, shell, wait, hdc, dest, nonce,
                                 (artifact/'full/kms-blob-debian.gz').read_bytes())
            report.write_text(json.dumps(dict(passed=True, model=shell('param get const.product.model'),
                                              blob_scanout=result, **hashes), indent=2)+'\n')
            print(report.read_text())
            return
        if args.pip_only:
            from uml_pip_check import verify_pip
            wait(lambda nodes: re.search(r'(?:^# |root@[^\n]+# )$', console, re.M) and
                 'uml-display-toggle' in nodes, 'distribution login and graphics control', 360)
            pip = verify_pip(command, write_guest_file, shell, wait, hdc, dest, nonce)
            report.write_text(json.dumps(dict(passed=True, picture_in_picture=pip, **hashes), indent=2)+'\n')
            print(report.read_text())
            return
        if args.display_only:
            from uml_display_test import verify_display
            wait(lambda nodes: re.search(r'(?:^# |root@[^\n]+# )$', console, re.M) and
                 'uml-display-toggle' in nodes, 'distribution login and graphics control', 360)
            input_backend = artifact/'full/sdk/virtio/touch.cpp'
            scanout = verify_display(command, write_guest_file, shell, wait, hdc, dest, nonce,
                                     input_backend.is_file())
            if input_backend.is_file() and 'harmosail_keyboard_start' in input_backend.read_text():
                from uml_display_test import verify_hid
                scanout['keyboard_evdev'] = verify_hid(command, shell, wait, nonce, 'Keyboard')
                if (artifact/'full/sdk/virtio/device/input/virtio/hardware_reports.cpp').is_file():
                    scanout['mouse_evdev'] = verify_hid(command, shell, wait, nonce, 'Mouse')
            report.write_text(json.dumps(dict(passed=True, model=shell('param get const.product.model'),
                                              scanout=scanout, **hashes), indent=2)+'\n')
            print(report.read_text())
            return
        banner = 'Alpine Linux 3.24.2 on aarch64' if alpine else 'BusyBox v1.36.1'
        wait(lambda _: 'Run /init as init process' in console and banner in console
             and console.endswith('# '), 'native init and ash')
        reply = command('cat /proc/1/comm', r'^(?:sh|init)\n# ')
        pid1 = re.search(r'^(sh|init)$', reply, re.M).group()
        command(f'echo {nonce} >/tmp/proof', r'# ')
        command('cat /tmp/proof', rf'^{nonce}\n# ')
        storage_network = {}
        if (artifact/'full/sdk/net').is_dir():
            filename = 'harmosail-check-' + nonce
            command('pwd', r'^/data\n# ')
            command('cat /proc/mounts', r'^/dev/ubda /data ext4 [^\n]*\bsync\b')
            command(f'echo {nonce} >{filename}', r'# ')
            if alpine:
                command('cat /etc/alpine-release', r'^3\.24\.2$')
                command('apk --print-arch', r'^aarch64$')
                command('cat /proc/mounts', r'^/dev/ubdb / ext4 rw')
                # Leave the distribution's configured repositories untouched.
                apk = configure_apk()
                reply = command('apk info -e jq >/dev/null; echo installed=$?', r'^installed=\d+$')
                operation = 'fix --reinstall' if re.search(r'^installed=0$', reply, re.M) else 'add'
                line = f'{apk} {operation} --no-cache --no-progress jq; echo apk-status=$?'
                reply = command(line, r'^apk-status=\d+$', seconds=600)
                if not re.search(r'^apk-status=0$', reply, re.M):
                    raise RuntimeError(console[-2000:])
                command('jq --version', r'^jq-[0-9]')
                package_version = re.search(r'^jq-[^\n]+', console, re.M).group()
                (dest/'package-install.txt').write_text(console)
                if args.openrc and pid1 != 'init':
                    environment = 'HARMOSAIL_APK_REPOSITORIES=/tmp/harmosail-apk-repositories ' if args.apk_mirror else ''
                    command(environment + '/run/harmosail/enable-openrc', r'^OpenRC enabled', seconds=600)
            first_pid = shell(f'pidof {BUNDLE}')
            if args.grow_root:
                initial_blocks = root_blocks()
                if initial_blocks < 800000:
                    nodes = wait(lambda n: 'uml-disk' in n, 'root disk menu')
                    shell('uitest uiInput click ' + position(nodes['uml-disk']))
                    option = '下次启动将根盘扩至 1 GiB'
                    nodes = wait(lambda n: option in n, option)
                    shell('uitest uiInput click ' + position(nodes[option]))
                    wait(lambda n: 'uml-command' in n and 'uml-disk' not in n, 'saved root capacity')
            if args.memory_setting:
                nodes = wait(lambda n: any(k.startswith('内存 · ') for k in n), 'current RAM setting')
                original_ram = next(k.removeprefix('内存 · ') for k in nodes if k.startswith('内存 · '))
                selected_ram = 128 if original_ram == '384 MiB' else 384
                select_memory(f'{selected_ram} MiB')
            (dest/'before-restart.txt').write_text(console)
            shell(f'aa force-stop {BUNDLE}')
            end = time.monotonic() + 10
            while shell(f'pidof {BUNDLE}') == first_pid and time.monotonic() < end:
                time.sleep(.2)
            if shell(f'pidof {BUNDLE}') == first_pid:
                raise RuntimeError('HarmoSail process did not exit')
            if 'successfully' not in shell(f'aa start -b {BUNDLE} -a EntryAbility'):
                raise RuntimeError('Could not reopen HarmoSail')
            wait(lambda _: 'Run /init as init process' in console and console.endswith('# '), 'second cold boot')
            second_pid = shell(f'pidof {BUNDLE}')
            if not second_pid.isdigit() or first_pid == second_pid:
                raise RuntimeError('Cold boot did not produce a new application process')
            command(f'cat {filename}', rf'^{nonce}\n# ')
            if args.grow_root:
                grown_blocks = root_blocks()
                if grown_blocks < 800000 or grown_blocks < initial_blocks:
                    raise RuntimeError('Guest filesystem did not reach the selected disk capacity')
            if args.memory_setting:
                reply = command('head -1 /proc/meminfo', r'^MemTotal:\s+[0-9]+ kB$')
                mem_kib = int(re.search(r'MemTotal:\s+(\d+) kB', reply).group(1))
                select_memory(original_ram)
                if not ((selected_ram - 64) * 1024 < mem_kib < selected_ram * 1024):
                    raise RuntimeError(f'{selected_ram} MiB selected, kernel reported {mem_kib} KiB')
            if alpine:
                command('apk info -e jq', r'^jq$')
                command('jq --version', r'^' + re.escape(package_version) + '$')
                command('jq -M -n 84/2', r'^42$')
                if args.openrc:
                    command('cat /proc/1/comm', r'^init$')
                    command('rc-status', r'Runlevel: default')
                    command('rc-service local status', r'status: started')
                    pid1 = 'init'
                package = dict(passed=True, distribution='Alpine 3.24.2', package='jq',
                               version=package_version, calculation=42,
                               application_pids=[first_pid, second_pid], **hashes)
                (dest/'package-report.json').write_text(json.dumps(package, indent=2) + '\n')
            disk_result = dict(passed=True, path='/data/' + filename, value=nonce,
                               application_pids=[first_pid, second_pid], hap_sha256=hashes['hap_sha256'])
            (dest/'storage-report.json').write_text(json.dumps(disk_result, indent=2) + '\n')
            (dest/'after-restart.txt').write_text(console)
            command('ifconfig eth0', r'10\.0\.2\.15')
            url = 'http://www.msftconnecttest.com/connecttest.txt'
            network = dict(url=url, passed=False, hap_sha256=hashes['hap_sha256'])
            try:
                command('wget -O - ' + url, r'Microsoft Connect Test|^wget: .+')
                if 'Microsoft Connect Test' not in console:
                    raise RuntimeError(console.rsplit('# wget -O - ', 1)[-1].strip())
                network.update(passed=True, http_body='Microsoft Connect Test')
            except RuntimeError as error:
                network['error'] = str(error)
                raise
            finally:
                (dest/'network-report.json').write_text(json.dumps(network, indent=2) + '\n')
            storage_network = dict(persistent_file='/data/' + filename, persisted_value=nonce,
                                   application_pids=[first_pid, second_pid], url=url,
                                   http_body='Microsoft Connect Test')
        if args.kernel_features:
            command('echo interrupt-ready; sleep 60', r'^interrupt-ready$')
            buttons = wait(lambda n: 'uml-interrupt' in n, 'Ctrl+C')
            shell('uitest uiInput click ' + position(buttons['uml-interrupt']))
            command('echo shell-ready', r'^shell-ready$', seconds=10)
            command('echo hostname isolated >/tmp/check-uts; echo hostname >>/tmp/check-uts; unshare -u sh /tmp/check-uts; hostname',
                    r'^isolated\nharmosail$')
            command(f't=/tmp/harmosail-fs-{nonce}; mkdir -p $t/lo $t/up $t/work $t/mnt; echo initial >$t/lo/file', r'# ')
            command('mount -t overlay overlay -o lowerdir=$t/lo,upperdir=$t/up,workdir=$t/work $t/mnt && cat $t/mnt/file',
                    r'^initial$')
            command('echo changed >$t/mnt/file; cat $t/up/file; cat $t/lo/file; umount $t/mnt',
                    r'^changed\ninitial$')
            command('truncate -s 1M $t/loop; losetup -f >$t/dev; read d <$t/dev; losetup $d $t/loop && echo attached', r'^attached$')
            command('echo disk-io | dd of=$d bs=8 count=1 && head -c8 $t/loop; losetup -d $d', r'^disk-io$')
            command('fstrim -v /', r'^/: [0-9]+ bytes trimmed$')
            command('test -c /dev/fuse && echo fuse-device', r'^fuse-device$')
        if args.filesystem_tools or args.oci or args.docker:
            apk = configure_apk(community=True)
            packages = (['e2fsprogs', 'xfsprogs', 'fuse-overlayfs'] if args.filesystem_tools else [])
            if args.oci:
                packages.append('runc')
            if args.docker:
                packages.extend(['docker-engine', 'docker-cli'])
            install = command(apk + ' add --no-cache --no-progress ' + ' '.join(packages) +
                              '; echo tools-apk-status=$?', r'^tools-apk-status=\d+$',
                              seconds=1200 if args.docker else 600)
            if 'tools-apk-status=0' not in install.splitlines():
                raise RuntimeError(install[-2000:])
            if args.filesystem_tools:
                guest_suite('filesystems', ['ext2 remount passed', 'ext3 remount passed', 'xfs remount passed',
                                            'FUSE copy-up passed'])
            if args.oci:
                guest_suite('oci', ['pid=1', 'harmosail-oci', 'OCI container passed'])
            if args.docker:
                guest_suite('docker', ['pid=1', 'harmosail-docker', 'Docker bridge container passed'], seconds=480)
        if (artifact/'full/sdk/virtio').is_dir():
            def host_power():
                info = shell('hidumper -s BatteryService -a "-i"')
                capacity = int(re.search(r'^capacity:\s*(\d+)', info, re.M)[1])
                plugged = int(re.search(r'^pluggedType:\s*(\d+)', info, re.M)[1])
                return capacity, plugged
            before = host_power()
            reading = command('cd /sys/class/power_supply && cat battery/capacity kernarium-mains/online battery/present; cd /data',
                              r'^\d{1,3}\n[01]\n1$')
            capacity, online = map(int, re.search(r'^(\d+)\n([01])\n1$', reading, re.M).groups())
            after = host_power()
            if not min(before[0], after[0]) <= capacity <= max(before[0], after[0]) or online not in {
                int(plug in (1, 2, 3)) for _, plug in (before, after)
            }:
                raise RuntimeError(f'Host battery {before}, {after}; guest capacity {capacity}, online {online}')
            (dest/'battery.txt').write_text(reading)
        has_display = (artifact/'full/sdk/virtio/display.cpp').is_file()
        if has_display:
            from uml_display_test import verify_display
            input_backend = artifact/'full/sdk/virtio/touch.cpp'
            scanout = verify_display(command, write_guest_file, shell, wait, hdc, dest, nonce,
                                     input_backend.is_file())
            if input_backend.is_file() and 'harmosail_keyboard_start' in input_backend.read_text():
                from uml_display_test import verify_hid
                scanout['keyboard_evdev'] = verify_hid(command, shell, wait, nonce, 'Keyboard')
                if (artifact/'full/sdk/virtio/device/input/virtio/hardware_reports.cpp').is_file():
                    scanout['mouse_evdev'] = verify_hid(command, shell, wait, nonce, 'Mouse')
        armv7 = artifact/'full/armv7-test.elf'
        if armv7.is_file():
            path = '/tmp/armv7-' + nonce
            write_guest_file(armv7.read_bytes(), path)
            reply = command(f'chmod +x {path} && {path}; echo arm-status=$?', r'^harmosail-armv7\narm-status=42$')
            (dest/'armv7.txt').write_text(reply)
        command('uname -a', r'^Linux harmosail 6\.18\.60\S* .+ aarch64(?: Linux)?\n# ')
        uname = re.search(r'^Linux harmosail .+ aarch64(?: Linux)?$', console, re.M).group()
        result = dict(passed=True, model=shell('param get const.product.model'),
                      api=shell('param get const.ohos.apiversion'), uname=uname, pid1=pid1,
                      challenge=nonce, checks=['kernel-exec-init', 'busybox-ash', 'pid1-comm',
                      'guest-file-roundtrip', 'interactive-uname'], sources=(artifact/'source.txt').read_text().splitlines(), **hashes)
        if alpine:
            result.update(distribution='Alpine 3.24.2', package='jq', version=package_version)
            result['checks'] += ['writable-distribution-root', 'apk-online-install', 'installed-command-after-restart']
        if args.openrc:
            result['checks'] += ['alpine-init-pid1', 'openrc-default-runlevel', 'openrc-local-service']
        if args.kernel_features:
            result['checks'] += ['ctrl-c-foreground-job', 'uts-namespace', 'overlay-copy-up', 'loop-block-io', 'rootfs-trim', 'fuse-device-node']
        if args.filesystem_tools:
            result['checks'] += ['ext2-remount', 'ext3-remount', 'xfs-remount', 'fuse-copy-up']
        if args.oci:
            result['checks'] += ['runc-oci-pid-and-uts-isolation']
        if args.grow_root:
            result.update(rootfs_kib_before=initial_blocks, rootfs_kib_after=grown_blocks)
            result['checks'] += ['ext4-root-capacity-after-restart']
        if args.docker:
            result['checks'] += ['docker-engine-bridge-container']
        if has_display:
            result['scanout'] = scanout
            result['checks'] += ['virtio-gpu-guest-pixels-on-phone']
            if 'evdev' in scanout:
                result['checks'] += ['arkui-touch-to-guest-evdev']
        if armv7.is_file():
            result['checks'] += ['armv7-elf-thumb-vfp-linux-syscall']
        if (artifact/'full/sdk/virtio').is_dir():
            result.update(battery_capacity=capacity, external_power=online, host_power_before=before, host_power_after=after)
            result['checks'] += ['virtio-battery-matches-harmony']
        if args.memory_setting:
            result.update(selected_boot_ram_mib=selected_ram, guest_memtotal_kib=mem_kib)
            result['checks'] += ['memory-setting-after-restart']
        if storage_network:
            result.update(storage_network)
            result['checks'] += ['ext4-sync-mount', 'force-stop-reopen-read', 'guest-ipv4', 'external-http']
        snapshot = f'/data/local/tmp/harmosail-shell-{nonce}.jpeg'
        try:
            if 'success: snapshot' in shell(f'snapshot_display -f {snapshot}'):
                subprocess.run([*hdc, 'file', 'recv', snapshot, str(dest/'screen.jpeg')], timeout=30, check=True)
        finally:
            shell(f'rm -f {snapshot}')
        report.write_text(json.dumps(result, ensure_ascii=False, indent=2) + '\n')
        print(report.read_text())
    finally:
        (dest/'console.txt').write_text(console)
        shell(f'rm -f {layout}')


if __name__ == '__main__':
    main()
