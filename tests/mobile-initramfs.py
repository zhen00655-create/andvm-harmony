#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Synthetic checks for metadata-preserving guest-helper refreshes."""
import importlib.util
from pathlib import Path
import stat
import struct
import unittest

spec = importlib.util.spec_from_file_location('refresh', Path(__file__).resolve().parents[1]/'scripts/refresh-mobile-initramfs.py')
r = importlib.util.module_from_spec(spec)
spec.loader.exec_module(r)


def entry(ino, mode, data=b'', major=0, minor=0):
    return ([ino, mode, 0, 0, 1, 0, len(data), 0, 0, major, minor, 0, 0], data)


def synthetic_elf(archive, extended=False):
    names = b'\0.shstrtab\0.init.ramfs\0.init.ramfs.info\0.symtab_shndx\0'
    body = bytearray(64+5*64)
    body[:6] = b'\x7fELF\x02\x01'
    struct.pack_into('<HH', body, 16, 1, 183)
    struct.pack_into('<Q', body, 40, 64)
    struct.pack_into('<HHH', body, 58, 64, 0 if extended else 5, 0xffff if extended else 1)
    if extended:
        struct.pack_into('<Q', body, 64+32, 5)
        struct.pack_into('<I', body, 64+40, 1)
    for i, (name, kind, payload) in enumerate([
        (b'.shstrtab', 3, names), (b'.init.ramfs', 1, archive),
        (b'.init.ramfs.info', 1, struct.pack('<Q', len(archive))),
        (b'.symtab_shndx', 18, b'\x04\0\0\0')], 1):
        struct.pack_into('<IIQQQQIIQQ', body, 64+i*64, names.index(name), kind, 0, 0, len(body), len(payload), 0, 0, 1, 0)
        body += payload
    return body


class RefreshTest(unittest.TestCase):
    def test_devices_symlinks_hardlinks_preserved(self):
        original = {
            'dev': entry(1, stat.S_IFDIR|0o755),
            'dev/console': entry(2, stat.S_IFCHR|0o600, major=5, minor=1),
            'bin': entry(3, stat.S_IFDIR|0o755),
            'bin/busybox': entry(4, stat.S_IFREG|0o755, b'busybox'),
            'bin/sh': entry(5, stat.S_IFLNK|0o777, b'busybox'),
            'a': entry(6, stat.S_IFREG|0o600), 'b': entry(6, stat.S_IFREG|0o600, b'linked'),
        }
        original['a'][0][4] = original['b'][0][4] = 2
        before = r.read_cpio(r.write_cpio(original))
        after = r.read_cpio(r.write_cpio(r.overlay(dict(before), {'mobile/helper': (0o755, b'new')})))
        for name, value in before.items():
            self.assertEqual(value, after[name])
        self.assertEqual(after['mobile/helper'][1], b'new')
        with self.assertRaises(ValueError):
            r.overlay(after, {'bin/sh': (0o755, b'replace-symlink')})
        with self.assertRaises(ValueError):
            r.overlay(after, {'bin/sh/file': (0o755, b'bad-parent')})

    def test_elf_indices_and_original_sections(self):
        old = r.write_cpio({'init': entry(1, stat.S_IFREG|0o755, b'old')})
        new = r.write_cpio({'init': entry(1, stat.S_IFREG|0o755, b'new-init')})
        for extended in [False, True]:
            original = synthetic_elf(old, extended)
            result = r.replace_ramdisk(original, old, new)
            self.assertEqual(result[:64+2*64], original[:64+2*64])
            self.assertEqual(result[64+4*64:len(original)], original[64+4*64:])
            offset, size = struct.unpack_from('<QQ', result, 64+2*64+24)
            self.assertEqual(result[offset:offset+size], new)
            with self.assertRaises(ValueError):
                r.replace_ramdisk(original, b'wrong', new)

    def test_reject_ambiguous_archives(self):
        data = r.write_cpio({'init': entry(1, stat.S_IFREG|0o755, b'old')})
        for invalid in [data[:100], data+b'evil']:
            with self.assertRaises(ValueError):
                r.read_cpio(invalid)
        for name in ['../init', '/init', 'a/../init']:
            with self.assertRaises(ValueError):
                r.safe_name(name)


if __name__ == '__main__':
    unittest.main()
