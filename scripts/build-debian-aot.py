#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Generate an ELF-linked, page-verified ARM64 AOT component from a Debian release."""
import argparse
from collections import Counter
import hashlib
import json
import importlib.util
from pathlib import Path
import re
import struct
import sys


def hash_file(path):
    with path.open("rb") as source:
        return hashlib.file_digest(source, "sha256").hexdigest()


def initializer(hex_string):
    return "{" + ",".join(str(x) for x in bytes.fromhex(hex_string)) + "}"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("root", "image", "upstream", "out"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--libraries", type=Path, help="file containing one guest ELF path per line")
    parser.add_argument("--large-elf-window-kib", type=int, choices=(256, 512, 1024), default=256,
                        help="bound code generation per window for ELF text segments of at least 32 MiB")
    parser.add_argument("--feature-absent-hints", action="store_true",
                        help="use the pinned rewriter's HINT rule for BTI and SP return-signing aliases")
    parser.add_argument("--sha512", action="store_true", help="guard and emit the four ARMv8 SHA-512 vector instructions")
    parser.add_argument("--cxx-runtime", action="store_true", help="include this Debian root's libstdc++.so.6")
    parser.add_argument("--bind-direct-pages", action="store_true",
                        help="resolve a direct branch's missing executable page inside the signed frame")
    args = parser.parse_args()
    sys.path.insert(0, str(args.upstream.resolve() / "tools/aot"))
    import rewrite
    import elf64
    spec = importlib.util.spec_from_file_location("debian_aot_windows", Path(__file__).with_name("debian-aot-windows.py"))
    windows = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(windows)
    # The upstream memory thunks use the same permission-checked data TLB
    # as the block executor. Optional ISA extensions remain separately gated.
    allowed = (rewrite.BASE_COPY_CLASSES | rewrite.MEM_CLASSES | rewrite.FLOAT_CLASSES |
               rewrite.SIMD_CLASSES | rewrite.SIMD_STRUCT_CLASSES) | {
        "branch_imm", "condbranch", "compbranch", "testbranch", "branch_reg",
        "pcreladdr", "memop", "comswap", "float2int", "float2fix", "dp_1src", "dp_2src", "ldstord", "systemmove", "barriers", "hints",
    }
    # Linux arm64 AT_HWCAP bits. The callback ABI carries host features;
    # only the optional instruction pays for its own capability test.
    optional = {"FEAT_AES": 3, "FEAT_PMULL": 4, "FEAT_SHA1": 5, "FEAT_SHA256": 6,
                "FEAT_CRC32": 7, "FEAT_LSE": 8}
    if args.sha512:
        allowed |= {"cryptosha512_2", "cryptosha512_3"}
        optional["FEAT_SHA512"] = 21
    features = {"baseline", "FEAT_FP", "FEAT_AdvSIMD"} | optional.keys()
    upstream_library = rewrite.Library

    header = (Path(__file__).resolve().parents[1] / "kernel/uml/full/port/aot_metrics.h").read_text()
    event = {name: i for i, name in enumerate(re.findall(r"X\((\w+)\)", header))}

    if max(event.values()) >= 0x80:
        raise ValueError("STEP labels reserve bit 7 for unconditional exits")

    def step_group(encoding):
        if not encoding:
            return "step_other"
        cls = encoding.decode_class
        if cls in rewrite.PAIR_CLASSES:
            return "step_pair_memory"
        if cls in rewrite.MEM_CLASSES:
            return "step_scalar_memory"
        if cls.startswith("ldstexcl") or cls in {"memop", "comswap", "comswappr", "ldstord", "memcms"}:
            return "step_atomic"
        if cls in rewrite.FLOAT_CLASSES | rewrite.SIMD_CLASSES | rewrite.SIMD_STRUCT_CLASSES or cls.startswith("float"):
            return "step_fp_simd"
        if cls in {"systemmove", "systeminstrs", "exception", "barriers", "hints"}:
            return "step_system"
        return "step_other"

    class DebianLibrary(upstream_library):
        def page_test(self, target):
            if not args.bind_direct_pages:
                return super().page_test(target)
            # The common verified case falls through the same direct label
            # as upstream. Use the original entry budget on the slow path.
            asm, a = self.asm, rewrite.A
            before = len(asm._w)
            ready = self.lab("pageReady", before)
            page = (target - self.table_base) // rewrite.PAGE
            if not 0 <= page < 1 << 24:
                raise ValueError("direct gate page is outside the AOT table")
            asm.word(a.ldr_x(rewrite.T0, 31, rewrite.SLOT_PSTATE))
            if page >= 4096:
                asm.word(a.add_imm(rewrite.T0, rewrite.T0, page >> 12, shift12=True))
            asm.word(a.ldrb_w(rewrite.T0, rewrite.T0, page & 4095))
            asm.cbz(rewrite.T0, ready, sf=0, nz=True)
            self._materialize(rewrite.T0, target)
            asm.b("BIND_DIRECT_PAGE")
            asm.label(ready)
            self.tag("gate", before)
            self.stats.words["gate"] += len(asm._w) - before

        def _classify(self, offset, word):
            # The guest aux vector advertises neither PAuth nor BTI. These
            # architectural HINT encodings then leave guest state unchanged.
            # Keep non-HINT authentication instructions and waits on their
            # existing paths, independently of the physical CPU's features.
            if args.feature_absent_hints and word in (
                    0xd503241f, 0xd503245f, 0xd503249f, 0xd50324df,  # BTI / c / j / jc
                    0xd503233f, 0xd503237f, 0xd50323bf, 0xd50323ff): # PACI{A,B}SP, AUTI{A,B}SP
                return super()._classify(offset, word)
            e = self.decoder.decode(word)
            if not e or e.feature not in features or e.decode_class not in allowed:
                return self._step(offset, step_group(e))
            if e.feature in optional:
                ready = self.lab("feature", offset)
                self.asm.word(rewrite.A.ldr_x(rewrite.T0, 31, rewrite.SLOT_XTAB))
                self.asm.word(rewrite.A.ldr_x(rewrite.T0, rewrite.T0, 24))
                self.asm.tbz(rewrite.T0, optional[e.feature], ready, nz=True)
                self._exit_to(offset, "EXIT_STEP")
                self.asm.label(ready)
            if e.feature == "FEAT_SHA512" and e.mnemonic in ("SHA512H", "SHA512H2", "SHA512SU0", "SHA512SU1"):
                # All operands are SIMD registers already resident in the native
                # frame. The optional ISA test above leaves PC at STEP on a miss.
                self._site_key = f"{e.decode_class}:{e.mnemonic}"
                return self._copy(offset, word, e, [])
            return super()._classify(offset, word)

    if args.bind_direct_pages:
        upstream_exits = rewrite.emit_exits

        def emit_exits(asm, library):
            upstream_exits(asm, library)
            # T0 holds the architectural target throughout the host call.
            # All guest registers, SIMD registers and NZCV use upstream's
            # own preservation convention. The fifth callback is pack-local.
            a = rewrite.A
            asm.label("BIND_DIRECT_PAGE")
            rewrite.emit_save_state(asm)
            asm.word(a.ldr_x(0, 31, rewrite.REFILL_FRAME + rewrite.SLOT_XTAB))
            asm.word(a.mov_reg(1, rewrite.T0))
            asm.word(a.ldr_x(2, 31, rewrite.REFILL_FRAME + rewrite.SLOT_PSTATE))
            asm.word(a.ldr_x(9, 0, 32))
            asm.word(a.blr(9))
            asm.word(a.mov_reg(rewrite.T2, 0))
            rewrite.emit_restore_state(asm)
            asm.cbz(rewrite.T2, "EXIT_BRANCH_ABS")
            asm.word(a.br(rewrite.T2))

        rewrite.emit_exits = emit_exits
    rewrite.Library = DebianLibrary
    names = ["usr/bin/" + s for s in ("apt", "bash", "dash", "dpkg", "ls", "true", "python3.13", "kwin_wayland", "plasmashell")]
    names.extend("usr/lib/aarch64-linux-gnu/" + s for s in ("libc.so.6", "ld-linux-aarch64.so.1", "libQt6Core.so.6"))
    if (args.root / 'usr/bin/weston').exists() and not (args.root / 'usr/bin/plasmashell').exists():
        names = [name for name in names if not any(part in name for part in ('kwin_wayland','plasmashell','libQt6Core'))]
        names.extend('usr/bin/' + name for name in ('weston','foot','mousepad','thunar'))
    names.sort()
    node = "usr/local/lib/nodejs/bin/node"
    if (args.root / node).is_file():
        names.append(node)
    if args.libraries:
        names = [line.lstrip("/") for line in args.libraries.read_text().splitlines() if line.strip()]
    cxx_name = "usr/lib/aarch64-linux-gnu/libstdc++.so.6"
    if args.cxx_runtime and cxx_name not in names:
        names.append(cxx_name)
    if not names or len(names) != len(set(names)):
        parser.error("expected a nonempty and distinct set of guest ELF paths")
    for name in names:
        (args.root / name).resolve(strict=True).relative_to(args.root.resolve())
    system = hash_file(args.image)
    release = {"system_sha256": system, "inputs": {"/" + name: hash_file(args.root / name) for name in names}}
    manifest = json.dumps(release, sort_keys=True).encode()
    args.out.mkdir(parents=True, exist_ok=True)
    (args.out / "release.json").write_bytes(manifest)
    layout = rewrite.read_layout(rewrite.LAYOUT_HEADER)
    rows, reports = [], []
    cxx_range = (0, 0)
    with (args.out / "blob.bin").open("wb") as output, (args.out / "step-classes.bin").open("wb") as labels:
        for name in names:
            start_of_image = output.tell()
            path = args.root / name
            elf = elf64.Elf(path.read_bytes())
            segment = elf.executable_segment()
            # Keep the native blob references, entry displacement and guest VAs
            # within each upstream directory. Index them together by original SHA.
            chunk = args.large_elf_window_kib * 1024 if segment.filesz >= 32 * 1024 * 1024 else None
            end = segment.vaddr + segment.filesz
            starts = range(segment.vaddr // chunk * chunk, end, chunk) if chunk else (segment.vaddr,)
            functions = elf.functions() if chunk else None
            for low in starts:
                view = windows.Window(elf, segment, functions, release["inputs"]["/" + name],
                                      max(low, segment.vaddr), min(low+chunk, end)) if chunk else elf
                unit = rewrite.build_elf_unit(0, "/" + name, view, False, str(path))
                if "refused" in unit:
                    raise RuntimeError(unit["refused"])
                if any(k.split(":")[0] not in allowed | {"hint"} for k in unit["sites"]):
                    raise RuntimeError("unexpected instruction class in Debian AOT")
                blob, coverage = rewrite.build_blob([unit], layout, "harmosail-debian-" + system[:32], False,
                    manifest_sha256=hashlib.sha256(manifest).hexdigest(), system_sha256=system)
                origin = output.tell()
                if origin % 4096 or origin + len(blob) > 0xffffffff:
                    raise RuntimeError("signed pack exceeds the 32-bit page-index format")
                record = struct.unpack_from("<I", blob, 20)[0]
                pages = struct.unpack_from("<I", blob, record + 180)[0]
                at = struct.unpack_from("<I", blob, record + 204)[0]
                classes_at = labels.tell()
                classes = bytearray([event["step_unknown"]]) * (1024 * pages)
                # Inlined accesses can still STEP at runtime (permissions,
                # alignment, split pages). Label those exits as memory too.
                for site, offsets in unit["sites"].items():
                    cls = site.partition(":")[0]
                    if cls in {"memop", "comswap"}:
                        for pc in offsets:
                            classes[(pc - unit["table_base"]) // 4] = event["step_atomic"]
                    if cls in rewrite.MEM_CLASSES or cls == "ldstord":
                        kind = "step_pair_memory" if cls in rewrite.PAIR_CLASSES else "step_scalar_memory"
                        for pc in offsets:
                            classes[(pc - unit["table_base"]) // 4] = event[kind]
                for pc, cause in unit["step_list"]:
                    slot = (pc - unit["table_base"]) // 4
                    if not 0 <= slot < len(classes):
                        raise ValueError("STEP outside its unit")
                    # _step always exits to the ordinary engine at this exact PC.
                    # Dynamic permission, capability and alignment checks are
                    # emitted separately and never receive this bit.
                    classes[slot] = 0x80 | event.get(cause, event["step_other"])
                labels.write(classes)
                for page in range(pages):
                    digest = blob[at+32*page:at+32*(page+1)].hex()
                    rows.append((digest, origin, record, page, classes_at + 1024 * page))
                output.write(blob)
                reports.append(coverage["libraries"][0])
            if name == cxx_name:
                cxx_range = (start_of_image, output.tell())
            print("Compiled " + name, flush=True)
    (args.out / "coverage.json").write_text(json.dumps(reports, indent=2))
    multiplicity = Counter(row[0] for row in rows)
    with (args.out / "aot-pages.inc").open("w") as out:
        print(f"#define HARMOSAIL_AOT_CXX_RUNTIME {int(cxx_range[1] > cxx_range[0])}", file=out)
        print(f"constexpr uint32_t cxx_begin = {cxx_range[0]}, cxx_end = {cxx_range[1]};", file=out)
        print(f"#define HARMOSAIL_BIND_DIRECT_PAGES {int(args.bind_direct_pages)}", file=out)
        print(f"#define HARMOSAIL_AOT_SHA512 {int(args.sha512)}", file=out)
        print(f"#define HARMOSAIL_AOT_FEATURE_ABSENT_HINTS {int(args.feature_absent_hints)}", file=out)
        print(f"#define HARMOSAIL_AOT_WINDOW_KIB {args.large_elf_window_kib}", file=out)
        print(f"constexpr int64_t system_bytes = {args.image.stat().st_size};", file=out)
        print(f"constexpr Hash system_hash = {initializer(system)};", file=out)
        print("constexpr Page pages[] = {", file=out)
        for digest, origin, record, page, classes_at in sorted(rows):
            if multiplicity[digest] == 1:
                print(f"    {{{initializer(digest)}, {origin}, {record}, {page}, {classes_at}}},", file=out)
        print("};", file=out)
    print(f"ELF units {len(reports)}, unique page bindings {sum(n == 1 for n in multiplicity.values())}, blob bytes {(args.out / 'blob.bin').stat().st_size}")


if __name__ == "__main__":
    main()
