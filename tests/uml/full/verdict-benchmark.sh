#!/usr/bin/env bash
# Compare one engine option at a time, with profiling outside the timing pairs.
set -euo pipefail
work=$1 build=$2 disk=$3
if [[ -n ${RUNNER_TEMP:-} && -x /usr/bin/gdb ]]; then
    ulimit -c unlimited
    sudo sysctl -q -w "kernel.core_pattern=$work/core.%p"
fi
source "$(dirname "$0")/perf-phase.sh"
arms=(unused reference candidate reference candidate candidate reference candidate reference reference candidate)
# Finish the unprofiled pairs even if the host sampling tools are unavailable.
trials=(3 4 5 6 7 8 9 10)
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} != shipping-* ]]; then trials+=(1 2); fi
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-load-chains ]]; then
    # Six adjacent triplets, one for every ordering. Index 3 is the first
    # untimed-observer-free trial, as in the original paired comparison.
    arms=(unused unused unused reference grouped candidate grouped candidate reference candidate reference grouped
          candidate grouped reference reference candidate grouped grouped reference candidate)
    trials=({3..20})
fi
for trial in "${trials[@]}"; do
    arm=${arms[trial]}
    slots=512
    study=VERDICT
    engine="$work/engine"
    source_file="$build/artifact/full/sdk/el0/predecode.c"
    if [[ ${HARMOSAIL_DECODER_PROFILE:-0} == 1 ]]; then
        study=DECODER
        variant=$arm
        if [[ $arm == grouped ]]; then engine="$work/grouped"; fi
        if [[ $arm == reference && ${HARMOSAIL_IDENTICAL_ARMS:-0} != 1 ]]; then
            engine="$work/reference"
            source_file="$work/reference-sdk/el0/predecode.c"
        fi
    else
        if [[ $arm == candidate ]]; then slots=16384; fi
        variant=$slots
    fi
    dir="$work/verdict-$trial"
    mkdir "$dir"
    cp --reflink=auto "$work/volume/$disk" "$dir/$disk"
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == nvm-signed && $arm == reference ]]; then touch "$dir/.harmosail-disable-aot"; fi
    profile=()
    recorder=()
    if (( trial <= 2 )); then
        if [[ $trial == 1 ]]; then prepare_perf; fi
        profile=(HARMOSAIL_PHASE_PROFILE=1 HARMOSAIL_COUNTERS_ONLY=1 HARMOSAIL_PROFILE_CLOCK=1)
        recorder=("$perf" record --clockid CLOCK_MONOTONIC -F 99 -e cpu-clock:u -o "$dir/samples" --)
    fi
    if [[ $trial == 1 && $study == DECODER && ${HARMOSAIL_DIAGNOSE_FUSION:-0} == 1 ]]; then
        # All eight timing boots have finished. Instrument only the reference
        # decoder for this independent diagnostic boot.
        patch -d "$work/reference-sdk/el0" -p1 -i "$PWD/tests/uml/full/count-load-fusion.patch"
        HARMOSAIL_LOAD_FUSION_COUNTS=1 python3 scripts/link-uml-target.py "$work/reference-sdk" \
            "$engine/libharmosail_linux.so" --reuse-devices
        profile+=(HARMOSAIL_EXPECT_FUSION_COUNTS=1)
    fi
    select_slots=()
    if [[ $slots == 16384 ]]; then select_slots=(HARMOSAIL_LARGE_VERDICTS=1); fi
    if [[ ${HARMOSAIL_COMPARE_EARLY_BLOCKS:-0} == 1 ]]; then
        if [[ $arm == candidate ]]; then
            select_slots+=(HARMOSAIL_EARLY_BLOCKS=1 HARMOSAIL_EXPECT_EARLY_BLOCKS=1)
        else
            select_slots+=(HARMOSAIL_EXPECT_EARLY_BLOCKS=0)
        fi
    fi
    if [[ ${HARMOSAIL_COMPARE_LSE:-0} == 1 && $arm == candidate ]]; then
        select_slots+=(HARMOSAIL_GUEST_LSE=1)
    fi
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == warm-unsealed ]]; then
        if [[ $arm == candidate ]]; then
            select_slots+=(HARMOSAIL_WARM_UNSEALED=1 HARMOSAIL_EXPECT_UNSEALED_HEAT=2)
        else
            select_slots+=(HARMOSAIL_EXPECT_UNSEALED_HEAT=8)
        fi
    fi
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == short-step-backoff ]]; then
        if [[ $arm == candidate ]]; then select_slots+=(HARMOSAIL_SHORT_STEP_BACKOFF=1 HARMOSAIL_EXPECT_SHORT_STEP_BACKOFF=1)
        else select_slots+=(HARMOSAIL_EXPECT_SHORT_STEP_BACKOFF=0); fi
    fi
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == static-step ]]; then
        if [[ $arm == candidate ]]; then select_slots+=(HARMOSAIL_SKIP_STATIC_STEP=1 HARMOSAIL_EXPECT_STATIC_STEP=1)
        else select_slots+=(HARMOSAIL_EXPECT_STATIC_STEP=0); fi
    fi
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == aot-reprobe-* ]]; then
        size=${HARMOSAIL_DECODER_EXPERIMENT##*-}
        if [[ $arm == candidate ]]; then select_slots+=("HARMOSAIL_REPROBE_$size=1" "HARMOSAIL_EXPECT_REPROBE=$size")
        else select_slots+=(HARMOSAIL_EXPECT_REPROBE=0); fi
    fi
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == retry-after-step ]]; then
        if [[ $arm == candidate ]]; then select_slots+=(HARMOSAIL_RETRY_AFTER_STEP=1 HARMOSAIL_EXPECT_RETRY_AFTER_STEP=1)
        else select_slots+=(HARMOSAIL_EXPECT_RETRY_AFTER_STEP=0); fi
    fi
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == loop-quantum ]]; then
        if [[ $arm == candidate ]]; then
            select_slots+=(HARMOSAIL_RESUME_BUDGET_LOOP=1 HARMOSAIL_WIDE_AOT=self-loop HARMOSAIL_EXPECT_LOOP_QUANTUM=1 HARMOSAIL_EXPECT_RESUME_LOOP=1)
        else
            select_slots+=(HARMOSAIL_EXPECT_LOOP_QUANTUM=0 HARMOSAIL_EXPECT_RESUME_LOOP=0)
        fi
    fi
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == resume-loops ]]; then
        if [[ $arm == candidate ]]; then select_slots+=(HARMOSAIL_RESUME_BUDGET_LOOP=1 HARMOSAIL_EXPECT_RESUME_LOOP=1)
        else select_slots+=(HARMOSAIL_EXPECT_RESUME_LOOP=0); fi
    fi
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == adaptive-quantum ]]; then
        if [[ $arm == candidate ]]; then select_slots+=(HARMOSAIL_WIDE_AOT=continuation HARMOSAIL_EXPECT_AOT_BUDGET=2048 HARMOSAIL_EXPECT_CONTINUATION=1)
        else select_slots+=(HARMOSAIL_EXPECT_AOT_BUDGET=512 HARMOSAIL_EXPECT_CONTINUATION=0); fi
    fi
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == aot-quantum ]]; then
        if [[ $arm == candidate ]]; then select_slots+=(HARMOSAIL_WIDE_AOT=1 HARMOSAIL_EXPECT_AOT_BUDGET=2048)
        else select_slots+=(HARMOSAIL_EXPECT_AOT_BUDGET=512); fi
    fi
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == nvm-backing && $arm == reference ]]; then
        select_slots+=(HARMOSAIL_TEST_BOOT_OPTION=writable-node)
    fi
    runtime=${HARMOSAIL_CLI_RUNTIME:-default}
    if [[ $runtime == single-cpu ]]; then
        if [[ $arm == candidate ]]; then option=single-cpu; else option=two-cpus; fi
        select_slots+=(HARMOSAIL_TEST_BOOT_OPTION="$option")
    elif [[ $runtime != default && $arm == candidate ]]; then
        select_slots+=(HARMOSAIL_TEST_BOOT_OPTION="$runtime")
    fi
    if [[ ${HARMOSAIL_COMPARE_RESOLUTION:-0} == 1 ]]; then
        if [[ $arm == candidate ]]; then
            select_slots+=(HARMOSAIL_RESOLVE_TARGETS=1 HARMOSAIL_EXPECT_RESOLUTION=1)
        else
            select_slots+=(HARMOSAIL_EXPECT_RESOLUTION=0)
        fi
    fi
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == cxx-aot ]]; then
        if [[ $arm == candidate ]]; then cxx=1; else cxx=0; fi
        select_slots+=(HARMOSAIL_EXPECT_CXX="$cxx")
    fi
    if [[ ${HARMOSAIL_COMPARE_SHA512:-0} == 1 ]]; then
        if [[ $arm == candidate ]]; then sha=1; else sha=0; fi
        select_slots+=(HARMOSAIL_EXPECT_SHA512="$sha")
    fi
    if [[ ${HARMOSAIL_COMPARE_HINTS:-0} == 1 ]]; then
        if [[ $arm == candidate ]]; then hints=1; else hints=0; fi
        select_slots+=(HARMOSAIL_EXPECT_HINTS="$hints")
    fi
    if [[ ${HARMOSAIL_COMPARE_WINDOW:-0} != 0 ]]; then
        window=256
        if [[ $arm == candidate ]]; then window=$HARMOSAIL_COMPARE_WINDOW; fi
        select_slots+=(HARMOSAIL_EXPECT_WINDOW="$window")
    fi
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} != shipping-* ]]; then select_slots+=(HARMOSAIL_EXPECT_VERDICTS="$slots"); fi
    ( cd "$dir" && env -u HARMOSAIL_SHORT_STEP_BACKOFF -u HARMOSAIL_EXPECT_VERDICTS -u HARMOSAIL_REPROBE_128 -u HARMOSAIL_REPROBE_2048 -u HARMOSAIL_RETRY_AFTER_STEP -u HARMOSAIL_RESUME_BUDGET_LOOP -u HARMOSAIL_SKIP_STATIC_STEP -u HARMOSAIL_WIDE_AOT -u HARMOSAIL_WARM_UNSEALED -u HARMOSAIL_GUEST_LSE -u HARMOSAIL_RESOLVE_TARGETS -u HARMOSAIL_EARLY_BLOCKS -u HARMOSAIL_LARGE_VERDICTS -u HARMOSAIL_PHASE_PROFILE \
        "${profile[@]}" "${select_slots[@]}" HARMOSAIL_AOT_LEGACY_BACKOFF=1 \
        HARMOSAIL_DATA_DIR="$dir" \
        HARMOSAIL_TEST_STARTER="$disk" HARMOSAIL_TEST_MAX_RAM=1 LD_LIBRARY_PATH="$engine:$work/engine:$build" \
        timeout 420 "${recorder[@]}" "$build/run-full" "$engine/libharmosail_linux.so" </dev/null > serial 2>&1
    ) || {
        status=$?
        echo "$study trial=$trial arm=$arm exited with status $status" >&2
        tail -40 "$dir/serial"
        for core in "$work"/core.*; do
            [[ -f "$core" ]] || continue
            gdb -nx -batch -iex 'set auto-load off' -ex 'thread apply all bt 12' "$build/run-full" "$core" || true
            rm -f -- "$core"
        done
        exit "$status"
    }
    tr -d '\r' < "$dir/serial" > "$dir/clean"
    if [[ ${HARMOSAIL_COMPARE_LSE:-0} == 1 ]]; then
        if [[ $arm == candidate ]]; then
            grep -Fx 'HS_LSE_CAP 1' "$dir/clean"
            grep -Fx 'HS_LSE_RESULT 32768 pair-cas-ok' "$dir/clean"
        else
            grep -Fx 'HS_LSE_CAP 0' "$dir/clean"
        fi
    fi
    if [[ $runtime != default ]]; then
        expected=default
        online=0-1
        if [[ $arm == candidate ]]; then
            if [[ $runtime == single-cpu ]]; then online=0; else expected=$runtime; fi
        fi
        grep -Fx "HS_CLI_CONFIG $expected $online" "$dir/clean"
    fi
    python3 - "$dir/clean" "$trial" "$variant" "$study" <<'PY' | tee -a "$work/verdict-times"
