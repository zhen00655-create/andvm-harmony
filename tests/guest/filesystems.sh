#!/bin/sh
# Run inside the guest with e2fsprogs, xfsprogs and fuse-overlayfs installed.
set -eu
scratch=$(mktemp -d /var/tmp/harmosail-fs.XXXXXX)
mountpoint=$scratch/mnt
loop=
cleanup() {
    if mountpoint -q "$mountpoint"; then umount "$mountpoint" || return 1; fi
    if [ -n "$loop" ]; then losetup -d "$loop" || return 1; fi
    rm -rf "$scratch"
}
trap cleanup EXIT
mkdir "$mountpoint"
for kind in ext2 ext3 xfs; do
    image=$scratch/$kind.img
    if [ "$kind" = xfs ]; then
        truncate -s 360M "$image"
        mkfs.xfs -q -f "$image"
    else
        truncate -s 12M "$image"
        mke2fs -q -F -t "$kind" "$image"
    fi
    next=$(losetup -f)
    losetup "$next" "$image"
    loop=$next
    mount -t "$kind" "$loop" "$mountpoint"
    echo "$kind:$scratch" >"$mountpoint/proof"
    umount "$mountpoint"
    mount -t "$kind" "$loop" "$mountpoint"
    test "$(cat "$mountpoint/proof")" = "$kind:$scratch"
    umount "$mountpoint"
    losetup -d "$loop"
    loop=
    rm "$image"
    echo "$kind remount passed"
done
mkdir "$scratch/lower" "$scratch/upper" "$scratch/work"
echo original >"$scratch/lower/file"
fuse-overlayfs -o "lowerdir=$scratch/lower,upperdir=$scratch/upper,workdir=$scratch/work" "$mountpoint"
test "$(cat "$mountpoint/file")" = original
echo changed >"$mountpoint/file"
test "$(cat "$scratch/lower/file")" = original
test "$(cat "$scratch/upper/file")" = changed
umount "$mountpoint"
echo 'FUSE copy-up passed'
