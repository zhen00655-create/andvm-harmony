#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
build=$(realpath "$1");repo=$PWD
sdk="$build/artifact/full/sdk"
work="$RUNNER_TEMP/mobile"
mkdir -p "$work" "$RUNNER_TEMP/private/mobile"
c++ -std=c++20 -Ikernel/uml/full/virtio -I"$sdk/virtio" -I"$sdk/virtio/device/vhost_user" tests/graphics/virgl-budget.cpp -o "$work/virgl-budget"
"$work/virgl-budget"
export HARMOSAIL_CLI_PACKAGES="$repo/kernel/uml/rootfs/plasma/cli-packages"
export HARMOSAIL_CONFIGURE_MOBILE="$repo/scripts/configure-mobile-desktop.sh"
export HARMOSAIL_INSTALL_HARNESS="$repo/scripts/install-harness.sh"
(
    cd upstream
    git apply "$repo/third_party/kernarium/patches/debian-plasma.patch"
    tools/rootfs/starter/build-all.sh --work "$work/build" --output "$work/image" --product debian-13-plasma-wayland
)
bash tests/uml/full/overlay-capacity.sh kernel/uml/full/port "$sdk/disk.seed"
python3 tests/mobile-initramfs.py
sudo python3 scripts/refresh-mobile-initramfs.py "$build/artifact" "$work/build/roots/debian-plasma"
mv "$work/image/debian-13-plasma-wayland.img" "$work/image/harmosail-vm-mobile.img"
cp kernel/uml/full/network/provider.c "$sdk/net/provider.c"
# The authenticated kernel SDK is refreshed with the same guest helpers used
# for phone packaging. The fixture uses the freshly provisioned GPT disk.
python3 scripts/build-virgl.py "$work/renderer"
export HARMOSAIL_VIRGL_PREFIX="$work/renderer/linux"
python3 scripts/link-uml-target.py "$sdk" "$work/libharmosail_linux.so"
cc -I kernel/uml/full/port tests/uml/full/runner.c -ldl -pthread -o "$work/run-full"
LD_LIBRARY_PATH="$work:$build" python3 tests/uml/full/mobile-desktop.py "$work/run-full" "$work/libharmosail_linux.so" \
    "$work/image/harmosail-vm-mobile.img" "$RUNNER_TEMP/private/mobile" --check "${HARMOSAIL_MOBILE_CHECK:-all}"
