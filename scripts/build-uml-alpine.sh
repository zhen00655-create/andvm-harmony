#!/usr/bin/env bash
# Assemble a writable distribution disk from the same pinned upstream starter input.
set -euo pipefail
repo=$(cd "$(dirname "$0")/.." && pwd)
out=$1
sdk=$2
tree=$out/alpine-root
version=3.24.2
archive=alpine-minirootfs-$version-aarch64.tar.gz
digest=9bf70a7f18ea44094cbb5f70c58f9af129c8214745743db0e68e5502cc2ce773
curl -fsSL --retry 3 "https://dl-cdn.alpinelinux.org/alpine/v3.24/releases/aarch64/$archive" -o "$out/$archive"
echo "$digest  $out/$archive" | sha256sum -c -
mkdir -p "$tree"
sudo tar --numeric-owner -xzf "$out/$archive" -C "$tree"
sudo install -d -m 755 "$tree/data"
sudo install -m 755 "$repo/kernel/uml/rootfs/alpine-console" "$tree/sbin/harmosail-console"
sudo install -m 644 "$repo/kernel/uml/rootfs/resolv.conf" "$tree/etc/resolv.conf"
sudo chroot "$tree" /sbin/apk --version
sudo chroot "$tree" /sbin/apk info -v > "$out/artifact/full/alpine-packages.txt"
truncate -s 256M "$out/alpine.ext4"
sudo mke2fs -q -t ext4 -F -b 4096 -L harmosail-root -d "$tree" -E lazy_itable_init=0,lazy_journal_init=0 "$out/alpine.ext4"
python3 "$repo/scripts/uml-disk-seed.py" "$out/alpine.ext4" "$sdk/root.seed"
printf '%s\n' "alpine_version=$version" "alpine_arch=aarch64" "alpine_minirootfs_sha256=$digest" >> "$out/artifact/source.txt"
