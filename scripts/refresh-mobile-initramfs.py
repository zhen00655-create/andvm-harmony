#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Refresh guest helpers in a verified SDK, preserving ELF section/symbol indices."""
import argparse
import hashlib
from pathlib import Path, PurePosixPath
import stat
import struct


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def safe_name(name):
    path = PurePosixPath(name)
    if path.is_absolute() or '..' in path.parts or not str(path):
        raise ValueError('unsafe archive name')
    return str(path)


def read_cpio(data):
    entries = {}
    at = 0
    while True:
        if data[at:at+6] != b'070701' or len(data) < at+110:
            raise ValueError('expected an uncompressed newc archive')
        fields = [int(data[at+6+i*8:at+14+i*8], 16) for i in range(13)]
        at += 110
        size, namesize = fields[6], fields[11]
        raw = data[at:at+namesize]
        if not namesize or len(raw) != namesize or raw[-1:] != b'\0' or b'\0' in raw[:-1]:
            raise ValueError('invalid newc name')
        name = safe_name(raw[:-1].decode('utf-8'))
        at = (at+namesize+3)&~3
        payload = data[at:at+size]
        if len(payload) != size or fields[12]:
            raise ValueError('invalid newc payload')
        at = (at+size+3)&~3
        if name == 'TRAILER!!!':
            if size or any(data[at:]):
                raise ValueError('unexpected data following newc trailer')
            return entries
        if name in entries:
            raise ValueError('duplicate archive name')
        entries[name] = (fields, payload)


def write_cpio(entries):
    data = bytearray()
    for name, (original, payload) in [*entries.items(), ('TRAILER!!!', ([0]*13, b''))]:
        raw = name.encode()+b'\0'
        fields = original.copy()
        fields[6], fields[11], fields[12] = len(payload), len(raw), 0
        data += b'070701'+''.join(f'{x:08x}' for x in fields).encode()+raw
        data += bytes(-len(data)%4)
        data += payload
        data += bytes(-len(data)%4)
    data += bytes(-len(data)%512)
    return bytes(data)


def overlay(entries, updates):
    inode = max((x[0][0] for x in entries.values()), default=0)+1
    for name, (mode, payload) in updates.items():
        name = safe_name(name)
        for parent in reversed(PurePosixPath(name).parents):
            if str(parent) == '.':
                continue
            key = str(parent)
            if key in entries and not stat.S_ISDIR(entries[key][0][1]):
                raise ValueError('archive parent is not a directory')
            if key not in entries:
                entries[key] = ([inode, stat.S_IFDIR|0o755, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0], b'')
                inode += 1
        if name in entries and not stat.S_ISREG(entries[name][0][1]):
            raise ValueError('refusing to replace a non-regular archive entry')
        entries[name] = ([inode, stat.S_IFREG|mode, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0], payload)
        inode += 1
    return entries


def replace_ramdisk(elf_data, previous, initramfs):
    # As in link-uml-android.py: retain SHT_SYMTAB_SHNDX and all symbol indices.
    elf = bytearray(elf_data)
    if elf[:6] != b'\x7fELF\x02\x01' or struct.unpack_from('<HH', elf, 16) != (1, 183):
        raise ValueError('expected a little-endian ARM64 relocatable ELF')
    table, = struct.unpack_from('<Q', elf, 40)
    stride, count, strings = struct.unpack_from('<HHH', elf, 58)
    if stride != 64 or table+stride > len(elf):
        raise ValueError('invalid ELF section headers')
    if not count:
        count, = struct.unpack_from('<Q', elf, table+32)
    if strings == 0xffff:
        strings, = struct.unpack_from('<I', elf, table+40)
    if strings >= count or table+count*stride > len(elf):
        raise ValueError('invalid ELF section table')
    base, length = struct.unpack_from('<QQ', elf, table+strings*stride+24)
    names = bytes(elf[base:base+length])
    contents = {b'.init.ramfs': initramfs, b'.init.ramfs.info': struct.pack('<Q', len(initramfs))}
    for header in range(table, table+count*stride, stride):
        name, kind = struct.unpack_from('<II', elf, header)
        end = names.index(0, name)
        label = names[name:end]
        payload = contents.pop(label, None)
        if payload is None:
            continue
        old_offset, old_size = struct.unpack_from('<QQ', elf, header+24)
        old = elf[old_offset:old_offset+old_size]
        if label == b'.init.ramfs' and (not old.startswith(previous) or any(old[len(previous):])):
            raise ValueError('kernel initramfs does not match the verified archive')
        align, = struct.unpack_from('<Q', elf, header+48)
        if kind != 1 or align > 65536 or (align and align & (align-1)):
            raise ValueError('invalid initramfs section type or alignment')
        elf.extend(bytes(-len(elf)%max(align, 1)))
        struct.pack_into('<QQ', elf, header+24, len(elf), len(payload))
        elf.extend(payload)
    if contents:
        raise ValueError('missing initramfs sections')
    return elf


