#!/usr/bin/env bash
# Separate diagnostic boot after all timed triplets. No host addresses or
# guest contents are logged. Count completed successors by actual read path.
set -euo pipefail
work=$1 build=$2 disk=$3 sdk=$4
cat >> "$sdk/el0/predecode.c" <<'COUNTS'

#include <stdio.h>
void harmosail_observe_load_chain(unsigned path, unsigned dependent)
{
    static _Thread_local unsigned counts[2][2];
    if ((++counts[path][dependent] & 8191U) == 0)
        fprintf(stderr, "\nHS_LOAD_CHAIN %u %u\n", path, dependent);
}
COUNTS
printf '%s\n' '#define HARMOSAIL_OBSERVE_LOAD_CHAINS 1' >> "$sdk/el0/predecode.h"
python3 scripts/link-uml-target.py "$sdk" "$work/engine/libharmosail_linux.so" --reuse-devices
dir="$work/load-chain-counts"
mkdir "$dir"
cp --reflink=auto "$work/volume/$disk" "$dir/$disk"
HARMOSAIL_DATA_DIR="$dir" HARMOSAIL_TEST_STARTER="$disk" HARMOSAIL_TEST_MAX_RAM=1 \
    LD_LIBRARY_PATH="$work/engine:$build" timeout 420 "$build/run-full" "$work/engine/libharmosail_linux.so" \
    </dev/null > "$dir/serial" 2>&1
tr -d '\r' < "$dir/serial" > "$dir/clean"
grep -qx HS_FINISHED "$dir/clean"
awk '$1=="HS_PHASE_INSTALL" {p="install"} $1=="HS_PHASE_HELP" {p="help"} $1=="HS_PHASE_DONE" {p=""}
     p && $1=="HS_LOAD_CHAIN" {n[p,$2,$3]++; total[p]++}
     END {for (i=0;i<2;i++) {p=(i?"help":"install"); if (!total[p]) exit 1;
         for (path=0;path<2;path++) for (dep=0;dep<2;dep++)
             print "LOAD_CHAIN_CHUNKS",p,"reuse",path,"dependent",dep,"groups_of_8192",n[p,path,dep]+0}}' "$dir/clean"
