#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Qualify bounded AOT units of a large original ELF without changing guest PCs."""
import argparse
from dataclasses import replace
import hashlib
import json
from pathlib import Path
import sys


class Window:
    """Keep original file offsets, VA, build ID and hash for each part of an ELF."""
    def __init__(self, elf, segment, functions, digest, start, end):
        self.data = elf.data
        self.read_vaddr = elf.read_vaddr
        self.build_id = elf.build_id
        self.sha256 = digest
        self.segment = replace(segment, vaddr=start, offset=segment.offset + start - segment.vaddr,
                               memsz=end-start, filesz=end-start)
        self.ranges = [replace(f, start=max(f.start, start), end=min(f.end, end))
                       for f in functions if f.start < end and f.end > start]

    def executable_segment(self):
        return self.segment

    def functions(self):
        return self.ranges


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--upstream", type=Path, required=True)
    ap.add_argument("--root", type=Path, required=True)
    ap.add_argument("--image", type=Path, required=True)
    ap.add_argument("--guest", required=True)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--partition", type=int, default=0)
    ap.add_argument("--partitions", type=int, default=1)
    ap.add_argument("--sample", action="store_true", help="qualify first, middle and last windows only")
    args = ap.parse_args()
    if not 0 <= args.partition < args.partitions:
        ap.error("invalid partition")
    sys.path.insert(0, str(args.upstream.resolve() / "tools/aot"))
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tests/uml/full"))
    from debian_aot_entry import exercise
    import elf64
    import rewrite
    path = (args.root / args.guest.lstrip("/")).resolve()
    path.relative_to(args.root.resolve())
    elf = elf64.Elf(path.read_bytes())
    segment = elf.executable_segment()
    functions = elf.functions()
    digest = elf.sha256
    with args.image.open("rb") as image:
        system = hashlib.file_digest(image, "sha256").hexdigest()
    identity = {"guest": args.guest, "elf_sha256": digest, "system_sha256": system}
    manifest = json.dumps(identity, sort_keys=True).encode()
    args.out.mkdir(parents=True, exist_ok=True)
    (args.out / "identity.json").write_bytes(manifest)
    layout = rewrite.read_layout(rewrite.LAYOUT_HEADER)
    window_bytes = 256 * 1024
    end = segment.vaddr + segment.filesz
    bounds = list(range(segment.vaddr // window_bytes * window_bytes, end, window_bytes))
    rows = []
    for i, low in enumerate(bounds):
        if i % args.partitions != args.partition:
            continue
        if args.sample and i not in (0, len(bounds)//2, len(bounds)-1):
            continue
        start, stop = max(low, segment.vaddr), min(low+window_bytes, end)
        view = Window(elf, segment, functions, digest, start, stop)
        unit = rewrite.build_elf_unit(0, args.guest, view, False, str(path))
        if "refused" in unit:
            raise RuntimeError(unit["refused"])
        # A separate directory per window keeps all offsets within upstream's
        # original format and the full original ELF digest in each directory.
        blob, metadata = rewrite.build_blob([unit], layout, "harmosail-debian-" + system[:32], False,
                          manifest_sha256=hashlib.sha256(manifest).hexdigest(), system_sha256=system)
        smoke = exercise(view, blob, args.upstream)
        row = {"window": i, "start": start, "end": stop, "blob_bytes": len(blob),
               "instructions": metadata["libraries"][0]["instructions"], "native_reference_sequences": smoke}
        rows.append(row)
        print(json.dumps(row), flush=True)
        (args.out / "windows.json").write_text(json.dumps(rows, indent=2) + "\n")
    if not rows or not any(r["instructions"] for r in rows):
        raise RuntimeError("no guest instructions tested")


if __name__ == "__main__":
    main()
