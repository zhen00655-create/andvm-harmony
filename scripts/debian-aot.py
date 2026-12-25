#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Inventory an immutable Debian root and qualify the pinned Kernarium compiler."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import stat
import sys


def sha256(path):
    with path.open("rb") as data:
        return hashlib.file_digest(data, "sha256").hexdigest()


def save(path, value):
    path.write_text(json.dumps(value, indent=2, sort_keys=True) + "\n")


def inventory(root):
    files = {}
    def fail(error):
        raise error
    for directory, _, names in os.walk(root / "usr", onerror=fail):
        for name in sorted(names):
            path = Path(directory, name)
            if not stat.S_ISREG(path.lstat().st_mode):
                continue
            with path.open("rb") as data:
                header = data.read(20)
            if (header[:6] != b"\x7fELF\x02\x01" or header[18:20] != b"\xb7\x00"
                    or int.from_bytes(header[16:18], "little") not in (2, 3)):
                continue
            guest_path = "/" + str(path.relative_to(root))
            files[guest_path] = sha256(path)
    return dict(sorted(files.items()))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("root", "image", "upstream", "out"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    sys.path.insert(0, str(args.upstream.resolve() / "tools/aot"))
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tests/uml/full"))
    from debian_aot_entry import exercise
    import rewrite
    import elf64
    args.out.mkdir(parents=True, exist_ok=True)
    files = inventory(args.root)
    image_hash = sha256(args.image)
    release = {"system_sha256": image_hash, "debian": (args.root / "etc/debian_version").read_text().strip(),
               "elf_sha256": files}
    release_path = args.out / "release.json"
    save(release_path, release)
    print(f"Inventoried {len(files)} ARM64 executables and shared objects", flush=True)

    # Exercise different ELF producers and package roles before admitting any
    # entry to a phone build. Retain every refusal in the coverage report.
    names = ("dash", "bash", "true", "ls", "apt", "dpkg", "plasmashell",
             "kwin_wayland", "node", "ld-linux-aarch64.so.1", "libc.so.6")
    layout = rewrite.read_layout(rewrite.LAYOUT_HEADER)
    records = []
    for guest, digest in files.items():
        if Path(guest).name not in names:
            continue
        path = args.root / guest[1:]
        row = {"path": guest, "sha256": digest}
        records.append(row)
        try:
            segment = elf64.Elf(path.read_bytes()).executable_segment()
            if segment.filesz > 32 * 1024 * 1024:
                row["refused"] = "executable segment exceeds upstream 32 MiB entry-table ceiling"
            else:
                unit = rewrite.build_unit((0, guest, path, False))
                if "refused" in unit:
                    row["refused"] = unit["refused"]
                else:
                    blob, manifest = rewrite.build_blob([unit], layout, "harmosail-debian-" + image_hash[:32], False,
                        manifest_sha256=sha256(release_path), system_sha256=image_hash)
                    entry = manifest["libraries"][0]
                    if entry["elf_sha256"] != digest:
                        raise RuntimeError("compiler input disagrees with inventory")
                    row["native_reference_sequences"] = exercise(elf64.Elf(path.read_bytes()), blob, args.upstream)
                    row.update(blob_bytes=len(blob), instructions=entry["instructions"],
                               inlined=entry["inlined"], functions=entry["functions"],
                               bindable_pages=entry["bindable_pages"])
        except (elf64.ElfError, rewrite.A.AsmError) as error:
            row["refused"] = str(error)
        print(json.dumps(row), flush=True)
        save(args.out / "qualification.json", records)
    if not any(r.get("native_reference_sequences") for r in records):
        raise SystemExit("No AOT result was compared to physical ARM64 execution")
    if not any(r.get("inlined") for r in records):
        raise SystemExit("No executable produced inlined instructions")


if __name__ == "__main__":
    main()
