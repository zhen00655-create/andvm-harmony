#!/usr/bin/env python3
"""Extract the verified Kernarium Android 17 init_boot ramdisk as raw cpio."""
import gzip
import hashlib
import struct
import sys
from pathlib import Path

EXPECTED_RAMDISK_SHA256 = '9951e0ffa029785bbc596536a37d37e919d19e87b46ad43441641645370306d0'

BOOT_MAGIC = b'ANDROID!'
VENDOR_MAGIC = b'VNDRBOOT'


def parse_boot_image(data: bytes) -> bytes:
    if data[:8] == BOOT_MAGIC:
        version = struct.unpack_from('<I', data, 10)[0]
        page_size = struct.unpack_from('<I', data, 36)[0]
        if version >= 4:
            ramdisk_size = struct.unpack_from('<I', data, 40)[0]
            ramdisk_offset = struct.unpack_from('<Q', data, 44)[0]
        else:
            ramdisk_size = struct.unpack_from('<I', data, 40)[0]
            ramdisk_offset = struct.unpack_from('<I', data, 44)[0] + page_size
        return data[ramdisk_offset:ramdisk_offset + ramdisk_size]
    if data[:8] == VENDOR_MAGIC:
        page_size = struct.unpack_from('<I', data, 16)[0]
        ramdisk_size = struct.unpack_from('<I', data, 20)[0]
        ramdisk_offset = struct.unpack_from('<I', data, 24)[0] + page_size
        return data[ramdisk_offset:ramdisk_offset + ramdisk_size]
    if data[:2] == b'\x1f\x8b':
        return data
    if data[:6] in (b'070701', b'070702'):
        return data
    raise ValueError('unrecognized Android init_boot image format')


def main() -> int:
    if len(sys.argv) != 3:
        print('usage: extract-android-initramfs.py <init_boot.img> <initramfs.cpio>', file=sys.stderr)
        return 2
    source = Path(sys.argv[1])
    output = Path(sys.argv[2])
    payload = parse_boot_image(source.read_bytes())
    if payload[:2] == b'\x1f\x8b':
        payload = gzip.decompress(payload)
    digest = hashlib.sha256(payload).hexdigest()
    if digest != EXPECTED_RAMDISK_SHA256:
        print(f'ramdisk sha256 mismatch: {digest}', file=sys.stderr)
        return 1
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(payload)
    print(f'verified initramfs.cpio ({len(payload)} bytes)')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
