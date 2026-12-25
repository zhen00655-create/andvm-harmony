#!/bin/dash
set -eu
echo N > /sys/module/aot_stats/parameters/profile
sealed=/usr/local/lib/harmosail/execution-probe
copy=/.uml-state/execution-probe
cp "$sealed" "$copy"
chmod 755 "$copy"
cmp "$sealed" "$copy"
for image in sealed copy copy sealed; do
    if test "$image" = sealed; then path=$sealed; else path=$copy; fi
    "$path" > /tmp/probe-result
    read -r tag pid digest cursor arithmetic loads calls < /tmp/probe-result
    test "$tag" = HS_PROBE
    entries=$(awk -v pid="$pid" '$1==pid {n+=$3} END {print n+0}' /proc/harmosail_aot)
    echo "HS_TIER $image $digest $cursor $arithmetic $loads $calls $entries"
done
