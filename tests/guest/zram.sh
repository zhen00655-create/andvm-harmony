#!/bin/sh
# Use a new zram device so a distribution's active swap remains available.
set -eu
index=$(cat /sys/class/zram-control/hot_add)
sys=/sys/block/zram$index
device=/dev/zram$index
active=false
cleanup() {
    if "$active"; then swapoff "$device" || return 1; fi
    # hot_remove resets the device itself. udev can briefly hold it open.
    for retry in 1 2 3 4 5 6 7 8 9 10; do
        if echo "$index" >/sys/class/zram-control/hot_remove; then return 0; fi
        sleep 1
    done
    return 1
}
trap cleanup EXIT
echo zstd >"$sys/comp_algorithm"
grep -Fq '[zstd]' "$sys/comp_algorithm"
echo 8388608 >"$sys/disksize"
mkswap "$device" >/dev/null
swapon "$device"
active=true
awk -v disk="$device" '$1 == disk && $2 == "partition" && $3 > 0 { print; found = 1 } END { exit !found }' /proc/swaps
echo zstd-swap-active
swapoff "$device"
active=false
trap - EXIT
cleanup
test ! -e "$sys"
echo swap-device-released
