#!/bin/bash
# Run in a Debian guest with nrm@2.1.0 and its dependencies already cached.
set -euo pipefail
registry=$(npm cache ls nrm | sed -nE 's|.*(https://[^/]+)/nrm/-/nrm-2.1.0.tgz.*|\1|p' | head -1)
test -n "$registry" || { echo 'The installed npm cache has no nrm@2.1.0 tarball.' >&2; exit 1; }
work=$(mktemp -d "$HOME/.hs-blocks.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
mkdir "$work/home"
profile=()
case ${1:-} in
    '') ;;
    --profile) profile=(bash "$(dirname "$0")/aot-profile.sh") ;;
    *) echo 'usage: npm-install-and-help.sh [--profile]' >&2; exit 2 ;;
esac
TIMEFORMAT='install wall=%3R user=%3U sys=%3S'
time "${profile[@]}" npm install --global --offline --registry "$registry" --prefix "$work/prefix" nrm@2.1.0 > "$work/install-log" 2>&1
grep -E 'added 31 packages' "$work/install-log"
export PATH="$work/prefix/bin:$PATH"
test "$(command -v nrm)" = "$work/prefix/bin/nrm"
TIMEFORMAT='help wall=%3R user=%3U sys=%3S'
time HOME="$work/home" "${profile[@]}" nrm -h > "$work/help-log" 2>&1
grep -q -- '--help' "$work/help-log"
echo original-nrm-ok
if (( ${#profile[@]} )); then
    for stage in install help; do
        awk -v stage="$stage" '$1 == "node" || $1 == "workload" {print stage, $0}' "$work/$stage-log"
    done
fi
