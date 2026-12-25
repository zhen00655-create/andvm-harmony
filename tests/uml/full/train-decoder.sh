#!/usr/bin/env bash
# Train only on a disposable install and help boot. Timed runs and the Python
# holdout use fresh, uninstrumented binaries and independent writable disks.
set -euo pipefail
work=$1 build=$2 disk=$3 sdk=$4
dir="$work/pgo"
mkdir "$dir"
cp --reflink=auto "$work/volume/$disk" "$dir/$disk"
profile="$dir/decoder.profraw"
proftool=$(command -v llvm-profdata)
rt=$(clang -print-file-name=libclang_rt.profile-aarch64.a)
if [[ ! -f $rt ]]; then sudo apt-get install -y libclang-rt-dev; fi
test -f "$(clang -print-file-name=libclang_rt.profile-aarch64.a)"
HARMOSAIL_TRAIN_DECODER=1 python3 scripts/link-uml-target.py "$sdk" "$work/engine/libharmosail_linux.so" --reuse-devices
env HARMOSAIL_PHASE_PROFILE=1 HARMOSAIL_COUNTERS_ONLY=1 HARMOSAIL_DUMP_DECODER_PROFILE="$profile" \
    LLVM_PROFILE_FILE="$dir/exit-%p.profraw" HARMOSAIL_AOT_LEGACY_BACKOFF=1 \
    HARMOSAIL_DATA_DIR="$dir" HARMOSAIL_TEST_STARTER="$disk" HARMOSAIL_TEST_MAX_RAM=1 \
    LD_LIBRARY_PATH="$work/engine:$build" timeout 600 "$build/run-full" "$work/engine/libharmosail_linux.so" \
    </dev/null > "$dir/serial" 2>&1 || { tail -35 "$dir/serial"; exit 1; }
tr -d '\r' < "$dir/serial" > "$dir/clean"
grep -qx HS_FINISHED "$dir/clean"
grep -q '^HS_AOT_NPM ' "$dir/clean"
test -s "$profile"
"$proftool" merge -o "$dir/decoder.profdata" "$profile"
"$proftool" show --function=pd_run --counts "$dir/decoder.profdata" > "$dir/summary"
grep -E 'pd_run|Function count|Counters:' "$dir/summary" | cut -c1-160
grep -E 'Function count: [1-9][0-9]*' "$dir/summary"
HARMOSAIL_DECODER_PROFDATA="$dir/decoder.profdata" python3 scripts/link-uml-target.py "$sdk" "$work/engine/libharmosail_linux.so" --reuse-devices
llvm-nm "$work/engine/libharmosail_linux.so" > "$dir/symbols"
if grep -E '__llvm_profile_write_file|harmosail_dump_decoder_profile' "$dir/symbols"; then exit 1; fi
