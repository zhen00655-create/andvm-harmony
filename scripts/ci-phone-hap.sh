#!/usr/bin/env bash
# Build the full Linux desktop HAP on a clean ARM64 runner. Sign on the device owner's machine.
set -euo pipefail
workspace=$PWD
ndk=$DEVECO_SDK_HOME/default/openharmony/native
work=$RUNNER_TEMP/phone-build
mkdir -p "$work"
python3 scripts/build-virgl.py "$work/renderer" --ndk "$ndk" --venus-kernarium upstream
export HARMOSAIL_VIRGL_PREFIX="$work/renderer/venus/ohos"
export HARMOSAIL_CONFIGURE_MOBILE="$workspace/scripts/configure-mobile-desktop.sh"
export HARMOSAIL_INSTALL_HARNESS="$workspace/scripts/install-harness.sh"
export HARMOSAIL_CLI_PACKAGES="$workspace/kernel/uml/rootfs/plasma/cli-packages"
(
    cd upstream
    git apply "$workspace/third_party/kernarium/patches/debian-plasma.patch"
    tools/rootfs/starter/build-all.sh --work "$work/image" --output "$work/starter" --product debian-13-plasma-wayland
)
# Deliver current helpers and the Debian ABI display module to existing disks too.
python3 tests/mobile-initramfs.py
sudo python3 scripts/refresh-mobile-initramfs.py "$RUNNER_TEMP/uml/artifact" "$work/image/roots/debian-plasma"
# Keep the immutable system / writable overlay layout independently of AOT.
rootfs="$work/image/roots/debian-plasma"
system="$work/starter/debian-13-plasma-wayland.erofs"
sudo mkfs.erofs -zlz4 "$system" "$rootfs"
sudo fsck.erofs "$system"
python3 - "$work/starter" <<'PYMETA'
import hashlib, json, pathlib, shutil, sys
directory = pathlib.Path(sys.argv[1])
path = directory / "release-manifest.json"
manifest = json.loads(path.read_text())
name = "debian-13-plasma-wayland"
src, dest = name + ".img", name + ".erofs"
image = directory / dest
with image.open("rb") as stream:
    digest = hashlib.file_digest(stream, "sha256").hexdigest()
metadata = manifest["artifacts"][src]
size = image.stat().st_size
manifest["artifacts"][dest] = dict(size=size, sha256=digest, disk=dict(size=size, format="erofs"),
                                  package_inventory=metadata["package_inventory"])
shutil.copyfile(directory/(src+".packages.tsv"), directory/(dest+".packages.tsv"))
path.write_text(json.dumps(manifest))
PYMETA
disk=debian-13-plasma-wayland.erofs
# Validate the complete engine against the same newly built Debian used in the HAP.
HARMOSAIL_COMPLETE_BACKEND="$RUNNER_TEMP/uml/kernarium-linux" HARMOSAIL_VIRGL_PREFIX="$RUNNER_TEMP/renderer/venus/linux" \
    python3 scripts/link-uml-target.py "$RUNNER_TEMP/uml/artifact/full/sdk" "$work/linux-full/libharmosail_linux_kernarium.so"
python3 scripts/check-kernarium-link.py "$work/linux-full/libharmosail_linux_kernarium.so"
# Also obtain HarmonyOS compiler diagnostics when an integration check fails.
# Preserve the failure status: this does not publish a passing package on failure.
guest_status=0
python3 tests/uml/full/kernarium-debian.py "$RUNNER_TEMP/uml/run-full" \
    "$work/linux-full/libharmosail_linux_kernarium.so" "$work/starter/$disk" "$RUNNER_TEMP/private/kernarium-debian" || guest_status=$?
(
    cd "$work/starter"
    jq -er --arg d "$disk" '.artifacts[$d].sha256 + "  " + $d' release-manifest.json > SHA256SUMS
    sha256sum -c SHA256SUMS
    if [[ "$disk" == *.img ]]; then sgdisk --verify "$disk"; fi
    zstd -T0 --rm "$disk"
)
package_args=()
if [[ "${HARMOSAIL_RELEASE_APP:-false}" == true ]]; then package_args+=(--release-app); fi
if [[ -n "${ANDVM_ANDROID_BOOT_URL:-}" ]]; then
  mkdir -p "$work/android-stock-boot"
  curl -fsSL --retry 3 --output "$work/init_boot.img" "$ANDVM_ANDROID_BOOT_URL"
  python3 scripts/extract-android-initramfs.py "$work/init_boot.img" "$work/android-stock-boot/initramfs.cpio"
  package_args+=(--android-boot "$work/android-stock-boot")
fi
python3 scripts/uml_hap.py --artifact "$RUNNER_TEMP/uml/artifact" --ndk "$ndk" --desktop-starter "$work/starter" --unsigned "${package_args[@]}"
exit "$guest_status"
