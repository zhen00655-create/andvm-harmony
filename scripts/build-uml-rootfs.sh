#!/usr/bin/env bash
# Build a static AArch64 /bin/sh and an uncompressed, root-owned Linux initramfs.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
linux=$1
work=$2
mkdir -p "$work"
cd "$work"
"$root/scripts/build-uml-resize.sh" "$work"
archive=busybox-1.36.1.tar.bz2
curl --fail --silent --show-error --location --retry 3 "https://busybox.net/downloads/$archive" -o "$archive"
echo "b8cc24c9574d809e7279c3be349795c5d5ceb6fdf19ca709f80cde50e47de314  $archive" | sha256sum -c -
tar -xf "$archive"
src=$work/busybox-1.36.1
make -C "$src" allnoconfig >/dev/null
"$linux/scripts/config" --file "$src/.config" -e CP -e MKDIR -e SWITCH_ROOT -e STATIC -e ASH -d SH_IS_NONE -e SH_IS_ASH \
    -e CHROOT -e UMOUNT -e FEATURE_SH_MATH -e ASH_ECHO -e ASH_TEST -e ECHO -e LS -e CAT -e UNAME -e MOUNT -e FEATURE_MOUNT_FLAGS -e SYNC -e WGET -e IFCONFIG -e ROUTE -e FEATURE_IFCONFIG_STATUS -e PWD
make -C "$src" oldconfig </dev/null >/dev/null
make -C "$src" CC=musl-gcc -j"$(nproc)" busybox >"$work/busybox-build.log"
readelf -h "$src/busybox" | grep -q 'Machine:.*AArch64'
if readelf -l "$src/busybox" | grep -q INTERP; then
    echo 'BusyBox unexpectedly requires a dynamic loader' >&2
    exit 1
fi
for spec in device management; do
    xml="/usr/share/plasma-wayland-protocols/kde-output-$spec-v2.xml"
    wayland-scanner client-header "$xml" "$spec.h"
    wayland-scanner private-code "$xml" "$spec.c"
done
cc -std=c11 -O2 -I. "$root/kernel/uml/rootfs/plasma/display-fit.c" device.c management.c -lwayland-client -o display-fit
cat > initramfs.list <<LIST
dir /newroot 755 0 0
dir /harmosail 755 0 0
dir /plasma 755 0 0
dir /mobile 755 0 0
dir /harness 755 0 0
file /harness/package.json $root/third_party/dsh/package.json 644 0 0
file /harness/package-lock.json $root/third_party/dsh/package-lock.json 644 0 0
file /harness/install-dsh $root/kernel/uml/rootfs/mobile/install-dsh 755 0 0
file /mobile/start-desktop $root/kernel/uml/rootfs/mobile/start-desktop 755 0 0
file /mobile/start-app $root/kernel/uml/rootfs/mobile/start-app 755 0 0
file /mobile/install-mobile $root/kernel/uml/rootfs/mobile/install-mobile 755 0 0
file /mobile/weston.ini $root/kernel/uml/rootfs/mobile/weston.ini 644 0 0
file /plasma/display-fit $work/display-fit 755 0 0
file /plasma/repair-panel.js $root/kernel/uml/rootfs/plasma/repair-panel.js 644 0 0
file /plasma/starter-login.sh $root/kernel/uml/rootfs/plasma/starter-login.sh 644 0 0
file /plasma/cli-packages $root/kernel/uml/rootfs/plasma/cli-packages 644 0 0
file /plasma/display-fit.desktop $root/kernel/uml/rootfs/plasma/display-fit.desktop 644 0 0
file /plasma/protocol-copyright /usr/share/doc/plasma-wayland-protocols/copyright 644 0 0
dir /sbin 755 0 0
dir /sys 555 0 0
file /sbin/resize2fs $work/resize2fs 755 0 0
file /sbin/dumpe2fs $work/dumpe2fs 755 0 0
file /sbin/e2fsck $work/e2fsck 755 0 0
file /sbin/grow-root $root/kernel/uml/rootfs/grow-root 755 0 0
file /harmosail/e2fsprogs-NOTICE $work/e2fsprogs-1.47.3/NOTICE 644 0 0
file /harmosail/enable-openrc $root/kernel/uml/rootfs/openrc/enable 755 0 0
file /harmosail/inittab $root/kernel/uml/rootfs/openrc/inittab 644 0 0
file /harmosail/login-shell $root/kernel/uml/rootfs/openrc/login-shell 755 0 0
file /harmosail/console $root/kernel/uml/rootfs/alpine-console 755 0 0
dir /etc 755 0 0
dir /data 755 0 0
file /etc/resolv.conf $root/kernel/uml/rootfs/resolv.conf 644 0 0
dir /bin 755 0 0
dir /dev 755 0 0
nod /dev/ubda 600 0 0 b 98 0
dir /proc 555 0 0
dir /tmp 1777 0 0
nod /dev/console 600 0 0 c 5 1
nod /dev/null 666 0 0 c 1 3
file /sbin/migrate-desktop $root/kernel/uml/rootfs/migrate-desktop 755 0 0
file /sbin/migrate-desktop.py $root/kernel/uml/rootfs/migrate-desktop.py 644 0 0
file /init $root/kernel/uml/rootfs/init 755 0 0
file /bin/busybox $src/busybox 755 0 0
LIST
for applet in cp chroot mkdir switch_root sh echo ls cat uname mount umount sync wget ifconfig route pwd; do
    echo "slink /bin/$applet busybox 777 0 0" >> initramfs.list
done
cc -O2 "$linux/usr/gen_init_cpio.c" -o gen_init_cpio
./gen_init_cpio -t 0 initramfs.list > rootfs.cpio
smoke=$(mktemp -d "$work/smoke.XXXXXX")
(cd "$smoke" && cpio -id --quiet 'bin' 'bin/*' 'init' 'tmp' < ../rootfs.cpio)
# Execute the exact shell and applet symlinks recovered from the built archive.
test "$(sudo chroot "$smoke" /bin/sh -c 'echo $((6*7)) >/tmp/answer && /bin/cat /tmp/answer')" = 42
sudo chroot "$smoke" /bin/sh -n /init
