#!/usr/bin/env bash
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
sdk=${1:?pass the SDK staging directory}
decoder="$root/el0-source"
[[ $(git -C "$decoder" rev-parse HEAD) == 90fe88ca71794d29eecddc4b8925d68b79a2c342 ]]
mkdir -p "$sdk/el0/core"
cp "$decoder/src/core/"{*.h,cpu.c,decode.c,exec_fpsimd.c} "$sdk/el0/core/"
cp "$decoder/src/"{predecode.c,predecode.h} "$sdk/el0/"
patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/predecode.patch"
patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/branch-pairs.patch"
patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/memory-pairs.patch"
patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/threaded-cache.patch"
patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/crc32.patch"
patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/atomic-order.patch"
patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/atomic-page-fault.patch"
patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/load-compare.patch"
patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/register-dispatch.patch"
patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/loop-handoff.patch"
patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/count-dispatch.patch"
if [[ ${HARMOSAIL_CONDITIONAL_FALLTHROUGH:-0} == 1 ]]; then
    patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/conditional-fallthrough.patch"
fi
cp "$decoder/src/mmu.h" "$decoder/LICENSE" "$decoder/NOTICE" "$root/kernel/uml/full/el0/"{execute.c,dispatch.h,native_sha.h,native_crc.h} "$sdk/el0/"
cp "$root/kernel/uml/full/port/aot_metrics.h" "$root/kernel/uml/full/blocks/block_abi.h" "$sdk/el0/"
if [[ ${HARMOSAIL_INLINE_PAIRS:-0} == 1 ]]; then
    patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/inline-pairs.patch"
fi
# New application and SDK builds use the qualified compact representation.
# Named experiments retain their own baseline so each comparison changes
# only its requested variable. "legacy" reconstructs the previous layout.
experiment=${HARMOSAIL_DECODER_EXPERIMENT:-default}
if [[ $experiment == default && ${HARMOSAIL_INLINE_PAIRS:-0} != 1 && ${HARMOSAIL_CONDITIONAL_FALLTHROUGH:-0} != 1 ]]; then
    experiment=compact-engine
fi
case "$experiment" in
    exclusive-loops|aot-exit-census-loops) touch "$sdk/el0/exclusive-loops" ;;
    packed-translation|packed-distance|compact-engine|shipping-stack-pairs|shipping-immutable-groups|shipping-fetch-victim|shipping-pc-sets|shipping-lazy-state|shipping-hot-calls|shipping-address-pair|shipping-offset-pair|shipping-load-chains|grouped-loads)
        patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/packed-translation.patch"
        if [[ $experiment == packed-distance ]]; then
            patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/packed-distance.patch"
        fi ;;
    predecoded-exclusives) patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/predecoded-exclusives.patch" ;;
    learn-load-fusion) patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/learn-load-fusion.patch" ;;
    no-load-fusion) patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/no-load-fusion.patch" ;;
    fallback-slice) patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/fallback-slice.patch" ;;
    indexed-sp) patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/indexed-sp.patch" ;;
    interpreter-only) touch "$sdk/el0/interpreter-only" ;;
    outline-refill) patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/outline-refill.patch" ;;
    aot-reprobe-128|aot-reprobe-2048|reprobe-census)
        patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/aot-reprobe.patch" ;;
    recent-data-page) patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/recent-data-page.patch" ;;
    direct-target) patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/direct-target.patch" ;;
    shared-entry-tlb) patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/shared-entry-tlb.patch" ;;
    optimized-codegen) touch "$sdk/el0/optimized-codegen" ;;
esac
case "$experiment" in
    compact-decoder|compact-engine|shipping-stack-pairs|shipping-immutable-groups|shipping-fetch-victim|shipping-pc-sets|shipping-lazy-state|shipping-hot-calls|shipping-address-pair|shipping-offset-pair|shipping-load-chains|grouped-loads) patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/compact-decoder.patch" ;;
esac
if [[ $experiment == shipping-stack-pairs ]]; then
    patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/stack-pair-run.patch"
fi
case "$experiment" in
    shipping-load-chains|grouped-loads)
        patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/load-chain.patch"
        if [[ $experiment == shipping-load-chains ]]; then
            printf '%s\n' '#define HARMOSAIL_REUSE_LOAD_PAGE 1' >> "$sdk/el0/predecode.h"
        fi ;;
esac
case "$experiment" in
    shipping-immutable-groups|shipping-fetch-victim|shipping-pc-sets|shipping-lazy-state|shipping-hot-calls|shipping-address-pair|shipping-offset-pair)
        patch -d "$sdk/el0" -p1 -i "$root/kernel/uml/full/el0/${experiment#shipping-}.patch" ;;
esac
