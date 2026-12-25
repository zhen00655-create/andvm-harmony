#!/usr/bin/env python3
"""Extract one GPT partition by name from a raw disk image."""
import argparse
from pathlib import Path
import struct

SECTOR = 512


def gpt_layout(fd):
    fd.seek(SECTOR)
    header = fd.read(92)
    if len(header) < 92 or header[:8] != b'EFI PART':
        raise ValueError('missing primary GPT header at LBA 1')
    entry_lba, entry_count, entry_size = struct.unpack_from('<QII', header, 72)
    if entry_size < 128 or entry_count == 0:
        raise ValueError('invalid GPT entry geometry')
    fd.seek(entry_lba * SECTOR)
    table = fd.read(entry_count * entry_size)
    if len(table) != entry_count * entry_size:
        raise ValueError('truncated GPT partition table')
    for i in range(entry_count):
        raw = table[i * entry_size:(i + 1) * entry_size]
        if raw[:16] == bytes(16):
            continue
        first, last = struct.unpack_from('<QQ', raw, 32)
        name = raw[56:128].decode('utf-16le').split('\x00', 1)[0]
        yield name, first, last


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('image', type=Path)
    p.add_argument('partition', help='GPT partition name, e.g. init_boot')
    p.add_argument('output', type=Path)
    a = p.parse_args()
    with a.image.open('rb') as fd:
        layout = list(gpt_layout(fd))
        if not layout:
            raise SystemExit('empty GPT partition table')
        match = [(n, f, l) for n, f, l in layout if n == a.partition]
        if len(match) != 1:
            raise SystemExit(f'partition {a.partition!r} not unique: ' +
                             ', '.join(n for n, _, _ in layout))
        name, first, last = match[0]
        size = (last - first + 1) * SECTOR
        fd.seek(first * SECTOR)
        data = fd.read(size)
        if len(data) != size:
            raise SystemExit(f'truncated partition {name}')
    a.output.parent.mkdir(parents=True, exist_ok=True)
    a.output.write_bytes(data)
    print(f'{a.partition}: {size} bytes -> {a.output}')


if __name__ == '__main__':
    main()