def refresh(artifact, root, repo):
    manifest = artifact/'SHA256SUMS'
    verified = {}
    for line in manifest.read_text().splitlines():
        expected, name = line.split('  ', 1)
        name = safe_name(name)
        path = artifact/name
        if path.is_symlink() or not path.resolve().is_relative_to(artifact.resolve()) or digest(path) != expected:
            raise ValueError('SDK input failed manifest verification')
        verified[name] = expected
    required = ['rootfs.cpio', 'full/sdk/kernel.o']
    if not set(required) <= verified.keys():
        raise ValueError('SDK manifest is incomplete')
    # Validate the sealed SDK before refreshing reviewed display adapters.
    for name in ['display.cpp', 'virgl_device.cpp']:
        target = 'full/sdk/virtio/' + name
        if target not in verified:
            raise ValueError('SDK graphics source is missing from the manifest')
    graphics = {name: (repo/'kernel/uml/full/virtio'/name).read_bytes()
                for name in ['display.cpp', 'virgl_device.cpp', 'virgl_resource_budget.hpp']}
    previous = (artifact/'rootfs.cpio').read_bytes()
    updates = {}
    for dest, source, mode in [
        ('init', 'kernel/uml/rootfs/init', 0o755),
        ('plasma/starter-login.sh', 'kernel/uml/rootfs/plasma/starter-login.sh', 0o755),
        ('harness/package.json', 'third_party/dsh/package.json', 0o644),
        ('harness/package-lock.json', 'third_party/dsh/package-lock.json', 0o644),
        ('harness/install-dsh', 'kernel/uml/rootfs/mobile/install-dsh', 0o755),
        *[(f'mobile/{name}', f'kernel/uml/rootfs/mobile/{name}', mode) for name, mode in
          [('start-desktop', 0o755), ('start-app', 0o755), ('install-mobile', 0o755), ('weston.ini', 0o644)]]]:
        updates[dest] = (mode, (repo/source).read_bytes())
    module = root/'usr/local/lib/harmosail/drm-backend.so'
    blob = module.read_bytes()
    if blob[:6] != b'\x7fELF\x02\x01' or struct.unpack_from('<HH', blob, 16) != (3, 183):
        raise ValueError('expected the freshly built ARM64 shared Weston backend')
    updates['mobile/drm-backend.so'] = (0o755, blob)
    for name in ['desktop-shell.so', 'harmosail-desktop']:
        binary = (root/'usr/local/lib/harmosail'/name).read_bytes()
        if binary[:6] != b'\x7fELF\x02\x01' or struct.unpack_from('<H', binary, 18)[0] != 183:
            raise ValueError('expected ARM64 desktop executable')
        updates['mobile/' + name] = (0o755, binary)
    for name in ['COPYING', 'preferred-mode.patch', 'mobile-shell.patch', 'capture-permission.patch']:
        updates[f'mobile/weston-{name}'] = (0o644, (repo/'third_party/weston'/name).read_bytes())
    archive = write_cpio(overlay(read_cpio(previous), updates))
    kernel = artifact/'full/sdk/kernel.o'
    updated = replace_ramdisk(kernel.read_bytes(), previous, archive)
    provenance = '\n'.join(f'input-{name}={verified[name]}' for name in required)+'\n'
    provenance += ''.join(f'{hashlib.sha256(data).hexdigest()}  {name}\n' for name, (_, data) in sorted(updates.items()))
    # Failures above leave the verified inputs untouched. These are disposable CI copies.
    for name, data in graphics.items():
        target = 'full/sdk/virtio/' + name
        (artifact/target).write_bytes(data)
        verified[target] = ''
    kernel.write_bytes(updated)
    (artifact/'rootfs.cpio').write_bytes(archive)
    (artifact/'mobile-initramfs-source.txt').write_text(provenance)
    verified['mobile-initramfs-source.txt'] = ''
    manifest.write_text(''.join(f'{digest(artifact/name)}  ./{name}\n' for name in sorted(verified)))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('artifact', type=Path)
    parser.add_argument('debian_root', type=Path)
    args = parser.parse_args()
    refresh(args.artifact, args.debian_root, Path(__file__).resolve().parents[1])
