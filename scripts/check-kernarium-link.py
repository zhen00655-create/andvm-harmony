#!/usr/bin/env python3
"""Reject mixed-engine dependencies or fallback entry points in a complete backend."""
import argparse
from pathlib import Path
import re
import subprocess

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('kernel', type=Path)
p.add_argument('--tools', type=Path)
a = p.parse_args()
def tool(name, *args):
    program = str(a.tools / ('llvm-' + name)) if a.tools else 'llvm-' + name
    return subprocess.check_output([program, *map(str, args)], text=True)
full = a.kernel.with_name('libharmosail_kernarium_full.so')
dynamic = tool('readelf', '-d', a.kernel)
assert 'libharmosail_kernarium_full.so' in dynamic
for library in (a.kernel, full):
    deps = tool('readelf', '-d', library)
    assert not re.search(r'libharmosail_blocks|arm64emu', deps), library
    symbols = tool('nm', library)
    assert not re.search(r'\b(pd_run|cpu_exec|a64_step|harmosail_blocks_run)$', symbols, re.M), library
assert re.search(r'\bT harmosail_full_enter$', tool('nm', '-D', full), re.M)
print('Complete Kernarium dependency and no-fallback link checks passed.')
