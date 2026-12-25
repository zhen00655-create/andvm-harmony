#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Exercise the host disk opener with the actual seed and ext4 tools.
set -euo pipefail
port=$(realpath "$1")
seed=$(realpath "$2")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
cat > probe.c <<'C'
#include "host.h"
#include <stdlib.h>
#include "code_stamp.h"
void harmosail_track_immutable(int enabled) {}
int harmosail_space_monitor_enabled(void) { return 0; }
void harmosail_marker_open(int directory, const char *image) {}
void harmosail_marker_close(void) {}
int main(int argc, char **argv) {
    int err = harmosail_disk_start(".", argc > 1 ? atoi(argv[1]) : 0, "harmosail-vm-test.erofs");
    harmosail_disk_close();
    return err != 0;
}
C
cat > seed.S <<ASM
.section .rodata
.global harmosail_seed_begin,harmosail_seed_end,harmosail_root_begin,harmosail_root_end
harmosail_seed_begin:
.incbin "$seed"
harmosail_seed_end:
harmosail_root_begin:
harmosail_root_end:
.section .note.GNU-stack,"",%progbits
ASM
cc -O2 -I"$port" probe.c "$port/disk.c" seed.S -o probe
# The disk opener only needs the EROFS magic; this test never mounts the lower.
truncate -s 4096 harmosail-vm-test.erofs
printf '\xe2\xe1\xf5\xe0' | dd of=harmosail-vm-test.erofs bs=1 seek=1024 conv=notrunc status=none
disk=harmosail-vm-test.erofs.state.ext4
./probe
test "$(stat -c %s "$disk")" -eq $((2 << 30))
test "$(( $(stat -c %b "$disk") * 512 ))" -lt $((256 << 20))
# The fresh ext4 seed is smaller than 256 MiB. Recreate the previous layout.
truncate -s 256M "$disk"
e2fsck -pf "$disk"
resize2fs "$disk"
echo retained > marker
debugfs -w -R 'write marker /upgrade-marker' "$disk"
./probe
test "$(stat -c %s "$disk")" -eq $((2 << 30))
e2fsck -pf "$disk"
resize2fs "$disk"
test "$(debugfs -R 'cat /upgrade-marker' "$disk" 2>/dev/null)" = retained
LC_ALL=C dumpe2fs -h "$disk" 2>/dev/null | awk '/^Block count:/ {n=$3} /^Block size:/ {s=$3} END {exit n*s != 2147483648}'
truncate -s 3G "$disk"
./probe
test "$(stat -c %s "$disk")" -eq $((3 << 30))
echo 'Fresh sparse 2 GiB, 256 MiB upgrade with retained file, and existing 3 GiB disk passed.'

./probe 4096
test "$(stat -c %s "$disk")" -eq $((4 << 30))
e2fsck -pf "$disk"
resize2fs "$disk"
test "$(debugfs -R 'cat /upgrade-marker' "$disk" 2>/dev/null)" = retained
./probe 2048
test "$(stat -c %s "$disk")" -eq $((4 << 30))
./probe 8192
test "$(stat -c %s "$disk")" -eq $((8 << 30))
! ./probe 3072
echo 'Selected 4/8 GiB expansion retains data; smaller choices never shrink; invalid capacities rejected.'
