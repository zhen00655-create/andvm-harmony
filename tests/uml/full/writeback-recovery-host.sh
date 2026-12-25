#!/usr/bin/env bash
# Simulate termination of the hosting application, with the Linux host still powered.
set -euo pipefail
work=$1 build=$2 disk=$3
export HARMOSAIL_DATA_DIR="$work/volume" HARMOSAIL_TEST_STARTER="$disk" HARMOSAIL_TEST_MAX_RAM=1
export LD_LIBRARY_PATH="$work/engine:$build"
cmd=("$build/run-full" "$work/engine/libharmosail_linux.so")
clean_boot() {
    timeout 420 "${cmd[@]}" </dev/null > "$work/recovery.log" 2>&1 || { tail -35 "$work/recovery.log"; return 1; }
    tr -d '\r' < "$work/recovery.log" > "$work/recovery.clean"
    grep -Fx HS_FINISHED "$work/recovery.clean"
    grep -Ex "$1" "$work/recovery.clean" || { tail -35 "$work/recovery.clean"; return 1; }
}
clean_boot HS_POLICY_SEEDED
"${cmd[@]}" </dev/null > "$work/interrupted.log" 2>&1 &
pid=$!
trap 'kill -KILL "$pid" 2>/dev/null || true' EXIT
for ((i=0; i<420; ++i)); do
    if grep -q '^HS_KILL_AFTER_SYNCFS' "$work/interrupted.log"; then break; fi
    kill -0 "$pid" || { tail -35 "$work/interrupted.log"; exit 1; }
    sleep 1
done
grep -q '^HS_KILL_AFTER_SYNCFS' "$work/interrupted.log" || { tail -35 "$work/interrupted.log"; exit 1; }
kill -KILL "$pid"
status=0
wait "$pid" || status=$?
trap - EXIT
[[ $status == 137 ]]
echo 'Host terminated after guest syncfs returned'
clean_boot 'HS_CHECKED_FILES async [0-9]+'
clean_boot 'HS_CHECKED_FILES sync [0-9]+'
