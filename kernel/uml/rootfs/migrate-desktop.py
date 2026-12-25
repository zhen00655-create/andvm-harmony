#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Prepare a writable overlay from an offline Debian installation.

Invoked in the read-only starter chroot. The old root and baseline are separate
read-only mounts. Publish a complete staging directory with one rename.
"""
import filecmp
import os
from pathlib import Path
import shutil
import stat
import subprocess
import sys
import tempfile

root = Path("/run/harmosail-migration")


def entries(directory):
    return {e.name for e in os.scandir(directory)}


def attrs(path):
    return {name: os.getxattr(path, name, follow_symlinks=False)
            for name in os.listxattr(path, follow_symlinks=False)}


def same_file(a, b, sa, sb, xa):
    if sa.st_mode != sb.st_mode or sa.st_uid != sb.st_uid or sa.st_gid != sb.st_gid:
        return False
    if sa.st_mtime_ns != sb.st_mtime_ns or xa != attrs(b):
        return False
    if stat.S_ISREG(sa.st_mode):
        return sa.st_size == sb.st_size and sa.st_nlink == sb.st_nlink == 1 and filecmp.cmp(a, b, shallow=False)
    if stat.S_ISLNK(sa.st_mode):
        return os.readlink(a) == os.readlink(b)
    return False


def migrate(src, base, volume):
    final = volume / "migrated"
    if final.exists():
        if not (final/"complete").is_file():
            raise RuntimeError("incomplete published migration")
        return
    if (volume/"upper").exists() and entries(volume/"upper"):
        raise RuntimeError("target overlay already contains changes")
    stage = volume / ".harmosail-migration-v1"
    owner = stage / "format"
    signature = b"harmosail-ext4-to-overlay-v1\n"
    if os.path.lexists(stage):
        if not stat.S_ISDIR(stage.lstat().st_mode):
            raise RuntimeError("unexpected migration staging entry")
        if entries(stage):
            if (not owner.exists() or not stat.S_ISREG(owner.lstat().st_mode) or
                    owner.read_bytes() != signature):
                raise RuntimeError("unknown files in migration staging directory")
            # A previous attempt could have written most of a 4 GiB source.
            # Reclaim only our unpublished stage before retrying the copy.
            shutil.rmtree(stage)
        else:
            stage.rmdir()
    stage.mkdir(mode=0o700)
    with owner.open("xb") as file:
        file.write(signature)
        file.flush()
        os.fsync(file.fileno())
    upper = stage / "upper"
    upper.mkdir()
    (stage / "work").mkdir()
    missing = []
    dirs = []
    counts = [0, 0]
    def inspect(rel, source_dir, base_dir, listing):
        dirs.append((rel, source_dir.stat()))
        listing.write(os.fsencode(rel) + b"\0")
        original = entries(source_dir)
        baseline = entries(base_dir) if base_dir is not None else set()
        missing.extend(rel / name for name in baseline - original)
        for name in sorted(original):
            local = rel / name
            old = source_dir / name
            new = base_dir / name if name in baseline else None
            st = old.lstat()
            xt = attrs(old)
            if any(k.startswith(("trusted.overlay.", "user.overlay.")) for k in xt) or (
                    stat.S_ISCHR(st.st_mode) and st.st_rdev == 0):
                raise RuntimeError("source contains nested OverlayFS metadata requiring a direct data volume")
            ns = new.lstat() if new else None
            if stat.S_ISDIR(st.st_mode):
                inspect(local, old, new if ns and stat.S_ISDIR(ns.st_mode) else None, listing)
            elif ns and same_file(old, new, st, ns, xt):
                counts[0] += 1
            elif stat.S_ISSOCK(st.st_mode):
                raise RuntimeError("offline filesystem contains a persistent socket")
            else:
                counts[1] += 1
                listing.write(os.fsencode(local) + b"\0")
    # GNU tar preserves hard links, ACLs, security labels, capabilities and
    # sparse files. A NUL-separated list keeps every valid Linux file name.
    with tempfile.NamedTemporaryFile(dir=root) as listing:
        inspect(Path("."), src, base, listing)
        listing.flush()
        common = ["--acls", "--xattrs", "--xattrs-include=*", "--selinux", "--numeric-owner", "--sparse"]
        with subprocess.Popen(["tar", *common, "-C", src, "--no-recursion", "--null", "-T", listing.name, "-cf", "-"],
                              stdout=subprocess.PIPE) as pack:
            unpack = subprocess.run(["tar", *common, "--same-owner", "--same-permissions", "-xpf", "-", "-C", upper],
                                    stdin=pack.stdout)
            pack.stdout.close()
            if pack.wait() or unpack.returncode:
                raise RuntimeError("could not copy original file metadata and contents")
    for path in missing:
        os.mknod(upper/path, stat.S_IFCHR | 0o600, os.makedev(0, 0))
    for rel, s in reversed(dirs):
        os.utime(upper/rel, ns=(s.st_atime_ns, s.st_mtime_ns), follow_symlinks=False)
    (stage/"complete").write_text(f"immutable={counts[0]} copied={counts[1]} whiteouts={len(missing)}\n")
    os.sync()
    os.rename(stage, final)
    os.sync()
    print("HarmoSail migrated Debian. " + (final/"complete").read_text().strip(), flush=True)


if __name__ == "__main__":
    migrate(root/"original", root/"baseline", root/"state")
