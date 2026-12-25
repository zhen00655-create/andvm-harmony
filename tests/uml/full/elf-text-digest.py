"""Compare the actual executable LOAD segments, excluding debug and file paths."""
from hashlib import sha256
from pathlib import Path
import struct
import sys


def digest(path):
    h = sha256()
    with Path(path).open("rb") as source:
        header = source.read(64)
        if header[:6] != b"\x7fELF\x02\x01":
            raise ValueError("Expected little-endian ELF64")
        start = struct.unpack_from("<Q", header, 32)[0]
        size, count = struct.unpack_from("<HH", header, 54)
        lengths = []
        for index in range(count):
            source.seek(start + size * index)
            kind, flags, offset, address, _, length, _, _ = struct.unpack("<II6Q", source.read(56))
            if kind != 1 or not flags & 1:
                continue
            lengths.append(length)
            h.update(struct.pack("<QQ", address, length))
            source.seek(offset)
            left = length
            while left:
                data = source.read(min(1024 * 1024, left))
                if not data:
                    raise ValueError("Truncated executable segment")
                h.update(data)
                left -= len(data)
    if not lengths:
        raise ValueError("Missing executable segment")
    return h.hexdigest()


reference, candidate = map(digest, sys.argv[1:3])
print(f"Executable segment digests reference={reference} candidate={candidate} equal={reference == candidate}")
