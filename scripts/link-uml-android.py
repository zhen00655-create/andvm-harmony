#!/usr/bin/env python3
"""Link a separate UML kernel containing Kernarium's verified stock Android 17 init_boot."""
import argparse
import hashlib
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

RAMDISK_SHA256 = '9951e0ffa029785bbc596536a37d37e919d19e87b46ad43441641645370306d0'

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('sdk', type=Path)
parser.add_argument('ramdisk', type=Path)
parser.add_argument('output', type=Path)
parser.add_argument('--ndk', type=Path)
args = parser.parse_args()
ramdisk = args.ramdisk.resolve()
if hashlib.sha256(ramdisk.read_bytes()).hexdigest() != RAMDISK_SHA256:
    parser.error('expected the stock 20261121-los24-r29 init_boot ramdisk')
if args.output.name != 'libharmosail_android.so':
    parser.error('use a separate output named libharmosail_android.so')
carrier = args.sdk/'src/arch/um/os-Harmony/carrier.c'
if 'harmosail_android_args_begin' not in carrier.read_text():
    parser.error('the UML kernel SDK predates stock Android disk initialization')
def replace_ramdisk(source, target, initramfs):
    # Preserve all Kbuild section and symbol indices. Some LLVM objcopy
    # versions lose SHT_SYMTAB_SHNDX on this large relocatable object.
    elf = bytearray(source.read_bytes())
    if elf[:6] != b'\x7fELF\x02\x01' or struct.unpack_from('<HH', elf, 16) != (1, 183):
        raise ValueError('expected a little-endian ARM64 relocatable ELF')
    table, = struct.unpack_from('<Q', elf, 40)
    stride, count, strings = struct.unpack_from('<HHH', elf, 58)
    if stride != 64 or table + stride > len(elf):
        raise ValueError('invalid ELF section headers')
    if not count:
        count, = struct.unpack_from('<Q', elf, table + 32)
    if strings == 0xffff:
        strings, = struct.unpack_from('<I', elf, table + 40)
    if strings >= count or table + count * stride > len(elf):
        raise ValueError('invalid ELF section table')
    base, length = struct.unpack_from('<QQ', elf, table + strings * stride + 24)
    names = bytes(elf[base:base + length])
    contents = {b'.init.ramfs': initramfs, b'.init.ramfs.info': struct.pack('<Q', len(initramfs))}
    for header in range(table, table + count * stride, stride):
        name, kind = struct.unpack_from('<II', elf, header)
        end = names.index(0, name)
        payload = contents.pop(names[name:end], None)
        if payload is None:
            continue
        align, = struct.unpack_from('<Q', elf, header + 48)
        if kind != 1 or align > 65536 or (align and align & (align - 1)):
            raise ValueError('invalid initramfs section type or alignment')
        elf.extend(bytes(-len(elf) % max(align, 1)))
        struct.pack_into('<QQ', elf, header + 24, len(elf), len(payload))
        elf.extend(payload)
    if contents:
        raise ValueError('missing initramfs sections')
    target.write_bytes(elf)


with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    sdk = work/'sdk'
    sdk.mkdir()
    # Link against the same host ABI, engine and drivers. Give the ramdisk its own
    # destination so the independently verified Linux SDK stays byte-identical.
    for entry in args.sdk.resolve().iterdir():
        if entry.name == 'kernel.o':
            continue
        dest = sdk/entry.name
        try:
            dest.symlink_to(entry, target_is_directory=entry.is_dir())
        except OSError:
            if entry.is_dir():
                shutil.copytree(entry, dest)
            else:
                shutil.copyfile(entry, dest)
    replace_ramdisk(args.sdk/'kernel.o', sdk/'kernel.o', ramdisk.read_bytes())
    tools = Path(__file__).resolve().parent
    blank = ramdisk.with_name('blank-data.img.zst')
    raw = work/'blank.img'
    if blank.is_file() and hashlib.sha256(blank.read_bytes()).hexdigest() == '74e5794ad83b4685eba569bf797a155d8ebdc152d36f241ec6ea858886d009f9':
        if shutil.which('zstd'):
            subprocess.run(['zstd', '-qd', '--sparse', blank, '-o', raw], check=True)
        else:
            import zstandard
            with blank.open('rb') as src, raw.open('wb') as dst:
                zstandard.ZstdDecompressor().copy_stream(src, dst)
        if raw.stat().st_size != 4 * 1024**3:
            raise ValueError('unexpected Android data disk size')
        subprocess.run([sys.executable, tools/'uml-disk-seed.py', raw, sdk/'android-data.seed'], check=True)
    else:
        # The carrier's check_gpt()/open_disk() require a real GPT on the 4 GiB
        # writable data disk (misc/metadata/userdata).  A zero-filled disk is
        # rejected before the kernel starts, so synthesise the documented
        # Kernarium data-disk layout (capacity 4 GiB) and store its sparse seed.
        subprocess.run([sys.executable, tools/'make-android-data-disk.py',
                        '--seed', sdk/'android-data.seed', '--capacity-gib', '4'], check=True)
        if not (sdk/'android-data.seed').stat().st_size:
            raise ValueError('Android data disk seed is empty')
    stock_args = (tools.parent/'kernel/uml/android/kernel-command-line.txt').read_text().strip()
    # apexd holds an already-open loop descriptor while mounting its package.
    # Select Linux's default block-device compatibility within this guest.
    (sdk/'android-command-line').write_text(stock_args + ' bdev_allow_write_mounted=1\n')
    linker = tools/'link-uml-target.py'
    subprocess.run([sys.executable, linker, sdk, args.output, *(['--ndk', args.ndk] if args.ndk else []),
                    '--reuse-devices'], check=True)