from pathlib import Path
import os, re, sys
log = Path(sys.argv[1]).read_text()
assert re.search(r"^HS_FINISHED$", log, re.M)
pid = re.search(r"^HS_NODE_PID (\d+)$", log, re.M)[1]
expect_progress = not (os.getenv("HARMOSAIL_COMPARE_PURE") == "1" and sys.argv[3] == "candidate")
nvm_study = os.getenv("HARMOSAIL_DECODER_EXPERIMENT")
if nvm_study in ("shipping-direct-pages", "shipping-stack-pairs", "shipping-load-chains",
                 "shipping-address-pair", "shipping-offset-pair", "shipping-hot-calls",
                 "shipping-immutable-groups","shipping-fetch-victim", "shipping-pc-sets", "shipping-lazy-state", "shipping-entry-cache",
                 "shipping-known-binding", "shipping-two-workers", "shipping-semispace", "shipping-aa", "shipping-zero-branch", "shipping-readahead", "shipping-writeback", "shipping-cli-libraries",
                 "shipping-tier1", "shipping-tier2", "shipping-writeback-tier1", "shipping-writeback-tier2"):
    install, help_ticks, hz = map(int, re.search(r"^HS_CLI_CPU (\d+) (\d+) (\d+)$", log, re.M).groups())
    assert min(install, help_ticks, hz) > 0
    print(f"CLI_CPU trial={sys.argv[2]} engine={sys.argv[3]} install={install/hz:.2f} help={help_ticks/hz:.2f}")
