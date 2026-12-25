#!/usr/bin/env python3
"""Store only the nonzero 4 KiB blocks of a sector image."""
import struct
import sys
from pathlib import Path

zero_page = bytes(4096)
source, output = map(Path, sys.argv[1:])
with source.open('rb') as src, output.open('wb') as dst:
    page = 0
    while chunk := src.read(4096):
        if len(chunk) != 4096:
            raise ValueError('Unaligned volume')
        if chunk != zero_page:
            dst.write(struct.pack('<I', page))
            dst.write(chunk)
        page += 1
