#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Build the Debian ABI backend in the clean image, then remove build-only packages.
set -euo pipefail
root=$(realpath "$1")
repo=$(cd "$(dirname "$0")/.." && pwd)
test "$(chroot "$root" dpkg-query -W -f='${Version}' libweston-14-0)" = 14.0.2-1
work="$root/tmp/harmosail-weston"
mkdir -p "$work"
chroot "$root" dpkg-query -W -f='${binary:Package}\n' | sort > "$work/before"
chroot "$root" /usr/bin/env DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
    build-essential meson ninja-build chrpath pkg-config libwayland-dev wayland-protocols libdrm-dev \
    libinput-dev libxkbcommon-dev libpixman-1-dev libudev-dev libseat-dev libgbm-dev \
    libegl-dev libgles-dev libdisplay-info-dev libpng-dev liblcms2-dev libcairo2-dev libpango1.0-dev libgtk-3-dev
curl -fsSL --retry 3 https://deb.debian.org/debian/pool/main/w/weston/weston_14.0.2.orig.tar.xz -o "$work/source.tar.xz"
echo "b47216b3530da76d02a3a1acbf1846a9cd41d24caa86448f9c46f78f20b6e0ac  $work/source.tar.xz" | sha256sum -c -
tar xf "$work/source.tar.xz" -C "$work"
patch -d "$work/weston-14.0.2" -p1 < "$repo/third_party/weston/preferred-mode.patch"
patch -d "$work/weston-14.0.2" -p1 < "$repo/third_party/weston/mobile-shell.patch"
patch -d "$work/weston-14.0.2" -p1 < "$repo/third_party/weston/capture-permission.patch"
cp "$repo"/native/desktop/*.[ch] "$work/"
chroot "$root" meson setup /tmp/harmosail-weston/build /tmp/harmosail-weston/weston-14.0.2 \
    --buildtype=release --wrap-mode=nodownload -Dbackend-drm=true -Drenderer-gl=true \
    -Dbackend-drm-screencast-vaapi=false -Dbackend-headless=false -Dbackend-pipewire=false \
    -Dbackend-rdp=false -Dbackend-vnc=false -Dbackend-wayland=false -Dbackend-x11=false \
    -Dscreenshare=false -Dxwayland=false -Dsystemd=false -Dremoting=false -Dpipewire=false \
    -Dshell-desktop=true -Dshell-fullscreen=false -Dshell-ivi=false -Dshell-kiosk=false \
    -Dcolor-management-lcms=false -Dimage-jpeg=false -Dimage-webp=false -Dtools=[] \
    -Ddemo-clients=false -Dsimple-clients=[] -Dwcap-decode=false -Dtests=false -Ddoc=false
chroot "$root" ninja -C /tmp/harmosail-weston/build libweston/backend-drm/drm-backend.so desktop-shell/desktop-shell.so
module="$root/usr/local/lib/harmosail/drm-backend.so"
mkdir -p "$(dirname "$module")"
install -m755 "$work/build/libweston/backend-drm/drm-backend.so" "$module"
install -m755 "$work/build/desktop-shell/desktop-shell.so" "$(dirname "$module")/desktop-shell.so"
chroot "$root" wayland-scanner client-header /tmp/harmosail-weston/weston-14.0.2/protocol/weston-desktop-shell.xml /tmp/harmosail-weston/shell-protocol.h
chroot "$root" wayland-scanner private-code /tmp/harmosail-weston/weston-14.0.2/protocol/weston-desktop-shell.xml /tmp/harmosail-weston/shell-protocol.c
chroot "$root" wayland-scanner client-header /usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml /tmp/harmosail-weston/xdg-shell-protocol.h
chroot "$root" wayland-scanner private-code /usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml /tmp/harmosail-weston/xdg-shell-protocol.c
chroot "$root" sh -c 'cc -O2 -Wall -Werror=implicit-function-declaration /tmp/harmosail-weston/shell.c /tmp/harmosail-weston/apps.c /tmp/harmosail-weston/renderer.c /tmp/harmosail-weston/shell-protocol.c /tmp/harmosail-weston/xdg-shell-protocol.c -o /usr/local/lib/harmosail/harmosail-desktop $(pkg-config --cflags --libs wayland-client wayland-cursor wayland-egl egl glesv2 pangocairo gio-unix-2.0 gtk+-3.0) -lm'
chroot "$root" strip --strip-debug /usr/local/lib/harmosail/desktop-shell.so /usr/local/lib/harmosail/harmosail-desktop
chroot "$root" chrpath -d /usr/local/lib/harmosail/desktop-shell.so
chroot "$root" strip --strip-debug /usr/local/lib/harmosail/drm-backend.so
chroot "$root" chrpath -d /usr/local/lib/harmosail/drm-backend.so
install -Dm644 "$repo/third_party/weston/COPYING" "$root/usr/local/share/harmosail/weston-COPYING"
install -m644 "$repo/third_party/weston/preferred-mode.patch" "$root/usr/local/share/harmosail/weston-preferred-mode.patch"
install -m644 "$repo/third_party/weston/capture-permission.patch" "$root/usr/local/share/harmosail/weston-capture-permission.patch"
install -m644 "$repo/third_party/weston/mobile-shell.patch" "$root/usr/local/share/harmosail/weston-mobile-shell.patch"
chroot "$root" dpkg-query -W -f='${binary:Package}\n' | sort > "$work/after"
comm -13 "$work/before" "$work/after" > "$work/remove"
if [ -s "$work/remove" ]; then
    chroot "$root" /usr/bin/env DEBIAN_FRONTEND=noninteractive xargs -r -a /tmp/harmosail-weston/remove apt-get purge -y
fi
chroot "$root" apt-get clean
rm -rf "$work"