if nvm_study in ("shipping-tier1", "shipping-tier2", "shipping-writeback-tier1", "shipping-writeback-tier2"):
    tiers = re.findall(r"^HS_V8_TIER ([12])$", log, re.M)
    assert tiers == ([nvm_study[-1]] if sys.argv[3] == "candidate" else [])
if nvm_study in ("shipping-readahead", "shipping-writeback", "shipping-tier1", "shipping-tier2",
                 "shipping-writeback-tier1", "shipping-writeback-tier2"):
    mode, original, actual = re.search(r"^HS_DISK_CONFIG (sync|async) (\d+) (\d+)$", log, re.M).groups()
    candidate = sys.argv[3] == "candidate"
    assert (mode == "async") == (candidate and nvm_study.startswith("shipping-writeback"))
    assert (original != actual) == (candidate and nvm_study == "shipping-readahead")
    first, installed, flushed = map(float, re.search(r"^HS_INSTALL_FLUSH ([\d.]+) ([\d.]+) ([\d.]+)$", log, re.M).groups())
    assert first < installed <= flushed
    print(f"DISK trial={sys.argv[2]} engine={sys.argv[3]} mode={mode} read_ahead_kib={actual} through_syncfs={flushed-first:.2f}")
if nvm_study in ("nvm-backing", "nvm-signed"):
    expect_progress = sys.argv[3] == "candidate"
    label = "lower" if expect_progress or nvm_study == "nvm-signed" else "upper"
    assert re.search(rf"^HS_NODE_BACKING {label}$", log, re.M)
