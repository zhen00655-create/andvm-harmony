#!/usr/bin/env python3
"""Build the pinned Virgl renderer and Epoxy dispatcher for Linux or Harmony."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess

SOURCES = {
    'vulkan-headers': ('https://github.com/KhronosGroup/Vulkan-Headers.git', '6802bb4733b63ed5efd3adb308a6c885ef180ea1'),
    'venus-protocol': ('https://gitlab.freedesktop.org/virgl/venus-protocol.git', 'ca19b6358d7cc491bc3e4de76f04c6700876a8fa'),
    'epoxy': ('https://github.com/anholt/libepoxy.git', 'c84bc9459357a40e46e2fec0408d04fbdde2c973'),
    'virglrenderer': ('https://gitlab.freedesktop.org/virgl/virglrenderer.git', 'e0a1caf3b147bb26dfe524dbb85ded1177e7e49e'),
}


def source(work, name):
    url, revision = SOURCES[name]
    checkout = work / name
    if not (checkout/'.git').exists():
        subprocess.run(['git', 'init', '-q', checkout], check=True)
    if subprocess.run(['git', '-C', checkout, 'cat-file', '-e', revision+'^{commit}'],
                      stderr=subprocess.DEVNULL).returncode:
        subprocess.run(['git', '-C', checkout, 'fetch', '--depth=1', url, revision], check=True)
    if subprocess.run(['git', '-C', checkout, 'rev-parse', '-q', '--verify', 'HEAD'],
                      stdout=subprocess.DEVNULL).returncode:
        subprocess.run(['git', '-C', checkout, 'checkout', '-q', '--detach', revision], check=True)
    if subprocess.check_output(['git', '-C', checkout, 'rev-parse', 'HEAD'], text=True).strip() != revision:
        raise ValueError(f'Unexpected {name} source revision')
    return checkout


def prepare_series(src, upstream, directory, expected, local_patches=()):
    git = ['git', '-C', src]
    base = subprocess.check_output([*git, 'rev-parse', 'HEAD^{tree}'], text=True).strip()
    current = subprocess.check_output([*git, 'write-tree'], text=True).strip()
    subprocess.run([*git, 'diff', '--quiet'], check=True)
    final = local_patches[-1][1] if local_patches else expected
    if current == final:
        return
    if current == base:
        entries = [line.split('\t') for line in (upstream/directory/'series.tsv').read_text().splitlines()
                   if line and not line.startswith('#')]
        if ['tree', expected] not in entries:
            raise ValueError(f'Unexpected upstream series for {src.name}')
        for kind, value in entries:
            if kind == 'patch':
                subprocess.run([*git, 'apply', '--index', '--whitespace=nowarn', upstream/directory/value], check=True)
        current = subprocess.check_output([*git, 'write-tree'], text=True).strip()
        if current != expected:
            raise ValueError(f'Unexpected upstream tree for {src.name}')
    for patch, after in local_patches:
        if current == expected:
            subprocess.run([*git, 'apply', '--index', patch], check=True)
            current = subprocess.check_output([*git, 'write-tree'], text=True).strip()
            if current != after:
                raise ValueError(f'Unexpected tree after {patch.name}')
        expected = after
    if current != final:
        raise ValueError(f'Unexpected staged files in {src}')


def venus_options(work, upstream, env):
    revision = subprocess.check_output(['git', '-C', upstream, 'rev-parse', 'HEAD'], text=True).strip()
    if revision != '9bda5e83127a1d56970eabe15f68be02083cfc22':
        raise ValueError('Expected the pinned Kernarium checkout')
    headers = source(work, 'vulkan-headers')
    protocol = source(work, 'venus-protocol')
    prepare_series(protocol, upstream, 'tools/rootfs/vulkan/patches/venus-protocol',
                   'ebd380d887b9e14120316d9499728a01bcb5f49a')
    graphics = Path(__file__).resolve().parents[1]/'native/graphics'
    prepare_series(source(work, 'virglrenderer'), upstream, 'dependencies/patches/virglrenderer',
                   '17c6760a89ddff42e04fc16132595220c751a792', [
                       (graphics/'venus-native-vulkan.patch', 'db4a75865d0710d740e94ce953f4752601a67d88'),
                       (graphics/'venus-ohos-shm.patch', '192e1a6dc0bb930de75d523fd9db60883b242e01'),
                       (graphics/'venus-aperture-alignment.patch', '94303c9757b3aba482c971058fc21ef76e42ee31'),
                       (graphics/'venus-ohos-buffer.patch', '627d778651249dcd852704818383e17013ae0c8f'),
                       (graphics/'venus-memory-observer.patch', '025430d5e990c10a73aaf342596854f4adcae011'),
                   ])
    build = work/'protocol-build'
    subprocess.run(['meson', 'setup', *(['--reconfigure'] if (build/'build.ninja').exists() else []),
                    build, protocol, '-Dvulkan-headers-dir='+str(headers)], check=True, env=env)
    subprocess.run(['meson', 'compile', '-C', build], check=True, env=env)
    subprocess.run(['meson', 'test', '-C', build, '--print-errorlogs'], check=True, env=env)
    return ['-Dvenus=true', '-Drender-server-mode=thread', '-Drender-server-worker=thread',
            '-Dvulkan-dload=true', '-Dvulkan-preload=false', '-Dvenus-protocol-dir='+str(build),
            '-Dvulkan-include-dir='+str(headers/'include')]


def exe(path):
    path = Path(path)
    if os.name == 'nt' and not path.exists() and Path(str(path) + '.exe').is_file():
        return Path(str(path) + '.exe')
    return path


def cross_config(work, ndk, prefix):
    llvm = ndk/'llvm/bin'
    flags = ['--target=aarch64-linux-ohos', '--sysroot='+str(ndk/'sysroot'), '-ffixed-x18']
    cross = work/'ohos.ini'
    cross.write_text(
        "[host_machine]\nsystem='linux'\ncpu_family='aarch64'\ncpu='armv8-a'\nendian='little'\n"
        f"[binaries]\nc={[str(exe(llvm/'clang')), *flags]!r}\ncpp={[str(exe(llvm/'clang++')), *flags]!r}\n"
        f"ar={str(exe(llvm/'llvm-ar'))!r}\nstrip={str(exe(llvm/'llvm-strip'))!r}\n"
        f"pkg-config={shutil.which('pkg-config')!r}\n[properties]\nneeds_exe_wrapper=true\n"
        f"pkg_config_libdir={str(prefix/'lib/pkgconfig')!r}\n")
    return cross


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('work', type=Path, help='a dedicated build directory')
    p.add_argument('--ndk', type=Path, help='Harmony native SDK; omit for native Linux')
    p.add_argument('--venus-kernarium', type=Path, metavar='UPSTREAM',
                   help='build the stock Venus protocol backend from the pinned Kernarium patch series')
    args = p.parse_args()
    work = args.work.resolve()
    if args.venus_kernarium:
        work = work/'venus'
    work.mkdir(parents=True, exist_ok=True)
    prefix = work / ('ohos' if args.ndk else 'linux')
    prefix.mkdir(exist_ok=True)
    env = dict(os.environ)
    pc = str(prefix/'lib/pkgconfig')
    cross_args = []
    if args.ndk:
        ndk = args.ndk.resolve()
        cross_args = ['--cross-file', cross_config(work, ndk, prefix)]
        env['PKG_CONFIG_LIBDIR'] = pc
        env['PATH'] = str(ndk/'build-tools/cmake/bin')+os.pathsep+env['PATH']
    env['PKG_CONFIG_PATH'] = pc
    venus = venus_options(work, args.venus_kernarium.resolve(), env) if args.venus_kernarium else ['-Dvenus=false']
    if args.ndk and args.venus_kernarium:
        venus.append('-Dc_args=-I'+str(Path(__file__).resolve().parents[1]/'kernel/uml/full/port'))
    for name, options in (
        ('epoxy', ['-Dx11=false', '-Dglx=no', '-Degl=yes', '-Dtests=false']),
        ('virglrenderer', ['-Dplatforms=[]', '-Dvideo=false', '-Dtests=false', *venus]),
    ):
        src = source(work, name)
        if name == 'epoxy':
            patch = Path(__file__).resolve().parents[1]/'native/graphics/epoxy-ohos.patch'
            git_apply = ['git', '-C', src, 'apply']
            if subprocess.run([*git_apply, '--reverse', '--check', patch],
                              stderr=subprocess.DEVNULL).returncode:
                subprocess.run([*git_apply, '--check', patch], check=True)
                subprocess.run([*git_apply, patch], check=True)
        build = work / (name+'-'+prefix.name+'-build')
        subprocess.run(['meson', 'setup', *(['--reconfigure'] if (build/'build.ninja').exists() else []),
                        build, src, *cross_args, '--prefix', prefix, '--libdir=lib', '--default-library=static',
                        '--buildtype=release', '--wrap-mode=nofallback', *options], env=env, check=True)
        subprocess.run(['meson', 'compile', '-C', build, '-j', '6'], env=env, check=True)
        subprocess.run(['meson', 'install', '-C', build], env=env, check=True)
        if name == 'virglrenderer':
            shutil.copyfile(src/'src/drm/drm-uapi/virtgpu_drm.h', prefix/'include/virgl/virtgpu_drm.h')
            for header in ('virgl_hw.h', 'virgl_protocol.h'):
                shutil.copyfile(src/'src'/header, prefix/'include/virgl'/header)
        destination = prefix/'share/licenses'/name
        destination.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(src/'COPYING', destination/'COPYING')
    if args.venus_kernarium:
        notices = prefix/'share/licenses'
        headers = work/'vulkan-headers'
        (notices/'vulkan-headers').mkdir(exist_ok=True)
        files = [headers/'LICENSE.md', *sorted((headers/'LICENSES').glob('*.txt'))]
        (notices/'vulkan-headers/COPYING').write_text('\n'.join(path.read_text() for path in files))
        (notices/'venus-protocol').mkdir(exist_ok=True)
        (notices/'venus-protocol/COPYING').write_text(
            'Copyright 2020 Google LLC\n' + (headers/'LICENSES/MIT.txt').read_text())
    print(prefix)


if __name__ == '__main__':
    main()
