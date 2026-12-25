#!/usr/bin/env python3
"""Decrypt the Actions UML SDK and link the kernel backends into this HAP project.

Usage:
  python scripts/integrate-uml-sdk.py <uml-sdk.cms> [android-stock-boot-dir]
"""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile

ROOT = Path(__file__).resolve().parents[1]
TRANSFER = ROOT / '.local/transfer'
WORK = ROOT / '.work/cloud/sdk'
NDK = Path(os.environ.get('DEVECO_SDK_HOME', r'D:/Program Files/Huawei/DevEco Studio/sdk')) / 'default/openharmony/native'
LIBS = ROOT / 'entry/libs/arm64-v8a'
BOOT = ROOT / '.work/uml-sdk'


def run(args, **kwargs):
    print('+', ' '.join(str(a) for a in args), flush=True)
    subprocess.run([str(a) for a in args], check=True, **kwargs)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('cms', type=Path, help='encrypted uml-sdk.cms from Actions artifact harmosail-sdk-sealed')
    p.add_argument('android_boot', type=Path, nargs='?', help='directory holding initramfs.cpio and blank-data.img.zst')
    a = p.parse_args()

    cert, key = TRANSFER / 'cert.pem', TRANSFER / 'key.pem'
    if not cert.is_file() or not key.is_file():
        raise SystemExit('Missing .local/transfer/{cert,key}.pem')
    if not (NDK / 'llvm/bin/clang.exe').is_file():
        raise SystemExit(f'OHOS NDK clang not found under {NDK}')

    WORK.parent.mkdir(parents=True, exist_ok=True)
    tgz = WORK.parent / 'sdk.tar.gz'
    run(['openssl', 'cms', '-decrypt', '-binary', '-inform', 'DER',
         '-in', a.cms.resolve(), '-recip', cert, '-inkey', key, '-out', tgz])
    WORK.mkdir(parents=True, exist_ok=True)
    with tarfile.open(tgz, 'r:gz') as tar:
        tar.extractall(WORK)
    for line in (WORK / 'SHA256SUMS').read_text().splitlines():
        digest, _, name = line.strip().partition('  ')
        target = WORK / name.lstrip('./')
        if not target.is_file() or hashlib.sha256(target.read_bytes()).hexdigest() != digest:
            raise SystemExit(f'SHA256SUMS mismatch: {name}')

    sdk = WORK / 'full/sdk'
    if not (sdk / 'kernel.o').is_file() or not (sdk / 'host.json').is_file():
        raise SystemExit('Decrypted SDK lacks full/sdk/kernel.o or host.json')
    BOOT.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(WORK / 'uml-boot.o', BOOT / 'uml-boot.o')

    env = os.environ.copy()
    llvm = str(NDK / 'llvm/bin')
    env['PATH'] = llvm + os.pathsep + env.get('PATH', '')
    env['DEVECO_SDK_HOME'] = str(NDK.parents[2])
    LIBS.mkdir(parents=True, exist_ok=True)

    run([sys.executable, ROOT / 'scripts/link-uml-target.py', sdk,
         LIBS / 'libharmosail_linux.so', '--ndk', NDK], env=env)
    for extra in ('libharmosail_net.so', 'libharmosail_virtio.so',
                  'libharmosail_kernarium_full.so'):
        built = LIBS / extra
        if built.is_file():
            print('backend ready:', built)

    if a.android_boot is not None:
        boot = a.android_boot.resolve()
        run([sys.executable, ROOT / 'scripts/link-uml-android.py', sdk,
             boot / 'initramfs.cpio', LIBS / 'libharmosail_android.so', '--ndk', NDK], env=env)
    else:
        (LIBS / 'libharmosail_android.so').unlink(missing_ok=True)

    print('UML SDK integrated. Now run hvigorw assembleHap --no-daemon.')


if __name__ == '__main__':
    main()
