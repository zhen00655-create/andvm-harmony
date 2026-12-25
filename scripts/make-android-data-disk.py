#!/usr/bin/env python3
"""Build the 4 GiB GPT Android data disk (or its sparse seed) the Android
backend expects: misc (1 MiB), metadata (16 MiB, ext4) and userdata (ext4,
remainder).  Mirrors Kernarium's verified ``data_disk`` layout so the guest
kernel / ``check_gpt`` accept the writable disk created from the seed.

Usage:
  make-android-data-disk.py OUT.img [--capacity-gib 4]
  make-android-data-disk.py --seed OUT.seed [--capacity-gib 4]
"""
from __future__ import annotations

import argparse
import binascii
import struct
import sys
import uuid
from pathlib import Path

SECTOR = 512
GIB = 1 << 30
GPT_SIGNATURE = b"EFI PART"
GPT_REVISION = 0x00010000
GPT_HEADER_SIZE = 92
GPT_ENTRY_SIZE = 128
ENTRY_COUNT = 128
DISK_GUID = uuid.UUID("6917c8fc-d2af-5438-8fec-68f845a8d595")
TYPE_GUID = uuid.UUID("0fc63daf-8483-4772-8e79-3d69d8477de4")
TRAILING_FREE = 1 << 20
ALIGN = 1 << 20
# name, start_bytes, size_bytes, unique_guid
PARTITIONS = (
    ("misc", 1 << 20, 1 << 20, uuid.UUID("0c75e9c7-83e5-5561-b210-8392111fdb97")),
    ("metadata", 2 << 20, 16 << 20, uuid.UUID("936c6b70-34c2-5de7-94cf-ea7180856311")),
    ("userdata", 64 << 20, None, uuid.UUID("523abb36-1f98-5d08-92d0-31c3c8a47304")),
)


def table_sectors() -> int:
    return ENTRY_COUNT * GPT_ENTRY_SIZE // SECTOR


def entries(disk_size: int) -> bytes:
    table = bytearray(ENTRY_COUNT * GPT_ENTRY_SIZE)
    for i, (name, start, size, uniq) in enumerate(PARTITIONS):
        if size is None:
            size = disk_size - TRAILING_FREE - start
        if start % SECTOR or size % SECTOR or start % ALIGN:
            raise SystemExit("partition geometry is not aligned")
        first = start // SECTOR
        last = (start + size) // SECTOR - 1
        raw_name = name.encode("utf-16-le")
        entry = struct.pack(
            "<16s16sQQQ72s",
            TYPE_GUID.bytes_le,
            uniq.bytes_le,
            first,
            last,
            0,
            raw_name.ljust(72, b"\0"),
        )
        table[i * GPT_ENTRY_SIZE:(i + 1) * GPT_ENTRY_SIZE] = entry
    return bytes(table)


def gpt_header(disk_size: int, table_crc: int, current_lba: int, backup_lba: int,
               entries_lba: int) -> bytes:
    sector_count = disk_size // SECTOR
    ts = table_sectors()
    first_usable = 2 + ts
    last_usable = sector_count - ts - 2
    header = bytearray(SECTOR)
    struct.pack_into(
        "<8sIIIIQQQQ16sQIII",
        header, 0,
        GPT_SIGNATURE, GPT_REVISION, GPT_HEADER_SIZE, 0, 0,
        current_lba, backup_lba, first_usable, last_usable,
        DISK_GUID.bytes_le, entries_lba, ENTRY_COUNT, GPT_ENTRY_SIZE, table_crc,
    )
    crc = binascii.crc32(header[:GPT_HEADER_SIZE]) & 0xFFFFFFFF
    struct.pack_into("<I", header, 16, crc)
    return bytes(header)


def protective_mbr(disk_size: int) -> bytes:
    mbr = bytearray(SECTOR)
    sectors = min(disk_size // SECTOR - 1, 0xFFFFFFFF)
    struct.pack_into("<B3sB3sII", mbr, 446, 0, b"\0\x02\0", 0xEE,
                     b"\xff\xff\xff", 1, sectors)
    mbr[510:512] = b"\x55\xaa"
    return bytes(mbr)


def layout(disk_size: int) -> tuple[bytes, bytes, bytes]:
    """Return (head_bytes, tail_bytes, table) for the GPT metadata."""
    ts = table_sectors()
    table = entries(disk_size)
    table_crc = binascii.crc32(table) & 0xFFFFFFFF
    sector_count = disk_size // SECTOR
    backup_entries_lba = sector_count - ts - 1
    head = (protective_mbr(disk_size) +
            gpt_header(disk_size, table_crc, 1, sector_count - 1, 2) +
            table)
    tail = (table +
            gpt_header(disk_size, table_crc, sector_count - 1, 1, backup_entries_lba))
    return head, tail, table


def write_seed(disk_size: int, output: Path) -> None:
    """Write only the nonzero 4 KiB pages in uml-disk-seed.py format."""
    head, tail, _ = layout(disk_size)
    pages: dict[int, bytearray] = {}
    image = bytearray(disk_size and (64 * 1024))
    tiny = [0] * (2 * 1024 * 1024)
    # Head region and tail region as page-aligned slices.
    def put(offset: int, data: bytes) -> None:
        end = offset + len(data)
        first_page = offset // 4096
        last_page = (end - 1) // 4096
        for page in range(first_page, last_page + 1):
            buf = pages.setdefault(page, bytearray(4096))
            lo = max(offset, page * 4096)
            hi = min(end, page * 4096 + 4096)
            buf[lo - page * 4096:hi - page * 4096] = data[lo - offset:hi - offset]
    put(0, head)
    tail_offset = disk_size - len(tail)
    put(tail_offset, tail)
    with output.open("wb") as dst:
        for page in sorted(pages):
            buf = pages[page]
            if any(buf):
                dst.write(struct.pack("<I", page))
                dst.write(buf)
    used = sum(1 for p in pages if any(pages[p]))
    print(f"seed {output}: {used} nonzero pages, {output.stat().st_size} bytes", file=sys.stderr)


def write_image(disk_size: int, output: Path) -> None:
    head, tail, _ = layout(disk_size)
    with output.open("wb") as disk:
        disk.truncate(disk_size)
        disk.seek(0)
        disk.write(head)
        disk.seek(disk_size - len(tail))
        disk.write(tail)
    print(f"created data disk {output}: {disk_size} bytes", file=sys.stderr)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, nargs="?")
    parser.add_argument("--seed", type=Path)
    parser.add_argument("--capacity-gib", type=int, default=4)
    args = parser.parse_args()
    if args.capacity_gib < 1 or args.capacity_gib > 128:
        parser.error("capacity must be 1..128 GiB")
    size = args.capacity_gib * GIB
    if args.seed:
        write_seed(size, args.seed)
    elif args.output:
        write_image(size, args.output)
    else:
        parser.error("specify OUT.img or --seed OUT.seed")


if __name__ == "__main__":
    main()
