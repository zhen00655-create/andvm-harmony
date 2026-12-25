#!/usr/bin/env python3
"""Exercise stock Android through the HarmoSail disk picker, then restore the previous disk."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import secrets
import shlex
import subprocess
import time

from android_milestones import LATE_STAGES, STAGES, observe, reached
from uml_device_ui import console_delta, position

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--target', required=True)
p.add_argument('--hap', required=True, type=Path)
p.add_argument('--download', required=True, help='verified stock .img filename already in the phone Downloads folder')
p.add_argument('--output', required=True, type=Path)
p.add_argument('--until', choices=STAGES, default='first-stage')
p.add_argument('--timeout', type=int, help='maximum time in seconds to observe this single Android boot')
p.add_argument('--observe-bootloader', action='store_true', help='also verify that a bootloader request parks the guest')
p.add_argument('--memory-mib', type=int, choices=(768, 1024, 1536, 2048),
               help='select this memory size for Android and restore the previous setting for Linux')
args = p.parse_args()
if args.timeout is not None and args.timeout < 1:
    p.error('the boot timeout must be positive')
if not re.fullmatch(r'[a-zA-Z0-9_-]+\.img', args.download):
    p.error('expected a simple .img filename')
out = args.output
out.mkdir(parents=True, exist_ok=True)
hdc = ['hdc', '-t', args.target]
layout = '/data/local/tmp/harmosail-android-' + secrets.token_hex(6) + '.json'
bundle = 'cn.garychang.harmonsail'
label = args.download[:-4]
digest = '0f2e14ed443981f10bd57eb3c9798f9268e87259e6fb14d4477f318eabca7e1a'


def shell(command):
    return subprocess.check_output([*hdc, 'shell', command], text=True, timeout=60).strip()


def nodes(global_ui):
    scope = '' if global_ui else ' -b '+bundle
    if 'saved to' not in shell('uitest dumpLayout'+scope+' -p '+layout):
        return []
    def walk(tree):
        yield tree.get('attributes', {})
        for child in tree.get('children', []):
            yield from walk(child)
    return list(walk(json.loads(shell('cat '+layout))))


def find(text, global_ui=False, seconds=45):
    end = time.monotonic()+seconds
    while time.monotonic() < end:
        for node in nodes(global_ui):
            if text in (node.get('id'), node.get('text')):
                return node
        time.sleep(.3)
    raise RuntimeError('missing control '+text)


def click(text, global_ui=False):
    shell('uitest uiInput click '+position(find(text, global_ui)))


def capture(name):
    remote = layout.removesuffix('.json')+'.jpeg'
    try:
        if 'success: snapshot' not in shell('snapshot_display -f '+remote):
            raise RuntimeError('Could not capture the HarmoSail screen')
        subprocess.run([*hdc, 'file', 'recv', remote, str(out/name)], check=True, timeout=45)
    finally:
        shell('rm -f '+remote)


def select_memory(value):
    click('uml-memory')
    option = '下次启动使用默认内存' if value == '默认' else '下次启动使用 '+value
    click(option, True)
    find('内存 · '+value)


def switch():
    pid = shell('pidof '+bundle)
    time.sleep(2)  # Flush PersistentStorage's selection before the process restarts.
    click('uml-restart-system')
    for _ in range(75):
        new_pid = shell('pidof '+bundle)
        if new_pid.isdigit() and pid != new_pid:
            return new_pid
        time.sleep(.5)
    raise RuntimeError('No HarmoSail process restart')


source = '/storage/media/100/local/files/Docs/Download/'+args.download
if shell('sha256sum '+shlex.quote(source)).split()[0] != digest:
    p.error('the Android download differs from the stock release')
installation = subprocess.check_output([*hdc, 'install', args.hap], text=True)
if 'install bundle successfully' not in installation:
    raise RuntimeError(installation)
shell('aa force-stop '+bundle)
shell('aa start -b '+bundle+' -a EntryAbility')
original = find('uml-starter', seconds=120)['text'].removeprefix('启动盘 · ')
if original == label:
    p.error('select an independent Linux disk before this test')
report = dict(stock_sha256=digest, hap_sha256=hashlib.sha256(args.hap.read_bytes()).hexdigest(),
              model=shell('param get const.product.model'), passed=False, restored=False)
original_memory = find('uml-memory')['text'].removeprefix('内存 · ')
report.update(original_disk=original, original_memory=original_memory)
try:
    if args.memory_mib:
        select_memory(f'{args.memory_mib} MiB')
    click('uml-starter')
    # Reuse an existing import and its userdata on subsequent test runs.
    choices = nodes(True)
    if any(n.get('text') == '下次启动 '+label for n in choices):
        click('下次启动 '+label, True)
    else:
        click('导入 Android 系统盘', True)
        try:
            find(args.download, True, 6)
        except RuntimeError:
            click('下载', True)
        click(args.download, True)
        click('完成', True)
    find('启动盘 · '+label, seconds=210)
    report['android_process'] = switch()
    end = time.monotonic() + (args.timeout or (1200 if args.until in LATE_STAGES else 300))
    next_wake = 0
    previous = ''
    last_report = {}
    composer_aborts = set()
    with (out/'android-console.txt').open('w', buffering=1) as serial:
        while time.monotonic() < end:
            if time.monotonic() >= next_wake:
                if shell('pidof '+bundle) != report['android_process']:
                    raise RuntimeError('The Android HAP process ended before the requested milestone')
                shell('power-shell wakeup')
                next_wake = time.monotonic() + 50
            try:
                snapshot = find('uml-console', seconds=12)['text']
            except RuntimeError:
                if shell('pidof '+bundle) != report['android_process']:
                    raise
                shell('aa start -b '+bundle+' -a EntryAbility')
                snapshot = find('uml-console', seconds=30)['text']
                if shell('pidof '+bundle) != report['android_process']:
                    raise RuntimeError('The HAP restarted while bringing its terminal to the foreground')
            # Keep serial evidence on disk even if the device disconnects later.
            serial.write(console_delta(previous, snapshot))
            serial.flush()
            previous = snapshot
            observe(report, snapshot)
            composer_aborts.update(re.findall(r"init: Service 'surfaceflinger' \(pid (\d+)\) received SIGABRT", snapshot))
            report['surfaceflinger_aborts'] = len(composer_aborts)
            ram = re.search(r'Memory: [0-9]+K/([0-9]+)K available', snapshot)
            if ram:
                report['guest_ram_kib'] = int(ram[1])
            if last_report != report:
                (out/'report.json').write_text(json.dumps(report, indent=2)+'\n')
                last_report = report.copy()
            if (reached(report, args.until) or 'Kernel panic' in snapshot or 'ARM64 UML:' in snapshot
                    or 'Restarting system with command' in snapshot):
                break
            time.sleep(.5)
    if args.observe_bootloader:
        find('来宾请求进入引导程序，已停止', seconds=180)
        if shell('pidof '+bundle) != report['android_process']:
            raise RuntimeError('HarmoSail restarted instead of preserving the bootloader request')
        snapshot = find('uml-console')['text']
        report['bootloader_parked'] = "Restarting system with command 'bootloader" in snapshot
        if snapshot != previous:
            (out/'bootloader-console.txt').write_text(snapshot)
        if not report['bootloader_parked']:
            raise RuntimeError('missing kernel bootloader request')
    capture('android.jpeg')
    if args.until == 'boot-complete' and any(n.get('id') == 'uml-display-toggle' for n in nodes(False)):
        click('uml-display-toggle')
        try:
            find('uml-display')
            capture('android-display.jpeg')
        finally:
            click('uml-display-toggle')
    report['passed'] = reached(report, args.until) and report['system_partitions'] and report['data_partitions']
    if args.memory_mib:
        report['passed'] = report['passed'] and report.get('guest_ram_kib') == args.memory_mib * 1024
finally:
    try:
        # Bring the signed app back if Android stopped the app process or the
        # screen went to sleep while ART was preparing its first boot.
        shell('power-shell wakeup')
        if not any(node.get('id') == 'uml-memory' for node in nodes(False)):
            shell('aa force-stop '+bundle)
            shell('aa start -b '+bundle+' -a EntryAbility --ps backend disks')
            find('uml-memory', seconds=90)
        if args.memory_mib and find('uml-memory')['text'] != '内存 · '+original_memory:
            select_memory(original_memory)
        if find('uml-starter')['text'] != '启动盘 · '+original:
            click('uml-starter')
            click('下次启动 '+original, True)
            report['linux_process'] = switch()
        find('启动盘 · '+original, seconds=120)
        report['restored'] = True
    finally:
        shell('rm -f '+layout)
        (out/'report.json').write_text(json.dumps(report, indent=2)+'\n')
print(json.dumps(report))
if not report['passed']:
    raise RuntimeError('Android init milestone missing from guest console')
