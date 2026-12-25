#!/usr/bin/env python3
"""Stage the pinned Kernarium A64 threaded interpreter for a Linux/ELF toolchain."""
from pathlib import Path
import shutil
import subprocess
import argparse
import re
import sys

REVISION = '9bda5e83127a1d56970eabe15f68be02083cfc22'


def stage(upstream, output):
    revision = subprocess.check_output(['git', '-C', upstream, 'rev-parse', 'HEAD'], text=True).strip()
    if revision != REVISION:
        raise ValueError('Unexpected Kernarium revision')
    darwin = upstream / 'darwin'
    for name in ('cpu', 'memory', 'platform', 'include'):
        shutil.copytree(darwin / name, output / name, dirs_exist_ok=True)
    gadgets = output / 'cpu/arm64/gadgets'
    engine = gadgets / 'engine'
    generated = output / 'generated'
    generated.mkdir(exist_ok=True)
    subprocess.run([sys.executable, '-B', engine/'generate_streaming.py', '--loader',
                    upstream/'tools/arm64-tests/sme_encoding_table.py', '--table',
                    output/'cpu/arm64/detail/sme_encodings.hpp', '--assembly', generated/'streaming_generated.inc',
                    '--memory-assembly', generated/'streaming_memory.inc', '--header', generated/'streaming_forms.hpp'],check=True)
    subprocess.run([sys.executable,'-B', engine/'generate_a32.py', '--table',
                    output/'cpu/arm64/aarch32/a32_encodings.hpp', '--assembly', generated/'a32_generated.inc',
                    '--header', generated/'a32_forms.hpp'],check=True)
    for path in [gadgets/'engine.S', *engine.glob('*.inc'), *generated.glob('*.inc'),
                 output/'cpu/arm64/native_environment.S']:
        data = path.read_text()
        data = re.sub(r'__TEXT,__(\w+),regular,pure_instructions', r'.text.kernarium.\1,"ax",%progbits', data)
        data = re.sub(r'__DATA_CONST,__(\w+)', r'.data.rel.ro.kernarium.\1,"aw",%progbits', data)
        data = data.replace('#define CSYM(symbol) _##symbol','#define CSYM(symbol) symbol')
        data = re.sub(r'(?<!\w)_uml_arm64_', 'uml_arm64_', data)
        if path == gadgets/'engine.S':
            # The A32 bank ordinarily restores the base entry naming after SME.
            # Keep that directive for the A64 same-base bank that follows.
            a32 = (engine/'a32.inc').read_text()
            reset = re.search(r'^\.purgem gadget\n\.macro gadget name\n.*?^\.endm$', a32, re.M | re.S)
            if reset is None:
                raise ValueError('upstream base gadget directive changed')
            data = data.replace('#include "engine/a32.inc"', reset[0])
            data = data.replace(r'.globl _\name', r'.globl \name')
            data = data.replace(r'_\name:', r'\name:')
            data = data.replace(r'b _\symbol', r'b \symbol')
        if path == engine / 'control.inc':
            port_dir = Path(__file__).resolve().parents[1] / 'kernel/uml/full/blocks'
            follow = port_dir / 'follow.inc'
            data, count = re.subn(r'^\.macro follow_block_link link$.*?^\.endm$',
                                  lambda _: follow.read_text(), data, flags=re.M | re.S)
            if count != 1:
                raise ValueError('upstream direct branch macro changed')
            indirect = port_dir / 'indirect.inc'
            data, count = re.subn(r'^\.macro follow_indirect_link ras=0$.*?^\.endm$',
                                  lambda _: indirect.read_text(), data, flags=re.M | re.S)
            if count != 1:
                raise ValueError('upstream indirect branch macro changed')
            # The source BlockLink can be recycled after a block is replaced.
            # Keep the stable publication slot in the upstream return ring.
            push = port_dir / 'return.inc'
            data, count = re.subn(r'^\.macro push_return_record pc, link$.*?^\.endm$',
                                  lambda _: push.read_text(), data, flags=re.M | re.S)
            if count != 1:
                raise ValueError('upstream return record macro changed')
        if path == engine / 'core_integer.inc':
            # Bound linked work between checks for Linux scheduling and SMP
            # invalidation. Both the entrance bias and exit count must match.
            for old, new in [('sub x29, x3, #1, lsl #12', 'sub x29, x3, #256'),
                             ('add x1, x29, #1, lsl #12', 'add x1, x29, #256')]:
                if data.count(old) != 1:
                    raise ValueError('upstream block retirement accounting changed')
                data = data.replace(old, new)
        data = data.replace('.private_extern ', '.hidden ')
        path.write_text(data)
    port = Path(__file__).resolve().parents[1] / 'kernel/uml/full/blocks'
    subprocess.run(['patch', '-s', '-p1', '-d', output, '-i', port / 'contracts.patch'], check=True)
    shutil.copyfile(port.parent / 'port/aot_metrics.h', output / 'aot_metrics.h')
    for name in ('bridge.cpp', 'exclusive_loop.hpp', 'word_storage.hpp', 'block_abi.h'):
        shutil.copyfile(port / name, output / name)
    for name in ('program.hpp', 'program_builder_decode.hpp', 'program_builder.cpp'):
        path = gadgets / name
        code = path.read_text().replace('<memory_resource>', '"word_storage.hpp"')
        code = code.replace('std::pmr::memory_resource', '::harmosail::WordStorage')
        code = code.replace('std::pmr::get_default_resource', '::harmosail::default_word_storage')
        path.write_text(code)
    shutil.copyfile(upstream/'LICENSE',output/'LICENSE')
    shutil.copyfile(gadgets/'NOTICE.md',output/'NOTICE.md')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('upstream',type=Path)
    p.add_argument('output',type=Path)
    a=p.parse_args()
    stage(a.upstream.resolve(),a.output.resolve())
