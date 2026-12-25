#!/usr/bin/env python3
"""Count only the known public ELF range in perf's recorded frame-pointer chains."""
import mmap
from pathlib import Path
import struct
import subprocess
import sys

path, node, phase = sys.argv[1:]
lines = subprocess.check_output(["nm", "-S", node], text=True).splitlines()
[(addr, size, _, _)] = [line.split() for line in lines if line.endswith(" _ZN2v88internal7Scanner4NextEv")]
first, length = int(addr, 16), int(size, 16)
image = bytes(Path(node).resolve())
main = set()
total = own = inclusive = all_ticks = 0
with open(path, "rb") as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as data:
    if data[:8] != b"PERFILE2":
        raise ValueError("expected a little-endian perf data file")
    stride, attrs, attr_bytes, pos, nbytes = struct.unpack_from("<5Q", data, 16)
    masks = {struct.unpack_from("<Q", data, off + 24)[0] for off in range(attrs, attrs + attr_bytes, stride)
             if struct.unpack_from("<I", data, off)[0] == 1 and struct.unpack_from("<Q", data, off + 8)[0] == 0}
    if len(masks) != 1:
        raise ValueError("expected a single cpu-clock sample layout")
    mask, = masks
    # perf_event_open(2) orders these fixed-width members before callchain.
    if mask & 35 != 35 or mask & (1 << 4):
        raise ValueError("need IP, TID and CALLCHAIN without a READ group")
    end = pos + nbytes
    while pos < end:
        kind, misc, size = struct.unpack_from("<IHH", data, pos)
        if size < 8 or pos + size > end:
            raise ValueError("invalid perf record size")
        body = pos + 8
        if kind == 3 and misc & (1 << 13):  # COMM_EXEC
            main.discard(struct.unpack_from("<I", data, body)[0])
        if kind in (1, 10):  # MMAP, MMAP2
            pid, _, base, mapped = struct.unpack_from("<IIQQ", data, body)
            name = data[body + (32 if kind == 1 else 64):pos+size].split(b"\0", 1)[0]
            if name == image and base <= first < base + mapped:
                main.add(pid)
        if kind == 9:  # SAMPLE
            all_ticks += 1
            if mask & (1 << 16): body += 8  # IDENTIFIER
            ip, pid, tid = struct.unpack_from("<QII", data, body)
            if pid == tid and pid in main:
                total += 1
                body += 16 + sum(8 for bit in (2, 3, 6, 9, 7, 8) if mask & (1 << bit))
                depth = struct.unpack_from("<Q", data, body)[0]
                if body + 8 * (depth + 1) > pos + size:
                    raise ValueError("invalid call chain")
                chain = struct.unpack_from(f"<{depth}Q", data, body + 8)
                hit = first <= ip < first + length
                own += hit
                inclusive += hit or any(first <= ret - 4 < first + length for ret in chain if ret != ip)
        pos += size
if not total or not inclusive:
    raise ValueError(f"missing Node/scanner samples: all={all_ticks} main={total} inclusive={inclusive}")
print(f"NATIVE_SCANNER {phase} main={total} self={own} inclusive={inclusive} all={all_ticks}")
