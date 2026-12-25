#!/usr/bin/env python3
"""Check the system digest and ELF input identities in a built Debian AOT HAP."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import tempfile
import zipfile


def audit(path):
    with zipfile.ZipFile(path) as hap:
        app = hap.read("libs/arm64-v8a/libharmosail_blocks.so")
        manifest = json.loads(hap.read("resources/rawfile/desktop/manifest.json"))
        raw = "resources/rawfile/desktop/debian-13-plasma-wayland.erofs.zst"
        if hap.getinfo(raw).file_size != manifest["compressed"]:
            raise ValueError("packaged resource length mismatch")
        # zstd verifies its stream. Piping from a temporary compressed input
        # avoids holding either the compressed or expanded rootfs in RAM.
        with tempfile.TemporaryFile() as compressed:
            with hap.open(raw) as source:
                while chunk := source.read(2**20):
                    compressed.write(chunk)
            compressed.seek(0)
            with subprocess.Popen(["zstd", "-d", "-c"], stdin=compressed, stdout=subprocess.PIPE) as decoder:
                digest = hashlib.sha256()
                expanded = 0
                for chunk in iter(lambda: decoder.stdout.read(2**20), b""):
                    if not expanded and chunk[1024:1028] != bytes.fromhex("e2e1f5e0"):
                        raise ValueError("packaged image is not EROFS")
                    digest.update(chunk)
                    expanded += len(chunk)
                if decoder.wait() or expanded != manifest["size"]:
                    raise ValueError("invalid system image length or zstd stream")
    if manifest.get("sha256") and manifest["sha256"] != digest.hexdigest():
        raise ValueError("system update digest does not match the packaged image")
    if app[:6] != b"\x7fELF\x02\x01" or struct.unpack_from("<H", app, 18)[0] != 183:
        raise ValueError("expected little-endian AArch64 block component")
    ph = struct.unpack_from("<Q", app, 32)[0]
    entry, count = struct.unpack_from("<HH", app, 54)
    units = Counter()
    inputs = {}
    system = digest.digest()
    for index in range(count):
        kind, flags, off, _, _, size = struct.unpack_from("<IIQQQQ", app, ph + index*entry)
        if kind != 1 or not flags & 1:
            continue
        if flags & 2:
            raise ValueError("unexpected writable executable PT_LOAD")
        start = off
        while (at := app.find(b"UMLAOT16", start, off+size)) >= 0:
            start = at + 8
            if at % 4096:
                continue
            version, header, libraries, record, enter = struct.unpack_from("<5I", app, at + 8)
            if version != 3 or libraries != 1 or record != header or record < 256 or enter >= off+size-at:
                raise ValueError("invalid AOT library header")
            if app[at+0xb0:at+0xd0] != system:
                raise ValueError("AOT component targets a different EROFS image")
            record += at
            name = app[record:record+96].split(b"\0",1)[0].decode()
            elf = app[record+96:record+128].hex()
            if name in inputs and inputs[name] != elf:
                raise ValueError("conflicting ELF identities")
            inputs[name] = elf
            units[name] += 1
    required = {"/usr/bin/python3.13", "/usr/bin/weston", "/usr/bin/foot",
                "/usr/local/lib/nodejs/bin/node"}
    if not required <= inputs.keys():
        raise ValueError("expected Node, CPython and mobile desktop programs in verified AOT units")
    return dict(system_sha256=system.hex(), system_bytes=expanded, inputs=inputs,
                units=dict(units), hap_bytes=path.stat().st_size, blocks_bytes=len(app))


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("hap", type=Path)
    ap.add_argument("--report", type=Path)
    args = ap.parse_args()
    report = audit(args.hap)
    if args.report:
        args.report.write_text(json.dumps(report, indent=2, sort_keys=True)+"\n")
    print(f"HAP {report['hap_bytes']} bytes, EROFS {report['system_bytes']} bytes, "
          f"{len(report['inputs'])} ELF, {sum(report['units'].values())} matching AOT units")
