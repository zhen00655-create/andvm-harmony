#!/usr/bin/env python3
"""Build and install HarmoSail with a checked Actions object, then observe a cold ARM64 boot."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import subprocess
import sys
import tempfile
import time
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
BUNDLE = 'cn.garychang.harmonsail'
HAP = ROOT / 'entry/build/default/outputs/default/HarmoSail.hap'


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def controls(tree):
    result = {}
    attrs = tree.get('attributes', {})
    if attrs.get('id'):
        result[attrs['id']] = attrs
    for child in tree.get('children', []):
        result.update(controls(child))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--artifact', required=True, type=Path)
    parser.add_argument('--target', required=True)
    parser.add_argument('--also-test-rv32', action='store_true',
                        help='exercise the RV32 terminal in the same signed HAP before the ARM64 boot')
    args = parser.parse_args()
    artifact = args.artifact.resolve()
    subprocess.run(['shasum', '-a', '256', '-c', 'SHA256SUMS'], cwd=artifact, check=True)
    obj = artifact / 'uml-boot.o'
    if not re.search(r'^[0-9a-f]{64}  \./uml-boot\.o$', (artifact / 'SHA256SUMS').read_text(), re.M):
        raise RuntimeError('Missing boot object checksum')
    sdk = ROOT / '.work/uml-sdk'
    sdk.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=sdk, delete=False) as temp:
        staged = Path(temp.name)
    try:
        shutil.copyfile(obj, staged)
        os.replace(staged, sdk / obj.name)
    finally:
        staged.unlink(missing_ok=True)
    subprocess.run([ROOT / 'scripts/build.sh'], cwd=ROOT, check=True)
    sha = digest(obj)
    with ZipFile(HAP) as package:
        native = package.read('libs/arm64-v8a/libharmosail.so')
        if sha.encode() not in native or (artifact / 'rootfs.cpio').read_bytes() not in native:
            raise RuntimeError('Signed HAP does not contain the selected ARM64 boot artifact')
    hdc = ['hdc', '-t', args.target]

    def shell(command):
        return subprocess.check_output([*hdc, 'shell', command], text=True, timeout=25).strip()

    dest = ROOT / '.work/uml-boot-device'
    dest.mkdir(parents=True, exist_ok=True)
    report = dest / 'report.json'
    report.unlink(missing_ok=True)
    if args.also_test_rv32:
        subprocess.run([sys.executable, ROOT / 'scripts/test-device.py', '--target', args.target], check=True)
    else:
        install = subprocess.check_output([*hdc, 'install', HAP], text=True, timeout=90)
        if 'install bundle successfully' not in install:
            raise RuntimeError(install)
    nonce = secrets.token_hex(4)
    layout = f'/data/local/tmp/harmosail-uml-{nonce}.json'
    shell(f'aa force-stop {BUNDLE}')
    reply = shell(f'aa start -b {BUNDLE} -a EntryAbility --ps challenge {nonce} --ps backend checkpoint')
    if 'successfully' not in reply:
        raise RuntimeError(reply)
    screen = {}
    opened = False
    try:
        until = time.monotonic() + 30
        while time.monotonic() < until:
            if 'saved to' in shell(f'uitest dumpLayout -b {BUNDLE} -p {layout}'):
                nodes = controls(json.loads(shell(f'cat {layout}')))
                if not opened and 'uml-boot' in nodes:
                    x1, y1, x2, y2 = map(int, re.findall(r'-?\d+', nodes['uml-boot']['bounds']))
                    shell(f'uitest uiInput click {(x1 + x2) // 2} {(y1 + y2) // 2}')
                    opened = True
                screen = {name: node.get('text', '') for name, node in nodes.items()}
                if screen.get('uml-console'):
                    break
            time.sleep(.3)
    finally:
        shell(f'rm -f {layout}')
    log = screen.get('uml-console', '').strip()
    (dest / 'console.txt').write_text(log + '\n')
    lines = log.splitlines()
    if (not opened or screen.get('uml-status') != '内核已输出首条日志' or
            not lines or not re.fullmatch(r'Linux version 6\.18\.60\S* \(harmosail@actions\) .+', lines[0]) or
            f"HarmoSail initramfs: /init and AArch64 /bin/busybox, {(artifact / 'rootfs.cpio').stat().st_size} bytes" not in lines or
            not re.search(rf'\bconsole=tty0 harmosail\.boot={nonce} root=98:0\b', log) or
            not re.search(r'RAM 50331648 B · stack [1-9]\d* B', log) or
            'CPU 0 online · stack magic OK' not in lines or lines[-1] != sha):
        raise RuntimeError(f'Unexpected boot result, challenge {nonce}, screen {screen!r}')
    result = dict(passed=True, stage='start_kernel_banner_before_setup_arch', challenge=nonce,
                  model=shell('param get const.product.model'), api=shell('param get const.ohos.apiversion'),
                  initramfs_sha256=digest(artifact / 'rootfs.cpio'),
                  linux_banner=lines[0], console=log, hap_sha256=digest(HAP), object_sha256=sha,
                  sources=(artifact / 'source.txt').read_text().splitlines())
    report.write_text(json.dumps(result, ensure_ascii=False, indent=2) + '\n')
    print(report.read_text())


if __name__ == '__main__':
    main()
