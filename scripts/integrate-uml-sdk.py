#!/usr/bin/env python3
"""Decrypt an Actions UML SDK artifact and link the OHOS kernel backends into this project.

Pipeline:
  1. Decrypt/extract uml-sdk.cms, verify SHA256SUMS.
  2. Install uml-boot.o and rootfs.cpio under .work/uml-sdk/.
  3. Build blocks, virtio (optionally with --virgl-prefix), and net (or --net-stub).
  4. Link libharmosail_linux.so and (with --android-ramdisk) libharmosail_android.so.
  5. Optionally run hvigor assembleHap.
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
NDK_DEFAULT = Path(os.environ.get('DEVECO_SDK_HOME', r'D:/Program Files/Huawei/DevEco Studio/sdk')) / 'default/openharmony/native'
LIBS = ROOT / 'entry/libs/arm64-v8a'


def run(args, env=None, cwd=None):
    print('+', ' '.join(str(a) for a in args), flush=True)
    subprocess.run([str(a) for a in args], check=True, env=env, cwd=cwd)


def msys(path: Path) -> str:
    text = path.resolve().as_posix()
    return '/' + text[0].lower() + text[2:] if len(text) > 1 and text[1] == ':' else text


def net_stub(path: Path, ndk: Path, env: dict):
    source = path.with_suffix('.c')
    source.write_text(
        '#include <errno.h>\n'
        '__attribute__((visibility("default"))) void harmosail_net_poll(void) {}\n'
        '__attribute__((visibility("default"))) void harmosail_net_close(void) {}\n'
        '__attribute__((visibility("default"))) int harmosail_ssh_forward(int e) { (void)e; return -ENOSYS; }\n'
        '__attribute__((visibility("default"))) int darwin_uml_net_open(unsigned char m[6], unsigned int *u) { (void)m; (void)u; return -ENOSYS; }\n'
        '__attribute__((visibility("default"))) int darwin_uml_net_irq_fd(void) { return -1; }\n'
        '__attribute__((visibility("default"))) int darwin_uml_net_read(void *b, unsigned long n) { (void)b; (void)n; return -ENOSYS; }\n'
        '__attribute__((visibility("default"))) int darwin_uml_net_write(const void *b, unsigned long n) { (void)b; (void)n; return -ENOSYS; }\n'
    )
    cc = ndk / 'llvm/bin/clang'
    if os.name == 'nt' and not cc.exists() and Path(str(cc) + '.exe').is_file():
        cc = Path(str(cc) + '.exe')
    run([cc, '--target=aarch64-linux-ohos', '--sysroot=' + str(ndk / 'sysroot'),
         '-shared', '-fPIC', '-Wl,-soname,libharmosail_net.so', '-o', path, source], env=env)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('cms', type=Path, help='uml-sdk.cms from artifact harmosail-sdk-sealed')
    p.add_argument('--sdk-dir', type=Path, help='pre-extracted artifact directory (skips decryption)')
    p.add_argument('--ndk', type=Path, default=NDK_DEFAULT)
    p.add_argument('--android-ramdisk', type=Path, help='stock Android 17 initramfs.cpio')
    p.add_argument('--virgl-prefix', type=Path, help='OHOS Virgl/Epoxy prefix built by build-virgl.py')
    p.add_argument('--blocks-assembler', help='clang 18+ used to assemble SME2 kernels (Android NDK 29 clang)')
    p.add_argument('--net-stub', action='store_true', help='link a no-network stub when the GLib cross build is unavailable')
    p.add_argument('--skip-hap', action='store_true')
    a = p.parse_args()

    if a.sdk_dir:
        artifact = a.sdk_dir.resolve()
    else:
        cert, key = TRANSFER / 'cert.pem', TRANSFER / 'key.pem'
        if not cert.is_file() or not key.is_file():
            raise SystemExit('Missing .local/transfer/{cert,key}.pem')
        work = ROOT / '.work/cloud'
        work.mkdir(parents=True, exist_ok=True)
        tgz = work / 'sdk.tar.gz'
        run(['openssl', 'cms', '-decrypt', '-binary', '-inform', 'DER', '-in', a.cms.resolve(),
             '-recip', cert, '-inkey', key, '-out', tgz])
        artifact = work / 'sdk'
        artifact.mkdir(parents=True, exist_ok=True)
        with tarfile.open(tgz, 'r:gz') as tar:
            tar.extractall(artifact)
        for line in (artifact / 'SHA256SUMS').read_text().splitlines():
            digest, _, name = line.strip().partition('  ')
            target = artifact / name.lstrip('./')
            if not target.is_file() or hashlib.sha256(target.read_bytes()).hexdigest() != digest:
                raise SystemExit(f'SHA256SUMS mismatch: {name}')

    sdk = artifact / 'full/sdk'
    if not (sdk / 'kernel.o').is_file() or not (sdk / 'host.json').is_file():
        raise SystemExit(f'SDK lacks full/sdk/kernel.o or host.json under {artifact}')

    boot = ROOT / '.work/uml-sdk'
    boot.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(artifact / 'uml-boot.o', boot / 'uml-boot.o')
    shutil.copyfile(artifact / 'rootfs.cpio', boot / 'rootfs.cpio')
    LIBS.mkdir(parents=True, exist_ok=True)

    env = os.environ.copy()
    env['PATH'] = str(a.ndk / 'llvm/bin') + os.pathsep + env.get('PATH', '')
    env['DEVECO_SDK_HOME'] = str(a.ndk.parents[2])
    if a.blocks_assembler:
        env['HARMOSAIL_BLOCK_ASSEMBLER'] = a.blocks_assembler
    if a.virgl_prefix:
        env['HARMOSAIL_VIRGL_PREFIX'] = str(a.virgl_prefix.resolve())

    blocks = LIBS / 'libharmosail_blocks.so'
    if not blocks.is_file():
        run(['bash', msys(ROOT / 'scripts/build-kernarium-blocks.sh'),
             msys(sdk / 'blocks'), msys(blocks), msys(a.ndk)], env=env)
    virtio = LIBS / 'libharmosail_virtio.so'
    if not virtio.is_file() or a.virgl_prefix:
        run([sys.executable, ROOT / 'scripts/link-uml-virtio.py', sdk, virtio, '--ndk', a.ndk], env=env)
    net = LIBS / 'libharmosail_net.so'
    if a.net_stub and not net.is_file():
        net_stub(net, a.ndk, env)
    if not net.is_file():
        raise SystemExit('libharmosail_net.so is missing; build it on Linux or pass --net-stub')

    run([sys.executable, ROOT / 'scripts/link-uml-target.py', sdk,
         LIBS / 'libharmosail_linux.so', '--ndk', a.ndk, '--reuse-devices'], env=env)
    android = LIBS / 'libharmosail_android.so'
    if a.android_ramdisk:
        run([sys.executable, ROOT / 'scripts/link-uml-android.py', sdk,
             a.android_ramdisk.resolve(), android, '--ndk', a.ndk], env=env)
    else:
        android.unlink(missing_ok=True)

    if not a.skip_hap:
        hvigor = a.ndk.parents[2] / 'tools/hvigor/bin/hvigorw.bat'
        if os.name == 'nt' and hvigor.is_file():
            run([hvigor, 'assembleHap', '--no-daemon'], cwd=ROOT, env=env)
        else:
            print('SDK linked. Run hvigorw assembleHap --no-daemon to package the HAP.')
    print('Done.')


if __name__ == '__main__':
    main()
