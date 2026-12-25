#!/usr/bin/env python3
"""Exercise the signed HAP through its visible ArkUI controls. Run on a fresh session."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shlex
import subprocess
import time
import uuid

ROOT = Path(__file__).resolve().parents[1]
BUNDLE = 'cn.garychang.harmonsail'
HAP = ROOT / 'entry/build/default/outputs/default/HarmoSail.hap'
parser = argparse.ArgumentParser()
parser.add_argument('--target', required=True, help='connected HDC target')
parser.add_argument('--hap', type=Path, default=HAP, help='signed HAP to install and verify')
args = parser.parse_args()
hdc = ['hdc', '-t', args.target]
out = ROOT / '.work/device'
out.mkdir(parents=True, exist_ok=True)
remote = '/data/local/tmp/harmosail-' + uuid.uuid4().hex + '.json'

def shell(command):
    return subprocess.check_output(hdc + ['shell', command], timeout=20).decode().strip()

def nodes():
    message = shell(f'uitest dumpLayout -b {BUNDLE} -p {remote}')
    if 'saved to' not in message:
        return {}
    tree = json.loads(shell(f'cat {remote}'))
    found = {}
    def visit(node):
        attr = node.get('attributes', {})
        if attr.get('id'):
            found[attr['id']] = attr
        for child in node.get('children', []):
            visit(child)
    visit(tree)
    return found

def until(predicate, label, timeout=25):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        try:
            values = nodes()
        except subprocess.TimeoutExpired:
            continue
        if 'console' in values and predicate(values):
            return values
        time.sleep(.2)
    raise RuntimeError('Timed out waiting for ' + label)

def position(attr):
    x1, y1, x2, y2 = map(int, re.findall(r'-?\d+', attr['bounds']))
    return f'{(x1+x2)//2} {(y1+y2)//2}'

def click(name):
    items = until(lambda v: name in v, name)
    shell('uitest uiInput click ' + position(items[name]))

def enter(line):
    print("Terminal input", repr(line), flush=True)
    items = until(lambda v: 'command' in v, 'terminal input')
    shell('uitest uiInput inputText ' + position(items['command']) + ' ' + shlex.quote(line))
    until(lambda v: v['command']['text'] == line, 'literal input ' + repr(line))
    click('send')

def console_contains(token):
    return until(lambda v: token in v['console']['text'], repr(token))['console']['text']

def main():
    (out / 'report.json').unlink(missing_ok=True)
    if not args.hap.is_file():
        raise SystemExit(f'Signed HAP does not exist: {args.hap}')
    install = subprocess.check_output(hdc + ['install', str(args.hap.resolve())], timeout=60).decode()
    if 'install bundle successfully' not in install:
        raise RuntimeError(install)
    shell(f'aa force-stop {BUNDLE}')
    if 'successfully' not in shell(f'aa start -a EntryAbility -b {BUNDLE} --ps backend rv32'):
        raise RuntimeError('Could not start HarmoSail')
    console_contains('buildroot login:')
    enter('root')
    console_contains('~ # ')
    enter('uname -smr')
    console_contains('\nLinux 6.1.14 riscv32')
    enter('expr 40 + 2 >/tmp/result')
    enter('cat /tmp/result')
    transcript = console_contains('\n42\n')
    (out / 'console.txt').write_text(transcript)
    enter('sleep 60')
    console_contains('~ # sleep 60')
    click('interrupt')
    enter('echo awake')
    console_contains('\nawake\n')
    enter('poweroff -f')
    until(lambda v: v.get('status', {}).get('text') == '已关闭', 'guest poweroff')
    click('power')
    console_contains('buildroot login:')
    enter('root')
    console_contains('~ # ')
    enter('uname -smr')
    console_contains('\nLinux 6.1.14 riscv32')
    report = {'passed': True, 'bundle': BUNDLE, 'model': shell('param get const.product.model'),
              'api': shell('param get const.ohos.apiversion'),
              'hap_sha256': hashlib.sha256(args.hap.read_bytes()).hexdigest(),
              'checks': ['boot', 'login', 'uname', 'file-roundtrip', 'ctrl-c', 'guest-poweroff', 'cold-restart']}
    (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, ensure_ascii=False))

try:
    main()
finally:
    shell(f'rm -f {remote}')
