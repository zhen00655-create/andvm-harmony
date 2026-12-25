#!/usr/bin/env bash
# Run identical public A64 instructions and shuffled addresses natively and
# through each decoder, without a kernel or writable Debian image build.
set -euo pipefail
dir=$(mktemp -d)
trap 'rm -rf -- "$dir"' EXIT
for arm in compact-engine grouped-loads shipping-load-chains; do
    sdk="$dir/$arm"
    mkdir -p "$sdk/src/arch/um/os-Harmony"
    cp upstream/darwin/include/uml_darwin*.h "$sdk/src/arch/um/os-Harmony/"
    HARMOSAIL_DECODER_EXPERIMENT="$arm" scripts/prepare-uml-el0.sh "$sdk"
    python3 scripts/link-uml-target.py "$sdk" "$sdk/el0.o" --engine-only
    clang -O2 -ffixed-x18 -I"$sdk/el0" -I"$sdk/src/arch/um/os-Harmony" tests/uml/full/load-chain-cost.c tests/uml/full/load-chain-loop.S \
        "$sdk/el0.o" -lm -o "$sdk/loop"
done
arms=(native compact-engine grouped-loads shipping-load-chains)
for round in {0..7}; do
    for shape in one-page same-page-pairs scattered; do
        for offset in {0..3}; do
            arm=${arms[(round + (round < 4 ? offset : 3-offset)) % 4]}
            exe=$arm
            if [[ $arm == native ]]; then exe=compact-engine; fi
            "$dir/$exe/loop" "$arm" "$shape" "$round"
        done
    done
done
