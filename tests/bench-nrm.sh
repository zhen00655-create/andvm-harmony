#!/bin/bash
# Run inside the guest with the nvm installation under test on PATH.
# Set npm_config_offline=true to measure installation from a seeded cache.
set -eu
work=$(mktemp -d "${HOME}/.harmosail-nrm.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
trap 'exit 1' HUP INT TERM
mkdir "$work/home"
node --version
npm --version
# Repeat both operations with the same registry and cache but a new ext4
# destination and empty nrm home per round, as on the Pura X Max.
if [[ ${1:-} == --offline-reinstall ]]; then
    registry=${npm_config_registry:-$(npm config get registry)}
    for pass in 1 2 3; do
        prefix="$work/prefix-$pass"
        home="$work/home-$pass"
        mkdir "$home"
        TIMEFORMAT="round=$pass install wall=%3R user=%3U sys=%3S"
        time npm install --global --offline --registry "$registry" --prefix "$prefix" nrm@2.1.0 > "$work/install" 2>&1
        grep -E 'added 31 packages' "$work/install"
        TIMEFORMAT="round=$pass help wall=%3R user=%3U sys=%3S"
        time PATH="$prefix/bin:$PATH" HOME="$home" nrm -h > "$work/help-$pass"
        grep -q -- '--help' "$work/help-$pass"
    done
    exit 0
fi
TIMEFORMAT='nrm install: %3R s elapsed, %3U s user, %3S s system'
time npm install --global --prefix "$work/prefix" nrm@2.1.0
for pass in 1 2 3; do
    TIMEFORMAT="nrm -h, run $pass: %3R s elapsed, %3U s user, %3S s system"
    time HOME="$work/home" "$work/prefix/bin/nrm" -h > "$work/help-$pass"
    grep -q -- '--help' "$work/help-$pass"
    cmp "$work/help-1" "$work/help-$pass"
done
