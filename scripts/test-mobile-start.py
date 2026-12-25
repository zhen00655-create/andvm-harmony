#!/usr/bin/env python3
"""Time the signed desktop HAP's first launch in an already-created empty app sandbox."""
import argparse
import json
from pathlib import Path
import re
import secrets
import subprocess
import time
from uml_device_ui import controls, position

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--target', required=True)
parser.add_argument('--output', type=Path, required=True)
args = parser.parse_args()
args.output.mkdir(parents=True, exist_ok=True)
bundle = 'cn.garychang.harmonsail'
hdc = ['hdc', '-t', args.target, 'shell']
path = '/data/local/tmp/harmosail-first-' + secrets.token_hex(8) + '.json'
report_path = args.output/'first-start.json'
if report_path.exists():
    parser.error('choose a new output directory for this measurement')


def shell(line, timeout=25):
    return subprocess.check_output([*hdc, line], text=True, timeout=timeout).strip()


def read_ui():
    if 'saved to' not in shell('uitest dumpLayout -b ' + bundle + ' -p ' + path):
        return {}
    return controls(json.loads(shell('cat ' + path)))


def free_bytes():
    return int(shell('df -k /data | tail -1').split()[3]) * 1024


report = dict(before_bytes=free_bytes(), transitions=[])
started = time.monotonic()


def record():
    report_path.write_text(json.dumps(report, indent=2, ensure_ascii=False) + '\n')


try:
    reply = shell(f'aa start -b {bundle} -a EntryAbility')
    if 'success' not in reply.lower():
        raise RuntimeError(reply)
    next_wake = started + 35
    while time.monotonic() - started < 720:
        if time.monotonic() >= next_wake:
            shell('power-shell wakeup')
            next_wake = time.monotonic() + 35
        try:
            ui = read_ui()
        except (ValueError, subprocess.TimeoutExpired, subprocess.CalledProcessError):
            continue
        status = ui.get('mobile-status', {}).get('text', '')
        elapsed = round(time.monotonic() - started, 2)
        if status and (not report['transitions'] or report['transitions'][-1]['status'] != status):
            report['transitions'].append(dict(seconds=elapsed, status=status))
            record()
        if status == '等待准备':
            raise RuntimeError('Bundled disk preparation failed on the phone')
        console = ui.get('uml-console', {}).get('text', '')
        if re.search(r'^debian@debian:[^\n]*\$ ', console, re.M):
            report.update(seconds_until_shell_observed=elapsed, after_bytes=free_bytes())
            record()
            shell('uitest uiInput click ' + position(ui['mobile-settings']))
            try:
                for _ in range(6):
                    receipt = read_ui().get('desktop-preparation', {}).get('text', '')
                    if receipt:
                        report['preparation'] = receipt
                        record()
                        break
                    time.sleep(.4)
                else:
                    raise RuntimeError('No first-run disk preparation receipt')
            finally:
                menu = read_ui().get('settings-done')
                if menu:
                    shell('uitest uiInput click ' + position(menu))
            print(report_path)
            break
        time.sleep(.35)
    else:
        raise RuntimeError('No Debian shell prompt within 12 minutes')
finally:
    shell('rm -f ' + path)
