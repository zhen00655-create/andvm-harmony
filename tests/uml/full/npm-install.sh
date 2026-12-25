#!/usr/bin/env bash
# Compare two engine DSOs with the same kernel, Node binary and offline package cache.
# Run on an ARM64 Linux machine with busybox-static, e2fsprogs and util-linux.
set -euo pipefail
build=$(realpath "${1:?pass the UML build directory}")
baseline=$(realpath "${2:?pass the reference engine source checkout}")
repo=$(cd "$(dirname "$0")/../../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
cd "$work"
root=$work/root
mkdir -p "$root"/{bin,sbin,opt,root,tmp,proc,sys,dev,run,etc}
curl --fail --location --retry 3 https://nodejs.org/dist/v26.13.1/node-v26.13.1-linux-arm64.tar.xz -o node.tar.xz
echo '89e1853138db51e8b82d3e98ba9c0d3f2956a28e5e55ea1b7e12d25aae92d5dd  node.tar.xz' | sha256sum -c -
tar -xJf node.tar.xz -C "$root/opt"
mv "$root"/opt/node-v26.13.1-linux-arm64 "$root/opt/node"
cp /bin/busybox "$root/bin/"
for tool in sh env mkdir poweroff sync grep rm head mount; do ln -s busybox "$root/bin/$tool"; done
mkdir -p "$root/usr/bin"
ln -s /bin/busybox "$root/usr/bin/env"
# Copy the exact dynamic runtime resolved on this ARM64 runner, including the ELF loader.
ldd "$root/opt/node/bin/node" > node-libraries
while read -r path; do cp -L --parents "$path" "$root"; done < <(awk '{for(i=1;i<=NF;i++)if($i ~ /^\//)print $i}' node-libraries)
export PATH="$root/opt/node/bin:$PATH"
npm_config_cache="$root/root/.npm" npm install --global --ignore-scripts --prefix "$work/seed" --no-audit --no-fund nrm@2.1.0 >/dev/null
if [[ ${HARMOSAIL_CPU_PROFILE:-0} == 1 ]]; then
    # Synthetic fixture only. Each original Node executable records its own
    # executable ELF mapping, so ASLR can remain on for this diagnostic.
    cat > "$root/opt/profile-maps.cjs" <<'NODE'
const fs = require('node:fs');
const maps = fs.readFileSync('/proc/self/maps', 'utf8').split('\n');
const text = maps.filter(line => line.includes('r-x') && line.endsWith('/opt/node/bin/node'));
fs.appendFileSync('/root/node-pc-maps', text.join('\n') + '\n');
NODE
fi
cat > "$root/sbin/init" <<'GUEST'
#!/bin/sh
mount -t proc proc /proc || exit 1
mount -t sysfs sysfs /sys || exit 1
export PATH=/opt/node/bin:/bin:/sbin HOME=/root npm_config_offline=true npm_config_update_notifier=false
[ ! -f /opt/profile-maps.cjs ] || export NODE_OPTIONS="--require=/opt/profile-maps.cjs"
run_bench() {
    node -p '"guest Node " + process.version + " " + process.arch' || return 1
    for round in 1 2; do
        prefix="/root/install-$round"
        read -r start _ < /proc/uptime || return 1
        npm install --offline --global --prefix "$prefix" nrm@2.1.0 > "/tmp/npm-$round.log" 2>&1 || { /bin/busybox tail "/tmp/npm-$round.log"; return 1; }
        read -r end _ < /proc/uptime || return 1
        "$prefix/bin/nrm" -h > /tmp/nrm-help || return 1
        grep -q -- '--help' /tmp/nrm-help || return 1
        read -r help_end _ < /proc/uptime || return 1
        grep -q 'added 31 packages' "/tmp/npm-$round.log" || return 1
        echo "HARMOSAIL_NPM_SAMPLE $round $start $end $help_end" >> /root/npm-times.txt || return 1
    done
    echo HARMOSAIL_NPM_OK
}
run_bench
sync
poweroff -f
GUEST
chmod +x "$root/sbin/init"
if [[ ${HARMOSAIL_PAIR_DECODER:-0} == 1 ]]; then
    bash "$repo/tests/uml/full/reference-decoder.sh" "$build/artifact/full/sdk" "$build" "$baseline" "$work"
else
    cp -a --reflink=auto "$build/artifact/full/sdk" reference-sdk
    rm -rf reference-sdk/blocks
    cp "$repo/el0-source/src/core/decode.c" reference-sdk/el0/core/
    cp "$baseline/kernel/uml/full/port/carrier.c" reference-sdk/src/arch/um/os-Harmony/
    cp "$repo"/el0-source/src/{predecode.c,predecode.h} reference-sdk/el0/
    patch --quiet -p1 -d reference-sdk/el0 -i "$baseline/kernel/uml/full/el0/predecode.patch"
    cp "$baseline/kernel/uml/full/el0/"{execute.c,dispatch.h,native_sha.h} reference-sdk/el0/
    mkdir reference
    python3 "$repo/scripts/link-uml-target.py" "$work/reference-sdk" "$work/reference/libharmosail_linux.so"
fi
# One immutable fixture is cloned for each engine, including identical dependency metadata.
truncate -s 1G fixture.img
printf 'label: gpt\nstart=2048, size=2000000, type=0FC63DAF-8483-4772-8E79-3D69D8477DE4\n' | sfdisk fixture.img >/dev/null
mkfs.ext4 -q -F -b 4096 -E offset=1048576 -d "$root" fixture.img 250000
# Reverse the order in a second pair to distinguish small changes from
# variation between the first and last boot on the same hosted ARM runner.
variants=(reference candidate)
if [[ ${HARMOSAIL_BALANCED_BENCH:-0} == 1 ]]; then
    variants+=(candidate reference)
    python3 - "$root" "$work" <<'PYTHON'
import os, subprocess, sys, time
from pathlib import Path
root, work = map(Path, sys.argv[1:])
prefix, home = work / 'native-prefix', work / 'native-home'
home.mkdir()
env = dict(os.environ, HOME=str(home), npm_config_cache=str(root / 'root/.npm'),
           npm_config_update_notifier='false')
started = time.monotonic()
installed = subprocess.check_output(['npm', 'install', '--offline', '--global', '--prefix',
                                      str(prefix), 'nrm@2.1.0'], env=env, text=True)
end = time.monotonic()
assert 'added 31 packages' in installed
assert '--help' in subprocess.check_output([prefix / 'bin/nrm', '-h'], env=env, text=True)
print(f'Native ARM64 runner control: npm {end - started:.3f}s, nrm {time.monotonic() - end:.3f}s')
PYTHON
fi
trial=0
for variant in "${variants[@]}"; do
    ((trial+=1))
    dir="$work/$trial-$variant-disk"; mkdir "$dir"
    cp --reflink=auto --sparse=always fixture.img "$dir/harmosail-vm-bench.img"
    lib="$build/libharmosail_linux.so"
    [[ $variant == reference ]] && lib="$work/reference/libharmosail_linux.so"
    # A crash in the disposable test guest must fail even after its success
    # marker. Collect native stack symbols, without publishing core files.
    if [[ -n ${RUNNER_TEMP:-} && -x /usr/bin/gdb ]]; then
        ulimit -c unlimited
        sudo sysctl -q -w "kernel.core_pattern=$work/core.%p"
    fi
    rc=0
    profile=()
    if [[ $variant == candidate && ${HARMOSAIL_CPU_PROFILE:-0} == 1 ]]; then
        profile=(env "CPUPROFILE=$work/candidate.cpu" LD_PRELOAD=libprofiler.so.0)
    fi
    HARMOSAIL_DATA_DIR="$dir" HARMOSAIL_TEST_STARTER=harmosail-vm-bench.img HARMOSAIL_TEST_MAX_RAM=1 \
        LD_LIBRARY_PATH="$(dirname "$lib"):$build" timeout 12m "${profile[@]}" "$build/run-full" "$lib" </dev/null > "$variant.log" 2>&1 || rc=$?
    if [[ -s "$work/candidate.cpu" && $variant == candidate ]]; then
        grep 'BLOCK PROFILE' "$variant.log" | tail -6 || true
        google-pprof --text --nodecount=30 "$build/run-full" "$work/candidate.cpu" || true
    fi
    tr -d '\r' < "$variant.log" > "$variant.txt"
    if ((rc != 0)); then
        echo "$variant runner exited with status $rc"
        for core in "$work"/core.*; do
            [[ -f "$core" ]] || continue
            gdb -nx -batch -ex 'set auto-load off' -ex 'thread apply all bt 12' "$build/run-full" "$core" || true
        done
    fi
    if ((rc != 0)) || ! grep -qx HARMOSAIL_NPM_OK "$variant.txt"; then tail -40 "$variant.txt"; exit 1; fi
    echo "$variant, boot $trial"
    # Serial progress and terminal control bytes can share a line with an echo.
    # Read the guest's synced measurement file from its disposable GPT image.
    dd if="$dir/harmosail-vm-bench.img" of="$work/times.ext4" bs=1M skip=1 conv=sparse status=none
    debugfs -R 'cat /root/npm-times.txt' "$work/times.ext4" > "$variant.times"
    if [[ $variant == candidate && ${HARMOSAIL_CPU_PROFILE:-0} == 1 ]]; then
        grep -E '^HARMOSAIL_EXECUTION legacy_slots=[0-9]+ signed_retired=[0-9]+ loop_handoffs=[0-9]+$' "$variant.txt"
        debugfs -R 'cat /root/node-pc-maps' "$work/times.ext4" > "$work/node.maps"
        python3 "$repo/tests/uml/full/node-pcs.py" "$root/opt/node/bin/node" "$work/node.maps" "$variant.txt"
    fi
    cat "$variant.times"
    python3 - "$variant.times" "$variant" "$trial" <<'PYTHON'
import re
import sys
from decimal import Decimal
from pathlib import Path
lines = Path(sys.argv[1]).read_text(errors="replace").splitlines()
samples = [m.groups() for line in lines if (m := re.fullmatch(
    r"HARMOSAIL_NPM_SAMPLE ([12]) ([\d.]+) ([\d.]+) ([\d.]+)", line))]
if [s[0] for s in samples] != ["1", "2"]:
    raise SystemExit("Guest did not report both timed installs")
for run, start, end, ready in samples:
    install, help_time = Decimal(end) - Decimal(start), Decimal(ready) - Decimal(end)
    assert install > 0 and help_time > 0
    print(f"round={run} npm_install_s={install} nrm_help_s={help_time}")
    with Path("measurements.tsv").open("a") as out:
        print(sys.argv[2], sys.argv[3], run, install, help_time, sep="\t", file=out)
PYTHON
done
if [[ -n ${GITHUB_STEP_SUMMARY:-} ]]; then
    python3 "$repo/tests/uml/full/npm-report.py" measurements.tsv >> "$GITHUB_STEP_SUMMARY"
fi
