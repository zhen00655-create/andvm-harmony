#!/usr/bin/env bash
# A Linux system profiler samples the synthetic ARM64 guest process from
# outside. No sampling signal or stack unwinder runs on a UML task stack.
set -euo pipefail
prepare_perf() {
    perf=$(command -v perf || true)
    if [[ -z $perf ]] || ! "$perf" version >/dev/null 2>&1; then
        sudo apt-get install -y "linux-tools-$(uname -r)" || sudo apt-get install -y linux-tools-generic
        perf=$(find /usr/lib/linux-tools -type f -name perf | sort -V | tail -1)
    fi
    test -x "$perf"
    if ! "$perf" stat -e cpu-clock:u -- true >/dev/null 2>&1; then
        sudo sysctl -q -w kernel.perf_event_paranoid=2
        "$perf" stat -e cpu-clock:u -- true
    fi
}

report_phase() {
    local dir=$1 phase=$2 trial=$3 source_file=${4:-} range
    range=$(awk -v phase="$phase.cpu" '$1=="HS_PROFILE_TIME" && $2==phase && $3<$4 {print $3 "," $4}' "$dir/clean")
    test -n "$range"
    "$perf" report -i "$dir/samples" --stdio --time "$range" --no-children --show-nr-samples \
        --column-widths 10,10,64 --sort symbol --percent-limit 0.5 > "$dir/$phase.report"
    grep -w pd_run "$dir/$phase.report"
    echo "Flat CPU samples: boot $trial, $phase, monotonic $range"
    head -45 "$dir/$phase.report"
    "$perf" report -i "$dir/samples" --stdio --time "$range" --no-children --show-nr-samples \
        --sort dso --percent-limit 0.25 --column-widths 10,10,40 > "$dir/$phase.images"
    echo "Host CPU samples by ELF for $phase"
    head -35 "$dir/$phase.images"
    if [[ -n $source_file ]]; then
        "$perf" report -i "$dir/samples" --stdio --no-children --time "$range" --show-nr-samples \
            --sort symbol,srcline --field-separator '|' --percent-limit 0 > "$dir/$phase.locations"
        # Convert perf rows into the count / symbol / file:line columns used
        # by the source-label classifier, preserving unresolvable samples.
        awk -F'|' '$2 ~ /^[[:space:]]*[0-9]+[[:space:]]*$/ {print $2, $3, $4}' \
            "$dir/$phase.locations" > "$dir/$phase.lines"
        python3 "$(dirname "${BASH_SOURCE[0]}")/decoder-samples.py" "$dir/$phase.lines" "$source_file"
    fi
}

if [[ ${BASH_SOURCE[0]} != "$0" ]]; then return 0; fi
work=$1 build=$2 disk=$3
prepare_perf
for trial in 1 2; do
    dir="$work/flat-$trial"
    mkdir "$dir"
    cp --reflink=auto "$work/volume/$disk" "$dir/$disk"
    engine="$work/engine"
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-direct-profile && $trial == 1 ]]; then engine="$work/reference"; fi
    env HARMOSAIL_PHASE_PROFILE=1 HARMOSAIL_COUNTERS_ONLY=1 HARMOSAIL_PROFILE_CLOCK=1 \
        HARMOSAIL_AOT_LEGACY_BACKOFF=1 HARMOSAIL_DATA_DIR="$dir" HARMOSAIL_TEST_STARTER="$disk" \
        HARMOSAIL_TEST_MAX_RAM=1 LD_LIBRARY_PATH="$engine:$build" \
        timeout 420 "$perf" record --clockid CLOCK_MONOTONIC -F 99 -e cpu-clock:u -o "$dir/samples" \
        -- "$build/run-full" "$engine/libharmosail_linux.so" </dev/null >"$dir/serial" 2>&1 || {
            tail -35 "$dir/serial"; exit 1;
        }
    tr -d '\r' < "$dir/serial" > "$dir/clean"
    grep -qx HS_FINISHED "$dir/clean"
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-direct-profile ]]; then
        awk '$1=="HS_INTERPRETER_WORK" && $3>0 && $4>0 {print; seen[$2]++}
             END {exit !(seen["install.cpu"]==1 && seen["help.cpu"]==1)}' "$dir/clean"
    fi
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-direct-profile && $trial == 2 ]]; then
        awk '$1=="HS_DIRECT_GATE" && ($2=="install.cpu" || $2=="help.cpu") && $3 >= $4 && $4 > 0 {print; seen[$2]++}
             END {exit !(seen["install.cpu"]==1 && seen["help.cpu"]==1)}' "$dir/clean"
    fi
    for phase in install help; do
        report_phase "$dir" "$phase" "$trial"
    done
done
