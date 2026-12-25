#!/usr/bin/env bash
# Build the standalone ext4 maintenance tools for the ARM64 boot environment.
set -euo pipefail
out=$1
archive=e2fsprogs-1.47.3.tar.xz
cd "$out"
curl --fail --silent --show-error --location --retry 3 \
    "https://www.kernel.org/pub/linux/kernel/people/tytso/e2fsprogs/v1.47.3/$archive" -o "$archive"
echo "857e6ef800feaa2bb4578fbc810214be5d3c88b072ea53c5384733a965737329  $archive" | sha256sum -c -
tar -xf "$archive"
cd e2fsprogs-1.47.3
./configure --disable-nls --disable-elf-shlibs --disable-fuse2fs --disable-uuidd \
    --without-crond-dir --without-systemd-unit-dir --without-libarchive > "$out/resize-configure.log"
make -j"$(nproc)" libs > "$out/resize-libs.log"
make -C resize -j"$(nproc)" resize2fs.static > "$out/resize-build.log"
make -C e2fsck -j"$(nproc)" e2fsck.static >> "$out/resize-build.log"
make -C misc -j"$(nproc)" dumpe2fs.static >> "$out/resize-build.log"
for program in resize/resize2fs e2fsck/e2fsck misc/dumpe2fs; do
    binary="$out/${program##*/}"
    install -m 755 "$program.static" "$binary"
    strip "$binary"
    readelf -h "$binary" | grep -q 'Machine:.*AArch64'
    if readelf -l "$binary" | grep -q INTERP; then
        echo "Unexpected ELF interpreter in $binary" >&2
        exit 1
    fi
done
