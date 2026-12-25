#!/usr/bin/env bash
# Produce the target engine on a Linux x86-64 runner with the public OpenHarmony NDK.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
work=${1:?pass an empty build directory}
mkdir -p "$work"
work=$(cd "$work" && pwd)
cd "$work"
url=https://repo.huaweicloud.com/openharmony/os/6.1-Release/ohos-sdk-windows_linux-public.tar.gz
curl -fL --retry 3 --max-time 1200 "$url" -o public-sdk.tar.gz
echo 'b833b75a64ee46bbd7880921abbb49b733ec5c8171b6684c9b524d57f624cee0  public-sdk.tar.gz' | sha256sum -c -
tar -tzf public-sdk.tar.gz > archive.list
mapfile -t native < <(grep -Ei '(^|/)native-linux[^/]*\.zip$' archive.list)
[[ ${#native[@]} = 1 ]]
tar -xOzf public-sdk.tar.gz "${native[0]}" > native.zip
unzip -q native.zip -d toolchain
mapfile -t clang < <(find "$PWD/toolchain" -path '*/llvm/bin/clang')
[[ ${#clang[@]} = 1 ]]
ndk=${clang[0]%/llvm/bin/clang}
sdk="$work/sdk"
mkdir -p "$sdk/src/arch/um/os-Harmony"
cp "$root/upstream/darwin/include/"uml_darwin*.h "$sdk/src/arch/um/os-Harmony/"
"$root/scripts/prepare-uml-el0.sh" "$sdk"
python3 "$root/scripts/link-uml-target.py" "$sdk" "$work/arm64-el0.o" --ndk "$ndk" --engine-only
readelf -h arm64-el0.o | grep -E '(Type:.*REL|Machine:.*AArch64)'
readelf -sW arm64-el0.o > symbols.txt
grep -E 'FUNC .* [0-9]+ darwin_uml_enter_guest$' symbols.txt
"$ndk/llvm/bin/clang" --target=aarch64-linux-ohos --sysroot="$ndk/sysroot" -O2 -ffixed-x18 \
    -I"$sdk/src/arch/um/os-Harmony" -I"$sdk/el0" "$root/tests/uml/full/el0-sequence.c" \
    arm64-el0.o -Wl,--gc-sections -lm -o arm64-el0-check
sha256sum arm64-el0.o arm64-el0-check > SHA256SUMS

# Test the device libc++, assembler and linker before building the full HAP.
if [[ -f "$root/scripts/prepare-kernarium-blocks.py" ]]; then
    python3 "$root/scripts/prepare-kernarium-blocks.py" "$root/upstream" "$sdk/blocks"
    bash "$root/scripts/build-kernarium-blocks.sh" "$sdk/blocks" "$work/libharmosail_blocks.so" "$ndk"
    readelf -d "$work/libharmosail_blocks.so"
fi

# Link an actual signed-code component for the HarmonyOS ABI. The guest
# fixture is a stand-alone Linux AArch64 shared object with no dependencies.
if [[ ${HARMOSAIL_TEST_SIGNED_LOOP:-0} == 1 ]]; then
    mkdir -p "$work/fixture/root" "$work/signed"
    "$ndk/llvm/bin/clang" --target=aarch64-linux-gnu -ffixed-x18 -fuse-ld=lld -shared -nostdlib \
        -Wl,-z,max-page-size=4096 "$root/tests/uml/full/aot-peer.S" -o "$work/fixture/root/libpeer.so"
    printf '%s\n' libpeer.so > "$work/fixture/libraries"
    git -C "$root/upstream" apply "$root/third_party/kernarium/patches/aot-elf-view.patch"
    python3 "$root/scripts/build-debian-aot.py" "$work/fixture/root" "$work/fixture/root/libpeer.so" \
        "$root/upstream" "$work/fixture/pack" --libraries "$work/fixture/libraries"
    HARMOSAIL_AOT_PACK="$work/fixture/pack" \
        bash "$root/scripts/build-kernarium-blocks.sh" "$sdk/blocks" "$work/signed/libharmosail_blocks.so" "$ndk"
    readelf -h "$work/signed/libharmosail_blocks.so" | grep -E 'Machine:.*AArch64'
    readelf -d "$work/signed/libharmosail_blocks.so" | grep -F libohcrypto.so
    readelf --dyn-syms --wide "$work/signed/libharmosail_blocks.so" > "$work/signed/symbols"
    grep -w harmosail_aot_bind_disk "$work/signed/symbols"
    if grep -E 'harmosail_bench_|harmosail_test_resumed_loops' "$work/signed/symbols"; then exit 1; fi
fi
