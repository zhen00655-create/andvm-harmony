#!/usr/bin/env python3
"""Verify an ARM64 Actions artifact and produce a native UML HAP."""
import argparse
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
from zipfile import ZIP_STORED, ZipFile

ROOT = Path(__file__).resolve().parents[1]
HAP = ROOT / 'entry/build/default/outputs/default/AndVMHarmony.hap'
LIB = ROOT / 'entry/libs/arm64-v8a/libharmosail_linux.so'


def sha(data):
    return hashlib.sha256(data).hexdigest()


# Hvigor strips ELF symbols. Compare every file-backed load segment, masking
# section-table metadata changed by llvm-strip in the first ELF header.
def segments(blob):
    off = struct.unpack_from('<Q', blob, 32)[0]
    stride, count = struct.unpack_from('<HH', blob, 54)
    spans = []
    for i in range(count):
        kind, flags, at, va, _, size, memsz, align = struct.unpack_from('<IIQQQQQQ', blob, off + i * stride)
        if kind == 1:
            data = bytearray(blob[at:at + size])
            if at == 0:
                data[40:48] = bytes(8)
                data[60:64] = bytes(4)
            spans.append((flags, va, memsz, align, sha(data)))
    return spans


DESKTOP_DISK = 'debian-13-plasma-wayland.erofs'
DESKTOP_FILE = DESKTOP_DISK + '.zst'


def digest_stream(stream):
    digest = hashlib.sha256()
    for chunk in iter(lambda: stream.read(1024 * 1024), b''):
        digest.update(chunk)
    return digest.hexdigest()


@contextmanager
def desktop_resources(artifact):
    directory = ROOT/'entry/src/main/resources/rawfile/desktop'
    if directory.exists():
        raise RuntimeError('Desktop staging directory already exists. Inspect it before rebuilding.')
    if artifact is None:
        yield None
        return
    record = json.loads((artifact/'release-manifest.json').read_text())
    disk = record['artifacts'][DESKTOP_DISK]
    image = artifact/DESKTOP_FILE
    inventory = (artifact/(DESKTOP_DISK + '.packages.tsv')).read_bytes()
    packages = {line.split(b'\t')[0].split(b':')[0] for line in inventory.splitlines()}
    cli = set((ROOT/'kernel/uml/rootfs/plasma/cli-packages').read_bytes().splitlines())
    if (record['architecture'] != 'aarch64' or disk['size'] != disk['disk']['size']
            or sha(inventory) != disk['package_inventory']['sha256']
            or {b'chromium', b'plasma-desktop', b'kwin-wayland'} & packages
            or not cli.union({b'weston', b'foot', b'mousepad', b'thunar'}) <= packages):
        raise RuntimeError('Expected a verified ARM64 Debian mobile desktop inventory')
    manifest_line = disk['sha256'] + '  ' + DESKTOP_DISK
    if manifest_line not in (artifact/'SHA256SUMS').read_text().splitlines():
        raise RuntimeError('Desktop manifest checksum mismatch')
    directory.mkdir()
    try:
        staged = directory/DESKTOP_FILE
        shutil.copyfile(image, staged)
        with subprocess.Popen(['zstd', '-dc', staged], stdout=subprocess.PIPE) as decoder:
            # Use the same logical output boundaries as decompressStarter.
            empty = bytes(64 * 1024)
            allocated = 0
            logical = 0
            digest = hashlib.sha256()
            for block in iter(lambda: decoder.stdout.read(len(empty)), b''):
                digest.update(block)
                logical += len(block)
                if block != empty[:len(block)]:
                    allocated += (len(block) + 4095) // 4096 * 4096
            if decoder.wait() or logical != disk['size'] or digest.hexdigest() != disk['sha256']:
                raise RuntimeError('Desktop disk checksum mismatch')
        with staged.open('rb') as stream:
            digest = digest_stream(stream)
        (directory/'manifest.json').write_text(json.dumps(dict(size=disk['size'], sha256=disk['sha256'],
            allocated=allocated, compressed=staged.stat().st_size)) + '\n')
        yield digest
    finally:
        shutil.rmtree(directory)


