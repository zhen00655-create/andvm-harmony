#!/usr/bin/env python3
"""Collect Kernarium's portable A32/Thumb semantics and their project headers."""
from pathlib import Path
import re
import shutil
import sys

upstream, sdk = map(Path, sys.argv[1:])
source = upstream / 'darwin'
out = sdk / 'aarch32'
adapter = Path(__file__).resolve().parents[1] / 'kernel/uml/full/el0/aarch32.cpp'
out.mkdir(parents=True, exist_ok=True)
shutil.copyfile(adapter, out/'execute.cpp')
units = [p for p in (source/'cpu/arm64/aarch32').glob('*.cpp') if p.name != 'semantics_exit_counters.cpp']
pending = [*units, adapter]
seen = set()
while pending:
    path = pending.pop()
    if path in seen:
        continue
    seen.add(path)
    if path != adapter:
        dest = out/path.relative_to(source)
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(path, dest)
    for name in re.findall(r'^\s*#\s*include\s+"([^"]+)"', path.read_text(), re.M):
        for header in (path.parent/name, source/name):
            if header.is_file() and header.is_relative_to(source):
                pending.append(header)
                break
