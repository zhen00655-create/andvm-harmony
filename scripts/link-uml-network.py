#!/usr/bin/env python3
"""Build the isolated SLiRP DSO against the target GLib and socket ABI."""
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sdk, output = map(Path, sys.argv[1:3])
src = sdk/'net/src'
env = os.environ.copy()
cc = [env.get('CC', 'clang')]
sources = sorted(src.glob('*.c')) + [sdk/'net/provider.c']
libs = []
if len(sys.argv) > 3:
    ndk = Path(sys.argv[3])
    prefix = Path(subprocess.check_output([Path(__file__).with_name('build-ohos-glib.sh'), ndk], text=True).strip())
    env['PKG_CONFIG_LIBDIR'] = str(prefix/'lib/pkgconfig')
    env.pop('PKG_CONFIG_PATH', None)
    cc = [str(ndk/'llvm/bin/clang'), '--target=aarch64-linux-ohos', '--sysroot='+str(ndk/'sysroot'), '-DHARMOSAIL_OHOS']
    sources.append(sdk/'net/dns.c')
    libs = ['-lnet_connection']
def pkg(flag):
    import shlex
    return shlex.split(subprocess.check_output(['pkg-config', flag, 'glib-2.0'], env=env, text=True))
with tempfile.TemporaryDirectory() as tmp:
    def compile(p):
        obj = Path(tmp)/(p.stem+'.o')
        subprocess.run([*cc, '-D_GNU_SOURCE', '-O2', '-fPIC', '-fvisibility=hidden', '-ffunction-sections',
                        '-fdata-sections', '-I'+str(src), *includes, '-c', p, '-o', obj], check=True)
        return obj
    includes = pkg('--cflags')
    with ThreadPoolExecutor(max_workers=6) as pool:
        objs = list(pool.map(compile, sources))
    output.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run([*cc, '-shared', '-Wl,-soname,libharmosail_net.so,-z,defs,-z,relro,-z,now,--gc-sections,--exclude-libs,ALL',
                    *objs, *pkg('--libs'), *libs, '-lm', '-o', output], check=True)
