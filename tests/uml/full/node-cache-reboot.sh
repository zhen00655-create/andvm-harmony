#!/usr/bin/env bash
set -euo pipefail
work=$1 build=$2 disk=$3
for phase in first reopen; do
    log="$work/cache-$phase.log"
    HARMOSAIL_DATA_DIR="$work/volume" HARMOSAIL_TEST_STARTER="$disk" HARMOSAIL_TEST_MAX_RAM=1 \
        LD_LIBRARY_PATH="$work/engine:$build" timeout 540 "$build/run-full" "$work/engine/libharmosail_linux.so" \
        </dev/null > "$log" 2>&1 || { tail -50 "$log"; exit 1; }
    tr -d '\r' < "$log" > "$log.clean"
    grep -qx HS_FINISHED "$log.clean"
    if [[ $phase == reopen ]]; then grep -qx HS_PERSISTENT "$log.clean"; fi
    python3 - "$phase" "$log.clean" <<'PY'
import re, sys
from pathlib import Path
phase = sys.argv[1]
log = Path(sys.argv[2]).read_text()
rows = re.findall(rf"^HS_CACHE_TIME {phase} ([ab][12]) ([\d.]+) ([\d.]+) ([\d.]+) ([\d.]+)$", log, re.M)
assert [r[0] for r in rows] == ("a1 b1 b2 a2" if phase == "first" else "a2 b2 b1 a1").split()
for arm, *times in rows:
    a,b,c,d = map(float, times)
    assert a < b < c < d
    print(f"NODE_CACHE {phase} {arm} install={b-a:.2f} first_help={c-b:.2f} repeat_help={d-c:.2f}")
for line in re.findall(r"^HS_CACHE_TMP .*|^\d+\s+/root/cli-cache-bench/\S+/.cache/node$", log, re.M):
    print(line)
PY
done
