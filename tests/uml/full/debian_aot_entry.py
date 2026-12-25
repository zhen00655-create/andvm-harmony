# SPDX-License-Identifier: GPL-2.0-only
"""Execute short, complete ELF instruction sequences through the upstream ENTER ABI.

The reference function is linked into the test executable by the ELF linker.
Only register-immediate operations ending in RET are admitted by this test.
"""
import hashlib
from pathlib import Path
import struct
import subprocess
import tempfile


def exercise(elf, blob, upstream):
    segment = elf.executable_segment()
    record = struct.unpack_from("<I", blob, 20)[0]
    if blob[record + 96:record + 128] != hashlib.sha256(elf.data).digest():
        raise ValueError("ELF digest mismatch")
    base, end, table, words = struct.unpack_from("<QQII", blob, record + 152)
    hashes = struct.unpack_from("<I", blob, record + 204)[0]
    anchors = table + ((2 * words + 4095) & ~4095)
    enter = struct.unpack_from("<I", blob, 24)[0]
    actual = elf.data[segment.offset:segment.offset + segment.filesz]
    chosen = {}
    for i in range(0, len(actual) - 7, 4):
        word, ret = struct.unpack_from("<II", actual, i)
        pc = segment.vaddr + i
        if ret != 0xd65f03c0 or pc % 4096 > 4088 or word in chosen:
            continue
        if word & 0x7f80001f != 0x52800000 and word & 0x9f8003ff != 0x91000000:
            continue
        index = (pc - base) // 4
        relative = struct.unpack_from("<H", blob, table + 2 * index)[0]
        if not relative or not struct.unpack_from("<H", blob, table + 2 * index + 2)[0]:
            continue
        page = index // 1024
        file_page = segment.offset - (segment.vaddr - base) + 4096 * page
        if file_page < 0:
            continue
        source = elf.data[file_page:file_page + 4096].ljust(4096, b"\0")
        if hashlib.sha256(source).digest() != blob[hashes + 32*page:hashes + 32*(page+1)]:
            continue
        anchor = struct.unpack_from("<i", blob, anchors + page * 4)[0]
        native = anchors + anchor + 4 * relative
        if not 0 <= native <= len(blob) - 4:
            raise ValueError("entry out of range")
        chosen[word] = pc, page, native
        if len(chosen) == 8:
            break
    if not chosen:
        return 0
    src = Path(__file__).resolve().with_name("debian-aot-entry.c")
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp)
        (out / "blob.bin").write_bytes(blob)
        assembly = ['.section .text.aot,"ax",%progbits', '.balign 4096', '.global blob', 'blob:', '.incbin "blob.bin"']
        prototypes = []
        cases = []
        for n, (word, (pc, page, target)) in enumerate(chosen.items()):
            name = f"reference_{n}"
            assembly.extend([f".global {name}", name + ":", f".inst {word:#x}", "ret"])
            prototypes.append(f"extern uint64_t {name}(uint64_t);")
            cases.append(f"{{{pc}, {page}, {target}, {name}}},")
        assembly.append('.section .note.GNU-stack,"",%progbits')
        (out / "entries.S").write_text("\n".join(assembly) + "\n")
        (out / "cases.h").write_text("\n".join(prototypes + [
            f"#define ENTER_OFFSET {enter}", f"#define PAGES {(end-base)//4096}",
            "static const struct test_case cases[] = {", *cases, "};", ""]))
        subprocess.run(["cc", "-std=c11", "-Wall", "-Werror", "-O2", "-ffixed-x18", "-I.",
                        "-I" + str(upstream.resolve() / "darwin"), str(src), "entries.S",
                        "-Wl,-z,noexecstack", "-o", "check"], cwd=tmp, check=True)
        subprocess.run(["./check"], cwd=tmp, check=True, timeout=30)
    return len(chosen)
