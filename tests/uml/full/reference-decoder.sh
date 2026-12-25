#!/usr/bin/env bash
# Link the pinned reference EL0 against the exact candidate kernel and devices.
set -euo pipefail
sdk=$1 libraries=$2 baseline=$3 work=$4
repo=$(cd "$(dirname "$0")/../../.." && pwd)
mkdir -p "$work/reference" "$work/reference-source/scripts" "$work/reference-sdk"
for lib in "$libraries"/libharmosail_{blocks,net,virtio}.so; do
    [[ ! -f "$lib" ]] || ln -s "$lib" "$work/reference/"
done
ln -s "$baseline/scripts/prepare-uml-el0.sh" "$work/reference-source/scripts/"
ln -s "$baseline/kernel" "$work/reference-source/kernel"
ln -s "$repo/el0-source" "$work/reference-source/el0-source"
for item in "$sdk"/*; do
    [[ ${item##*/} == el0 ]] || ln -s "$item" "$work/reference-sdk/"
done
if [[ ${HARMOSAIL_COMPARE_SDK_FRAMES:-0} == 1 ]]; then
    # This is the only benchmark that intentionally uses the older host
    # bookkeeping on one side. Never overwrite the candidate SDK symlink.
    unlink "$work/reference-sdk/src"
    cp -a --reflink=auto "$sdk/src" "$work/reference-sdk/src"
    cp "$sdk"/../legacy-frame/{vm.c,code_stamp.c,code_stamp.h} "$work/reference-sdk/src/arch/um/os-Harmony/"
    if cmp -s "$work/reference-sdk/src/arch/um/os-Harmony/code_stamp.c" "$sdk/src/arch/um/os-Harmony/code_stamp.c"; then
        echo "The SDK already contains the current frame implementation" >&2
        exit 1
    fi
fi
reference_layout=legacy
case ${HARMOSAIL_DECODER_EXPERIMENT:-} in
    shipping-immutable-groups|shipping-fetch-victim|shipping-pc-sets|shipping-lazy-state|shipping-hot-calls|shipping-address-pair|shipping-offset-pair|shipping-stack-pairs|shipping-load-chains) reference_layout=compact-engine ;;
esac
HARMOSAIL_DECODER_EXPERIMENT="$reference_layout" "$work/reference-source/scripts/prepare-uml-el0.sh" "$work/reference-sdk"
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == packed-distance ]]; then
    patch -d "$work/reference-sdk/el0" -p1 -i "$repo/kernel/uml/full/el0/packed-translation.patch"
    grep -Fq 'entry->tag ==' "$work/reference-sdk/el0/execute.c"
    grep -Fq 'd.cache->epoch << 48' "$sdk/el0/execute.c"
fi
reference_env=()
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == binding-ways ]]; then
    reference_env=(HARMOSAIL_DECODER_EXPERIMENT=frame-ways)
fi
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == timing-observers ]]; then
    reference_env=(HARMOSAIL_CPU_PROFILE=1)
    test -L "$work/reference/libharmosail_blocks.so"
    unlink "$work/reference/libharmosail_blocks.so"
    env "${reference_env[@]}" bash "$repo/scripts/build-kernarium-blocks.sh" "$sdk/blocks" "$work/reference/libharmosail_blocks.so"
fi
env -u HARMOSAIL_DECODER_EXPERIMENT "${reference_env[@]}" python3 "$repo/scripts/link-uml-target.py" "$work/reference-sdk" "$work/reference/libharmosail_linux.so" --reuse-devices
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == frame-ways || ${HARMOSAIL_DECODER_EXPERIMENT:-} == binding-ways ]]; then
    symbol=next_victim
    if [[ $HARMOSAIL_DECODER_EXPERIMENT == binding-ways ]]; then symbol=next_binding_victim; fi
    for lib in "$work/reference/libharmosail_linux.so" "$libraries/libharmosail_linux.so"; do
        llvm-nm "$lib" > "$work/frame-symbols"
        if [[ $HARMOSAIL_DECODER_EXPERIMENT == binding-ways ]]; then grep -w next_victim "$work/frame-symbols"; fi
        if [[ $lib == "$libraries/libharmosail_linux.so" ]]; then
            grep -w "$symbol" "$work/frame-symbols"
        elif grep -w "$symbol" "$work/frame-symbols"; then exit 1; fi
    done
fi
if [[ ${HARMOSAIL_DECODER_PROFILE:-0} == 1 ]]; then
    python3 "$repo/tests/uml/full/elf-text-digest.py" "$work/reference/libharmosail_linux.so" "$libraries/libharmosail_linux.so"
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == timing-observers ]]; then
        for dir in "$work/reference" "$libraries"; do
            llvm-nm -D "$dir/libharmosail_blocks.so" > "$work/observer-symbols"
            if [[ $dir == "$work/reference" ]]; then
                grep -w harmosail_count_legacy "$work/observer-symbols"
            elif grep -w harmosail_count_legacy "$work/observer-symbols"; then exit 1; fi
        done
    fi
    for arm in reference candidate; do
        lib="$work/reference/libharmosail_linux.so"
        if [[ $arm == candidate ]]; then lib="$libraries/libharmosail_linux.so"; fi
        llvm-nm --print-size --radix=d "$lib" | awk -v arm="$arm" '$NF=="pd_run" {print arm, "pd_run machine-code bytes:", $2+0}'
        llvm-objdump --disassemble-symbols=pd_run "$lib" > "$work/$arm-dispatch.asm"
        awk -v arm="$arm" '
            /<pd_run>:/ { found = 1 }
            /[[:space:]]bl[[:space:]].*<harmosail_(read|write)_pair>/ { calls++ }
            END { if (!found) exit 1; print arm, "pd_run static pair-helper call sites:", calls+0 }
        ' "$work/$arm-dispatch.asm"
    done
fi
