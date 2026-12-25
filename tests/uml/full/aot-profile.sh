#!/bin/bash
# Run inside the Debian guest. Record one workload with the optional profiler
# active. Run it again with profiling off to obtain the comparison wall time.
set -euo pipefail
if (( $# == 0 )); then
    echo 'usage: aot-profile.sh COMMAND [ARG ...]' >&2
    exit 2
fi
ctl=/sys/module/aot_stats/parameters/profile
stats=/proc/harmosail_aot_profile
[[ -r "$stats" ]] || { echo 'The running kernel does not expose AOT profiling.' >&2; exit 1; }
work=$(mktemp -d)
previous=$(sudo -n cat "$ctl")
restore() {
    printf '%s\n' "$previous" | sudo -n tee "$ctl" >/dev/null
    rm -rf -- "$work"
}
trap restore EXIT
trap 'exit 1' HUP INT TERM
printf 'Y\n' | sudo -n tee "$ctl" >/dev/null
cat "$stats" > "$work/before"
printf 'Measuring'
printf ' %q' "$@"
printf '\n'
status=0
"$@" || status=$?
cat "$stats" > "$work/after"
# Only consume the snapshots after the measured process returned. The output
# labels are fixed by the kernel, independent of shell history or command line.
awk '
FNR == NR {
    for (i=2; i<=NF; i++) before[$1,i]=$i
    next
}
$1 == "workload" { print; next }
{
    printf "%s", $1
    for (i=2; i<=NF; i++) printf " %.0f", $i-before[$1,i]
    printf "\n"
}
' "$work/before" "$work/after"
exit "$status"
