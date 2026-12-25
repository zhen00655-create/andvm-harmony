#!/usr/bin/env python3
"""Place Linux's Kbuild section tables in a conventionally loaded AArch64 DSO."""
import re
import sys
from pathlib import Path


def layout(script):
    # The upstream script describes a standalone ELF. Keep its Linux tables,
    # and collect the dynamic loader's read-only-after-relocation sections.
    names = ('preinit_array', 'init_array', 'fini_array', 'ctors', 'dtors',
             'tdata', 'tbss', 'dynamic', 'got')
    groups = []
    for name in names:
        pat = re.compile(r'(?<![.\w])\.' + name + r'\s*:\s*\{[^{}]*\}')
        matches = pat.findall(script)
        if not matches:
            raise ValueError(f'missing Kbuild section {name}')
        groups.append(matches[0])
        script = pat.sub('', script)
    groups.insert(0, '.data.rel.ro : { *(.data.rel.ro .data.rel.ro.*) }')
    group = '\n'.join(groups)
    before = '. = DATA_SEGMENT_ALIGN(0x4000, 0x4000);\n'
    after = '\n. = DATA_SEGMENT_RELRO_END(0, .);\n'
    script, count = re.subn(r'(?m)^\s*\.data\s+:', lambda _: before + group + after + '.data :', script)
    if count != 1:
        raise ValueError('expected a single kernel data section')
    # Kbuild emits adjacent R, RX and RW tables, sometimes within one host
    # page. Align the starts so a loader can apply each segment's protection.
    return re.sub(r'(?<![.\w])([.]?[a-zA-Z_][.\w]*)\s+:\s*(?=AT\(|\{)',
                  r'\1 ALIGN(0x4000) : ', script)


if __name__ == '__main__':
    Path(sys.argv[2]).write_text(layout(Path(sys.argv[1]).read_text()))