def build(artifact, ndk, android_boot=None, desktop_starter=None, *, unsigned=False, release_app=False):
    if release_app and (not unsigned or not desktop_starter):
        raise ValueError('Release APP requires --unsigned and --desktop-starter')
    output = HAP.with_name("AndVMHarmony-unsigned.hap") if unsigned else HAP
    sdk = artifact / 'full/sdk'
    subprocess.run(['shasum', '-a', '256', '-c', 'SHA256SUMS'], cwd=artifact,
                   stdout=subprocess.DEVNULL, check=True)
    manifest = set((artifact / 'SHA256SUMS').read_text().splitlines())
    for path in [*(f for f in sdk.rglob('*') if f.is_file()), artifact/'rootfs.cpio']:
        if f'{sha(path.read_bytes())}  ./{path.relative_to(artifact)}' not in manifest:
            raise RuntimeError(f'Unverified artifact input {path}')
    full_dir = Path(os.environ['RUNNER_TEMP']) / 'kernarium-ohos'
    subprocess.run([sys.executable, ROOT/'scripts/compile-complete-kernarium.py',
                    ROOT/'upstream', full_dir, '--ndk', ndk], check=True)
    full_lib = LIB
    for name in ('libharmosail_linux_kernarium.so', 'libharmosail_blocks.so', 'libharmosail_debian_aot.so'):
        LIB.with_name(name).unlink(missing_ok=True)
    subprocess.run([sys.executable, ROOT/'scripts/link-uml-target.py', sdk, full_lib,
                    '--ndk', ndk],
                   env={**os.environ, 'HARMOSAIL_COMPLETE_BACKEND': str(full_dir)}, check=True)
    subprocess.run([sys.executable, ROOT/'scripts/check-kernarium-link.py', full_lib,
                    '--tools', ndk/'llvm/bin'], check=True)
    android_lib = LIB.with_name('libharmosail_android.so')
    if android_boot:
        subprocess.run([sys.executable, ROOT/'scripts/link-uml-android.py', sdk,
                        android_boot/'initramfs.cpio', android_lib, '--ndk', ndk], check=True)
    else:
        android_lib.unlink(missing_ok=True)
    notices = ROOT / 'entry/src/main/resources/rawfile/native-licenses'
    notices.mkdir(parents=True, exist_ok=True)
    graphics = os.environ.get('HARMOSAIL_VIRGL_PREFIX')
    for name in ('virglrenderer', 'epoxy'):
        notice = notices/(name+'-COPYING.txt')
        if graphics:
            shutil.copyfile(Path(graphics)/'share/licenses'/name/'COPYING', notice)
        else:
            notice.unlink(missing_ok=True)
    for name in ('venus-protocol', 'vulkan-headers'):
        notice = notices/(name+'-COPYING.txt')
        license_file = graphics and Path(graphics)/'share/licenses'/name/'COPYING'
        if license_file and license_file.is_file():
            shutil.copyfile(license_file, notice)
        else:
            notice.unlink(missing_ok=True)
    shutil.copyfile(ROOT/'third_party/weston/COPYING', notices/'Weston-COPYING.txt')
    shutil.copyfile(ROOT/'third_party/kernarium/LICENSE', notices/'Kernarium-LICENSE.txt')
    if desktop_starter:
        shutil.copyfile(ROOT/'third_party/dsh/LICENSE-DSH', notices/'DeepSeek-Harness-LICENSE.txt')
    else:
        (notices/'DeepSeek-Harness-LICENSE.txt').unlink(missing_ok=True)
    for name in ('arm64emu-user-LICENSE.txt', 'arm64emu-user-NOTICE.txt', 'Kernarium-blocks-NOTICE.md'):
        (notices/name).unlink(missing_ok=True)
    network_lib = LIB.with_name('libharmosail_net.so')
    if (sdk/'net').is_dir():
        for license_file in (ROOT/'third_party/network-licenses').glob('*.txt'):
            shutil.copyfile(license_file, notices/license_file.name)
        for name in ('LICENSE', 'COPYRIGHT'):
            shutil.copyfile(sdk/'net'/name, notices/f'libslirp-{name}.txt')
    else:
        network_lib.unlink(missing_ok=True)
    virtio_lib = LIB.with_name('libharmosail_virtio.so')
    if not (sdk/'virtio').is_dir():
        virtio_lib.unlink(missing_ok=True)
    with desktop_resources(desktop_starter) as desktop_digest:
        subprocess.run([ROOT/'scripts/build.sh', 'release-app' if release_app else 'debug-hap'], check=True)
    with ZipFile(output) as hap:
        desktop_path = 'resources/rawfile/desktop/' + DESKTOP_FILE
        if desktop_digest:
            if hap.getinfo(desktop_path).compress_type != ZIP_STORED:
                raise RuntimeError('Desktop raw resource must support seekable access')
            with hap.open(desktop_path) as stream:
                if digest_stream(stream) != desktop_digest:
                    raise RuntimeError('Packaged desktop disk differs from verified input')
        elif desktop_path in hap.namelist():
            raise RuntimeError('Unexpected desktop disk in development build')
        android_path = 'libs/arm64-v8a/' + android_lib.name
        if android_boot:
            android_blob = hap.read(android_path)
            if ((android_boot/'initramfs.cpio').read_bytes() not in android_blob
                    or segments(android_blob) != segments(android_lib.read_bytes())):
                raise RuntimeError('Android kernel or stock initramfs mismatch in signed HAP')
        elif android_path in hap.namelist():
            raise RuntimeError('Unexpected Android kernel in Linux-only HAP')
        for library in (full_lib, LIB.with_name('libharmosail_kernarium_full.so')):
            if segments(library.read_bytes()) != segments(hap.read('libs/arm64-v8a/' + library.name)):
                raise RuntimeError('Packaged complete backend differs from verified library')
        packed = hap.read('libs/arm64-v8a/libharmosail_linux.so')
        if any('arm64emu' in name or 'libharmosail_blocks' in name or
               'libharmosail_linux_kernarium' in name or 'debian_aot' in name for name in hap.namelist()):
            raise RuntimeError('Unexpected legacy backend or AOT in pure Kernarium HAP')
        if (sdk/'virtio').is_dir() and segments(virtio_lib.read_bytes()) != segments(hap.read('libs/arm64-v8a/libharmosail_virtio.so')):
            raise RuntimeError('Packaged Virtio service differs from the linked program')
        if (sdk/'net').is_dir() and segments(network_lib.read_bytes()) != segments(hap.read('libs/arm64-v8a/libharmosail_net.so')):
            raise RuntimeError('Packaged SLiRP library differs from the linked program')
    rootfs = (artifact/'rootfs.cpio').read_bytes()
    if rootfs not in packed:
        raise RuntimeError('Native library in signed HAP lacks selected initramfs')
    native = segments(LIB.read_bytes())
    if not native or native != segments(packed):
        raise RuntimeError('Packaged native kernel differs from the linked program')
    with output.open('rb') as stream:
        hap_digest = digest_stream(stream)
    return dict(hap_sha256=hap_digest, packaged_kernel_library_sha256=sha(packed),
                kernel_object_sha256=sha((sdk/'kernel.o').read_bytes()), initramfs_sha256=sha(rootfs))


def add_build_arguments(parser):
    parser.add_argument('--desktop-starter', type=Path, help='verified Debian Plasma disk artifact directory')
    parser.add_argument('--android-boot', type=Path, help='verified android-stock-boot artifact directory')
    parser.add_argument('--artifact', type=Path, required=True)
    deveco = Path(os.environ.get('DEVECO_HOME', '/Applications/DevEco-Studio.app/Contents'))
    sdk_root = Path(os.environ.get('DEVECO_SDK_HOME', deveco / 'sdk'))
    parser.add_argument('--ndk', type=Path, default=sdk_root / 'default/openharmony/native')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    add_build_arguments(parser)
    parser.add_argument("--unsigned", action="store_true", help="verify the unsigned HAP for offline signing")
    parser.add_argument('--release-app', action='store_true', help='build a full Release APP for local distribution signing')
    args = parser.parse_args()
    build(args.artifact.resolve(), args.ndk, args.android_boot, args.desktop_starter,
          unsigned=args.unsigned, release_app=args.release_app)
    print(ROOT/'build/outputs/default/AndVMHarmony-unsigned.app' if args.release_app else
          (HAP.with_name("AndVMHarmony-unsigned.hap") if args.unsigned else HAP))
