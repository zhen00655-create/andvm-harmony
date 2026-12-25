#!/usr/bin/env bash
set -euo pipefail
sdk="$RUNNER_TEMP/mixed-engines"
mkdir -p "$sdk/src/arch/um/os-Harmony" "$sdk/root"
cp upstream/darwin/include/uml_darwin*.h "$sdk/src/arch/um/os-Harmony/"
scripts/prepare-uml-el0.sh "$sdk"
case ${HARMOSAIL_DECODER_EXPERIMENT:-} in
    shipping-load-chains|grouped-loads) printf '%s\n' '#define HARMOSAIL_OBSERVE_LOAD_CHAINS 1' >> "$sdk/el0/predecode.h" ;;
esac
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == exclusive-loops ]]; then
    clang++ -O2 -std=c++20 -pthread -Ikernel/uml/full/blocks tests/uml/full/exclusive-loop.cpp -o "$sdk/exclusive-loop"
    "$sdk/exclusive-loop"
fi
python3 scripts/link-uml-target.py "$sdk" "$sdk/el0.o" --engine-only
case ${HARMOSAIL_DECODER_EXPERIMENT:-} in
    shipping-immutable-groups|shipping-fetch-victim|shipping-pc-sets|shipping-lazy-state|shipping-hot-calls|shipping-address-pair|shipping-offset-pair)
        sequence_flags=()
        if [[ $HARMOSAIL_DECODER_EXPERIMENT == shipping-immutable-groups ]]; then
            sequence_flags+=(-DHS_TEST_IMMUTABLE_GROUPS)
        fi
        clang "${sequence_flags[@]}" -O2 -ffixed-x18 -I"$sdk/src/arch/um/os-Harmony" -I"$sdk/el0" tests/uml/full/el0-sequence.c \
            "$sdk/el0.o" -Wl,--gc-sections -lm -o "$sdk/sequence"
        "$sdk/sequence" ;;
esac
python3 scripts/prepare-kernarium-blocks.py upstream "$sdk/blocks"
git -C upstream apply "$PWD/third_party/kernarium/patches/aot-elf-view.patch"
clang -shared -nostdlib -fPIC -Wl,-z,max-page-size=4096 tests/uml/full/aot-mixed.S -o "$sdk/root/libfixture.so"
clang -shared -nostdlib -fPIC -Wl,-z,max-page-size=4096 tests/uml/full/aot-peer.S -o "$sdk/root/libpeer.so"
printf '%s\n' /libfixture.so /libpeer.so > "$sdk/libraries"
export HARMOSAIL_AOT_PACK="$sdk/pack"
pack_options=()
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == direct-page-gates ]]; then pack_options+=(--bind-direct-pages); fi
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == feature-absent-hints ]]; then pack_options+=(--feature-absent-hints); fi
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == sha512 ]]; then pack_options+=(--sha512); fi
python3 scripts/build-debian-aot.py "$sdk/root" "$sdk/root/libfixture.so" upstream "$HARMOSAIL_AOT_PACK" --libraries "$sdk/libraries" "${pack_options[@]}"
HARMOSAIL_AOT_BENCH_TOGGLE=1 HARMOSAIL_AOT_TEST_COUNTERS=1 bash scripts/build-kernarium-blocks.sh "$sdk/blocks" "$sdk/libharmosail_blocks.so"
clang -O2 -fPIE -ffixed-x18 -I"$sdk/src/arch/um/os-Harmony" -I"$sdk/el0" tests/uml/full/aot-mixed.c \
  "$sdk/el0.o" -L"$sdk" -lharmosail_blocks -L"$sdk/root" -lfixture -lpeer -Wl,-rpath,"$sdk:$sdk/root",--gc-sections -lm -o "$sdk/test"
clang++ -O2 -ffixed-x18 -I"$sdk/src/arch/um/os-Harmony" -I"$sdk/blocks" tests/uml/full/block-entry.cpp \
  -L"$sdk" -lharmosail_blocks -Wl,-rpath,"$sdk" -o "$sdk/block-entry"
"$sdk/block-entry"
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == packed-translation || ${HARMOSAIL_DECODER_EXPERIMENT:-} == compact-engine ]]; then export HARMOSAIL_CHECK_TLB_WRAP=4095; fi
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == packed-distance ]]; then export HARMOSAIL_CHECK_TLB_WRAP=65535; fi
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == static-step ]]; then export HARMOSAIL_SKIP_STATIC_STEP=1; fi
for mode in 0 1 2 3; do
    env -u HARMOSAIL_LARGE_VERDICTS "$sdk/test" "$mode" "$sdk/root/libfixture.so" 512
done
for mode in 2 3; do
    HARMOSAIL_LARGE_VERDICTS=1 "$sdk/test" "$mode" "$sdk/root/libfixture.so" 16384
done

# Mode four enters through the production function, including the real cold
# and unsupported-instruction budgets and architectural register transfers.
python3 scripts/link-uml-target.py "$sdk" "$sdk/mixed-el0.o" --engine-only --mixed-dispatch
clang -O2 -fPIE -ffixed-x18 -I"$sdk/src/arch/um/os-Harmony" -I"$sdk/el0" tests/uml/full/aot-mixed.c \
  "$sdk/mixed-el0.o" -L"$sdk" -lharmosail_blocks -L"$sdk/root" -lfixture -lpeer -Wl,-rpath,"$sdk:$sdk/root",--gc-sections -lm -o "$sdk/mixed-test"
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-hot-calls ]]; then
    clang -O2 -ffixed-x18 -DHARMOSAIL_KERNARIUM_BLOCKS -DHS_TEST_CALL_HANDOFF \
        -I"$sdk/src/arch/um/os-Harmony" -I"$sdk/el0" tests/uml/full/el0-sequence.c \
        "$sdk/mixed-el0.o" -Wl,--gc-sections -lm -o "$sdk/check-call"
    "$sdk/check-call"
fi
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == exclusive-loops ]]; then export HARMOSAIL_REQUIRE_EXCLUSIVE_LOOPS=1; fi
"$sdk/mixed-test" 4 "$sdk/root/libfixture.so" 512

if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == sha512 ]]; then
    grep -qw sha512 /proc/cpuinfo
    HARMOSAIL_TEST_MASK_SHA512=1 "$sdk/mixed-test" 4 "$sdk/root/libfixture.so" 512
fi
