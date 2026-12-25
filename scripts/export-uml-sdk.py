#!/usr/bin/env python3
"""Split native kernel code from the objects that must use the target libc ABI."""
import argparse
import json
import re
import shlex
import shutil
import subprocess
from pathlib import Path


def export(src, build, dest):
    dest.mkdir(parents=True, exist_ok=True)
    def resource(path):
        path = (build / path).resolve()
        for base, prefix in ((build, 'obj'), (src, 'src')):
            if path.is_relative_to(base):
                rel = Path(prefix) / path.relative_to(base)
                if path.is_file():
                    copy = dest / rel
                    copy.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(path, copy)
                return str(rel)
        return None

    members = subprocess.check_output(['llvm-ar', 't', 'vmlinux.a'], cwd=build, text=True).splitlines()
    kernel = []
    units = []
    for item in members:
        obj = build / item
        meta = (obj.parent / ('.' + obj.name + '.cmd')).read_text()
        args = shlex.split(meta.splitlines()[0].split(' := ', 1)[1])
        if '-D__UM_HOST__' not in args:
            kernel.append(str(obj))
            continue
        flags = []
        it = iter(args)
        for arg in it:
            if arg in ('-idirafter', '-include', '-I'):
                target = next(it)
                path = target if arg == '-include' and '/' not in target else resource(target)
                if path is None:
                    raise ValueError(f'unexpected host include in {item}')
                flags.extend([arg, path])
            elif arg.startswith('-I'):
                flags.append('-I' + resource(arg[2:]))
            elif arg.startswith(('-D', '-U')):
                flags.append(arg)
        source = resource(next(a for a in reversed(args) if a.endswith('.c')))
        units.append({'output': item, 'source': source, 'flags': flags})
        for line in meta.splitlines():
            dep = line.strip().removesuffix('\\').strip()
            if dep.endswith(('.h', '.inc', '.ipp')):
                resource(dep)
    # OHOS headers can select a different branch of the shared UML headers.
    for sub in ('arch/um/include/shared', 'arch/arm64/um/shared', 'arch/um/os-Harmony'):
        for header in (src / sub).rglob('*.h'):
            resource(header)
    # kconfig.h includes autoconf.h through a generated relative path.
    resource(build / 'include/generated/autoconf.h')
    kernel.append(str(build / 'init/version-timestamp.o'))
    subprocess.run(['ld.lld', '-r', '-z', 'noexecstack', '-o', dest/'kernel.o', *kernel], check=True)
    subprocess.run(['llvm-objcopy', '--strip-debug', dest/'kernel.o'], check=True)
    (dest/'host.json').write_text(json.dumps(units, indent=2) + '\n')


if __name__ == '__main__':
    p = argparse.ArgumentParser()
    for key in ('linux', 'build', 'dest'):
        p.add_argument(key, type=Path)
    a = p.parse_args()
    export(a.linux.resolve(), a.build.resolve(), a.dest.resolve())
