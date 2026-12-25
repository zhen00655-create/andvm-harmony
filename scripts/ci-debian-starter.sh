#!/usr/bin/env bash
# Build the same Debian profile as the full HAP, without private input disks.
set -euo pipefail
export HARMOSAIL_CONFIGURE_MOBILE="$PWD/scripts/configure-mobile-desktop.sh"
export HARMOSAIL_INSTALL_HARNESS="$PWD/scripts/install-harness.sh"
export HARMOSAIL_CLI_PACKAGES="$PWD/kernel/uml/rootfs/plasma/cli-packages"
patch_file="$PWD/third_party/kernarium/patches/debian-plasma.patch"
(
    cd upstream
    git apply "$patch_file"
    tools/rootfs/starter/build-all.sh --work "$RUNNER_TEMP/image-build" --output "$RUNNER_TEMP/starter" --product debian-13-plasma-wayland
)
cd "$RUNNER_TEMP/starter"
disk=debian-13-plasma-wayland.img
cut -f1 "$disk.packages.tsv" | cut -d: -f1 | sort -u > "$RUNNER_TEMP/package-names"
while read -r name; do grep -Fx "$name" "$RUNNER_TEMP/package-names"; done < "$HARMOSAIL_CLI_PACKAGES"
sgdisk --verify "$disk"
jq -er --arg disk "$disk" '.artifacts[$disk].sha256 + "  " + $disk' release-manifest.json > SHA256SUMS
sha256sum -c SHA256SUMS
zstd -T0 --rm "$disk"
