#!/usr/bin/env bash
# Run against an empty private 1.6–2 GiB tmpfs. The ballast lives only there.
set -euo pipefail
runner=$1 library=$2 volume=$3 log=$4
mountpoint -q "$volume"
[[ "$(stat -f -c %T "$volume")" = tmpfs && "$volume" != /dev/shm ]]
[[ -z "$(ls -A "$volume")" ]]
read -r blocks size < <(stat -f -c '%b %S' "$volume")
(( blocks * size >= 1600 * 1048576 && blocks * size <= 2048 * 1048576 ))
work=$(mktemp -d "$volume/harmosail.XXXXXX")
pid=''
cleanup() {
    if [[ -n "$pid" ]]; then kill "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true; fi
    rm -rf -- "$work"
}
trap cleanup EXIT
mkdir "$work/disks"
mkfifo "$work/input"
exec 3<>"$work/input"
HARMOSAIL_TEST_SPACE_SUSPEND="$work/resume" HARMOSAIL_DATA_DIR="$work/disks" \
    "$runner" "$library" <"$work/input" >"$log" 2>&1 &
pid=$!
wait_log() {
    for ((i=0;i<600;i++)); do
        grep -Eq "$1" "$log" && return
        kill -0 "$pid" 2>/dev/null || break
        sleep .2
    done
    tail -c 1800 "$log" >&2
    return 1
}
wait_log 'Alpine Linux .* on aarch64'
token="space-$RANDOM-$RANDOM"
printf 'v=%s; echo "$v" >/data/check; echo shell-before=$$\n' "$token" >&3
wait_log '^shell-before=[0-9]+'
before=$(sed -nE 's/^shell-before=([0-9]+).*/\1/p' "$log" | tail -1)
lower_space() {
    local free size
    read -r free size < <(stat -f -c '%a %S' "$volume")
    fallocate -l "$((free * size - 1023 * 1048576))" "$work/ballast"
}
lower_space
wait_log 'Host observed low-space suspend and rejected wake'
rm "$work/ballast"
touch "$work/resume"
wait_log 'Host accepted storage resume'
printf 'echo shell-after=$$:$v:$(cat /data/check); dmesg | grep "PM: suspend" | tail -4\n' >&3
wait_log "^shell-after=$before:$token:$token"
wait_log 'PM: suspend exit'
grep -Fq 'PM: suspend entry (deep)' "$log"
rm "$work/resume"
wait_log 'Background deep sleep held across ordinary wake'
lower_space
touch "$work/resume"
wait_log 'Foreground retained low-space hold'
rm "$work/ballast" "$work/resume"
wait_log 'Host resumed after foreground storage recovery'
printf 'echo foreground-shell=$$:$v:$(cat /data/check)\n' >&3
wait_log "^foreground-shell=$before:$token:$token"
printf 'poweroff -f\n' >&3
for ((i=0;i<300;i++)); do kill -0 "$pid" 2>/dev/null || break; sleep .2; done
if kill -0 "$pid" 2>/dev/null; then exit 1; fi
wait "$pid"
pid=''