progress = sum(map(int, re.findall(rf"^{pid} \d+ (\d+)$", log, re.M)))
assert (progress > 0) == expect_progress, (pid, progress, expect_progress)
if nvm_study in ("nvm-backing", "nvm-signed"):
    print(f"NVM_BACKING {label} entries={progress}")
a,b,c,d = map(float, re.search(r"^HS_AOT_NPM ([\d.]+) ([\d.]+) ([\d.]+) ([\d.]+)$",log,re.M).groups())
assert a < b <= c < d
kind = "profile" if int(sys.argv[2]) <= 2 else "timing"
key = "slots" if sys.argv[4] == "VERDICT" else "engine"
if os.getenv("HARMOSAIL_VERIFY_CLI_MIX") == "1":
    aa, bb, cc, dd = map(float, re.search(r"^HS_CLI_MIX ([\d.]+) ([\d.]+) ([\d.]+) ([\d.]+)$", log, re.M).groups())
    assert aa < bb < cc < dd
    print(f"CLI_MIX {kind} trial={sys.argv[2]} engine={sys.argv[3]} warm_install={bb-aa:.2f} warm_help={cc-bb:.2f} python={dd-cc:.2f}")
print(f"{sys.argv[4]} {kind} trial={sys.argv[2]} {key}={sys.argv[3]} install={b-a:.2f} help={d-c:.2f}")
PY
    if (( trial <= 2 )); then
        for phase in install help; do
            grep -E "^HS_HASHES $phase\.cpu [0-9]+$" "$dir/clean" || {
                tail -70 "$dir/clean"
                echo "Missing $phase hash snapshot" >&2
                exit 1
            }
            if [[ $trial == 1 && $study == DECODER && ${HARMOSAIL_DIAGNOSE_FUSION:-0} == 1 ]]; then
                awk -v phase="$phase.cpu" '$1 == "HS_FUSION" && $2 == phase && $3 >= $4 && $4 >= $5 && $4 > 0 {print; ok=1} END {exit !ok}' "$dir/clean"
            fi
            if [[ $study == DECODER ]]; then
                report_phase "$dir" "$phase" "$trial" "$source_file"
            else
                report_phase "$dir" "$phase" "$trial"
            fi
        done
    fi
    # The writeback check reboots this exact candidate disk after the last
    # timing trial. All other large scratch disks can be released now.
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} != shipping-writeback* || $trial != 4 ]]; then
        find "$dir" -maxdepth 1 -type f ! -name clean -delete
    fi
done

if [[ -n ${GITHUB_STEP_SUMMARY:-} ]]; then
    python3 "$(dirname "$0")/verdict-report.py" "$work/verdict-times" "$study" >> "$GITHUB_STEP_SUMMARY"
fi
