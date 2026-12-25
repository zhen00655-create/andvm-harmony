#!/usr/bin/env bash
# Boot the production UML ELF loader and page walker on a public, immutable
# Debian image. Both boots see the same EROFS file and persistent overlay.
set -euo pipefail
build=$(realpath "$1")
sdk="$build/artifact/full/sdk"
repo=$PWD
work=$(mktemp -d "$RUNNER_TEMP/aot-guest.XXXXXXXX")
root="$work/root"
volume="$work/volume"
disk=harmosail-vm-qualification.erofs
mkdir -p "$volume" "$work/engine"
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == execution-ceiling || ${HARMOSAIL_DECODER_EXPERIMENT:-} == *quantum-study ]]; then export HARMOSAIL_AOT_NPM=0; fi
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == kde-entry ]]; then export HARMOSAIL_AOT_NPM=0; fi
packages=python3
if [[ ${HARMOSAIL_AOT_NPM:-0} == 1 ]]; then packages+=,libstdc++6,libatomic1; fi
sudo debootstrap --arch=arm64 --variant=minbase --include="$packages" trixie "$root" https://deb.debian.org/debian >/dev/null
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == kde-entry ]]; then
    # This headless ELF-entry fixture only invokes --version. Use Debian's
    # signed package indexes and payloads without starting services or running
    # unrelated desktop post-install scripts inside the runner's chroot.
    apt_opts=(-o Acquire::Retries=2 -o Acquire::https::Timeout=30 -o Acquire::http::Timeout=30)
    sudo timeout 180 chroot "$root" apt-get "${apt_opts[@]}" update
    sudo timeout 600 chroot "$root" apt-get "${apt_opts[@]}" --download-only --no-install-recommends -y install plasma-workspace kwin-wayland xvfb x11-utils
    for deb in "$root"/var/cache/apt/archives/*.deb; do sudo dpkg-deb --extract "$deb" "$root"; done
    sudo chroot "$root" ldconfig
    sudo chroot "$root" apt-get clean
    sudo install -Dm755 tests/uml/full/kde-entry.sh "$root/usr/local/lib/harmosail/aot-npm"
    # Qt and its loader consult /proc/self/exe; this mount never enters the image.
    ( sudo mount -t proc -o ro,nosuid,nodev,noexec proc "$root/proc"
      trap 'sudo umount "$root/proc"' EXIT
      sudo timeout -k 5 60 chroot "$root" /usr/local/lib/harmosail/aot-npm native )
fi
sudo install -D /bin/busybox "$root/usr/local/lib/harmosail/busybox"
if [[ ${HARMOSAIL_AOT_NPM:-0} == 1 ]]; then
    curl -fsSL --retry 3 https://nodejs.org/dist/v26.13.1/node-v26.13.1-linux-arm64.tar.xz -o "$work/node.tar.xz"
    echo "89e1853138db51e8b82d3e98ba9c0d3f2956a28e5e55ea1b7e12d25aae92d5dd  $work/node.tar.xz" | sha256sum -c -
    sudo mkdir -p "$root/opt/node"
    sudo tar -xJf "$work/node.tar.xz" --strip-components=1 -C "$root/opt/node"
    sudo chroot "$root" /opt/node/bin/node -e "process.exit(process.version === 'v26.13.1' ? 0 : 1)"
    PATH="$root/opt/node/bin:$PATH" npm_config_cache="$work/seed-cache" "$root/opt/node/bin/npm" \
        install --global --ignore-scripts --no-audit --no-fund --prefix "$work/seed" nrm@2.1.0
    sudo cp -R "$work/seed-cache" "$root/var/cache/npm-bench"
    if [[ ${HARMOSAIL_VERIFY_CLI_MIX:-0} == 1 ]]; then
        sudo install -m 644 tests/uml/full/python-startup.py "$root/usr/local/lib/harmosail/python-startup.py"
    fi
    if [[ ${HARMOSAIL_AOT_EXIT_CENSUS:-0} == 1 ]]; then
        sudo touch "$root/usr/local/lib/harmosail/measure-aot-coverage"
    fi
    if [[ ${HARMOSAIL_COMPARE_LSE:-0} == 1 ]]; then
        clang -O2 -static -pthread -march=armv8.1-a+lse tests/uml/full/lse-threads.c -o "$work/lse-check"
        llvm-objdump -d --mattr=+lse "$work/lse-check" > "$work/lse-check.asm"
        grep -Em1 '[[:space:]]caspal[[:space:]]' "$work/lse-check.asm"
        "$work/lse-check" | grep -Fx 'HS_LSE_RESULT 32768 pair-cas-ok'
        sudo install -m755 "$work/lse-check" "$root/usr/local/lib/harmosail/lse-check"
    fi
    if [[ ${HARMOSAIL_CACHE_INSTALL_WORKER:-0} == 1 ]]; then
        sudo touch "$root/usr/local/lib/harmosail/npm-single-worker-test"
    fi
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == nvm-backing || ${HARMOSAIL_DECODER_EXPERIMENT:-} == nvm-signed ]]; then
        sudo mkdir -p "$root/root/.nvm/versions/node" "$root/usr/local/lib/harmosail"
        sudo mv "$root/opt/node" "$root/root/.nvm/versions/node/v26.13.1"
        sudo ln -s ../root/.nvm/versions/node/v26.13.1 "$root/opt/node"
        sudo touch "$root/usr/local/lib/harmosail/test-nvm-backing"
    fi
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-scanner-cpu ]]; then
        llvm-nm -S "$root/opt/node/bin/node" > "$work/node-symbols"
        read -r addr length _ < <(awk '$4=="_ZN2v88internal7Scanner4NextEv"' "$work/node-symbols")
        llvm-objdump -d --start-address="0x$addr" --stop-address="$((16#$addr + 16#$length))" \
            "$root/opt/node/bin/node" > "$work/scanner.asm"
        for spec in 288:SkipWhiteSpace 3c4:SkipWhiteSpace a58:ScanIdentifierOrKeywordInner \
                    da4:ScanIdentifierOrKeywordInner bb8:PerfectKeywordHash; do
            site=$(printf '%x' "$((16#$addr + 16#${spec%:*}))")
            grep -Eq "^[[:space:]]*0*${site}:.*[[:space:]]bl[[:space:]].*${spec#*:}" "$work/scanner.asm"
        done
        gcc -O2 -Werror -Wall -shared -fPIC -pthread -DSCAN_START="0x${addr}ULL" -DSCAN_SIZE="0x${length}U" \
            tests/uml/full/scanner-main-cpu.c -o "$work/scanner-main.so" -lrt
        sudo install -m644 "$work/scanner-main.so" "$root/usr/local/lib/harmosail/scanner-main.so"
    fi
    case ${HARMOSAIL_DECODER_EXPERIMENT:-} in
        shipping-writeback*|shipping-tier[12]|shipping-readahead)
            sudo touch "$root/usr/local/lib/harmosail/test-disk-policy" ;;
    esac
    cli_test=tests/uml/full/aot-npm-guest.sh
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-writeback-recovery ]]; then
        cli_test=tests/uml/full/writeback-recovery-guest.sh
    fi
    if [[ ${HARMOSAIL_NODE_CACHE_TEST:-0} == 1 ]]; then cli_test=tests/uml/full/node-cache-guest.sh; fi
    sudo install -m 755 "$cli_test" "$root/usr/local/lib/harmosail/aot-npm"
fi
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == execution-ceiling || ${HARMOSAIL_DECODER_EXPERIMENT:-} == *quantum-study ]]; then
    clang -O2 -static -Wl,-z,max-page-size=4096 tests/uml/full/execution-probe.c -o "$work/execution-probe"
    for n in 1 2 3 4 5; do "$work/execution-probe"; done > "$work/native-probe"
    sudo install -m755 "$work/execution-probe" "$root/usr/local/lib/harmosail/execution-probe"
    sudo install -m755 tests/uml/full/execution-probe-guest.sh "$root/usr/local/lib/harmosail/aot-npm"
fi
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == cxx-aot || ${HARMOSAIL_DECODER_EXPERIMENT:-} == aot-exit-census-cxx ]]; then
    clang++ -O2 tests/uml/full/cxx-runtime.cpp -o "$work/cxx-runtime"
    sudo install -m755 "$work/cxx-runtime" "$root/usr/local/lib/harmosail/cxx-runtime"
    sudo chroot "$root" /usr/local/lib/harmosail/cxx-runtime | grep -Fx 'HS_CXX_SMOKE alpha beta delta caught'
fi
# This is a newly created test root, with a serial acceptance init instead of
# a login manager. Keep it across both boots for an exact release-id match.
sudo install -d "$root/sbin"
sudo rm -f "$root/sbin/init"
sudo tee "$root/sbin/init" > /dev/null <<'GUEST'
#!/bin/dash
set -eu
mount -t proc proc /proc
mount -t sysfs sysfs /sys
echo Y > /sys/module/aot_stats/parameters/profile
if test -f /.uml-state/previous; then echo HS_PERSISTENT; fi
echo ready > /.uml-state/previous
python3 -I -c 'import hashlib,os; print("HS_DIGEST", hashlib.sha256(bytes(range(128))).hexdigest()); print("HS_PY_PID", os.getpid(), flush=True)'
cat /proc/harmosail_aot
cat /proc/harmosail_aot_profile
if test -x /usr/local/lib/harmosail/aot-npm; then /usr/local/lib/harmosail/aot-npm; fi
if test -x /usr/local/lib/harmosail/cxx-runtime; then
    smoke=$(/usr/local/lib/harmosail/cxx-runtime)
    echo "$smoke" | grep -Fx 'HS_CXX_SMOKE alpha beta delta caught'
fi
echo HS_FINISHED
sync
exec /usr/local/lib/harmosail/busybox poweroff -f
GUEST
sudo chmod 755 "$root/sbin/init"
if [[ ${HARMOSAIL_VERIFY_CLI_MIX:-0} == 1 ]]; then
    # Both machines consume identical Debian files. All native writes go into
    # a disposable copy, before booting any of the timed UML overlays.
    sudo cp -a --reflink=auto "$root" "$work/native-root"
    python3 tests/uml/full/native-debian-cli.py "$work/native-root"
fi
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-tier[12] || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-writeback-tier[12] || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-cli-libraries || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-direct-pages || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-immutable-groups || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-fetch-victim || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-pc-sets || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-lazy-state || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-entry-cache || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-zero-branch || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-known-binding || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-writeback || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-readahead || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-two-workers || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-semispace || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-aa || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-hot-calls || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-address-pair || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-offset-pair || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-stack-pairs || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-load-chains ]]; then
    sudo touch "$root/usr/local/lib/harmosail/measure-cli-cpu"
fi
sudo mkfs.erofs -zlz4 "$volume/$disk" "$root" > "$work/mkfs.log"
git -C upstream apply "$repo/third_party/kernarium/patches/aot-elf-view.patch"
# External perf samples the process on separate boots. Avoid the older
# per-kernel-entry PC logger and shared atomic counters in the timed ELFs.
if [[ ${HARMOSAIL_DECODER_PROFILE:-0} == 1 ]]; then export HARMOSAIL_CPU_PROFILE=0; fi
export HARMOSAIL_AOT_PACK="$work/pack"
printf '%s\n' usr/bin/python3.13 usr/bin/dash usr/lib/aarch64-linux-gnu/libc.so.6 > "$work/libraries"
if [[ ${HARMOSAIL_AOT_NPM:-0} == 1 ]]; then echo opt/node/bin/node >> "$work/libraries"; fi
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == execution-ceiling || ${HARMOSAIL_DECODER_EXPERIMENT:-} == *quantum-study ]]; then
    echo usr/local/lib/harmosail/execution-probe >> "$work/libraries"
fi
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == kde-entry ]]; then
    # Restrict this pack to these two programs, so per-PID native entries
    # cannot be satisfied by the loader, libc or an unrelated shared object.
    printf '%s\n' usr/bin/plasmashell usr/bin/kwin_wayland > "$work/libraries"
fi
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == nvm-backing || ${HARMOSAIL_DECODER_EXPERIMENT:-} == nvm-signed ]]; then
    # Only the Node ELF can satisfy the per-process signed-entry check.
    echo root/.nvm/versions/node/v26.13.1/bin/node > "$work/libraries"
fi
base_pack=()
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == cxx-aot || ${HARMOSAIL_DECODER_EXPERIMENT:-} == aot-exit-census-cxx || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-cli-libraries ]]; then
    # The phone pack already includes Debian's loader. Keep it in both arms.
    echo usr/lib/aarch64-linux-gnu/ld-linux-aarch64.so.1 >> "$work/libraries"
fi
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == aot-exit-census-cxx ]]; then base_pack+=(--cxx-runtime); fi
if [[ ${HARMOSAIL_AOT_EXIT_CENSUS:-0} == 1 && ${HARMOSAIL_COMPARE_SHA512:-0} == 1 ]]; then base_pack+=(--sha512); fi
sudo python3 scripts/build-debian-aot.py "$root" "$volume/$disk" upstream "$HARMOSAIL_AOT_PACK" --libraries "$work/libraries" "${base_pack[@]}"
export HARMOSAIL_AOT_BENCH_TOGGLE=${HARMOSAIL_AOT_NPM:-0}
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == execution-ceiling || ${HARMOSAIL_DECODER_EXPERIMENT:-} == *quantum-study ]]; then export HARMOSAIL_AOT_BENCH_TOGGLE=1; fi
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-* ]]; then
    export HARMOSAIL_AOT_BENCH_TOGGLE=0
    if [[ $HARMOSAIL_DECODER_EXPERIMENT == shipping-direct-profile ]]; then
        export HARMOSAIL_AOT_BENCH_TOGGLE=1 HARMOSAIL_INTERPRETER_WORK=1
    fi
fi
if [[ ${SOURCE_STUDY:-} == branch-destinations ]]; then
    # Sampling patches use the pinned diagnostic layout in both SDK routes.
    scripts/prepare-uml-el0.sh "$sdk"
fi
if [[ ${HARMOSAIL_AOT_EXIT_CENSUS:-0} == 1 ]]; then
    patch -d "$sdk/el0" -p1 -i "$repo/tests/uml/full/count-load-fusion.patch"
    export HARMOSAIL_LOAD_FUSION_COUNTS=1
fi
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == decoder-pages ]]; then
    patch -d "$sdk/el0" -p1 -i "$repo/tests/uml/full/sample-decoder-pages.patch"
fi
case ${HARMOSAIL_DECODER_EXPERIMENT:-} in
    shipping-page-hints|shipping-combined-page-hints) export HARMOSAIL_SIGNED_PAGE_HINTS=1 ;;
esac
case ${HARMOSAIL_DECODER_EXPERIMENT:-} in
    shipping-short-steps|shipping-combined-short-steps|shipping-combined-page-hints) export HARMOSAIL_SIGNED_SHORT_STEP_BACKOFF=1 ;;
esac
case ${HARMOSAIL_DECODER_EXPERIMENT:-} in
    shipping-branch-route)
        python3 tests/uml/full/aot-branch-route.py instrument "$sdk/blocks/bridge.cpp"
        env -u HARMOSAIL_DECODER_EXPERIMENT scripts/prepare-uml-el0.sh "$sdk" ;;
    shipping-writeback-recovery|shipping-writeback-tier[12]|shipping-tier[12]|shipping-cli-libraries|shipping-entry-cache|shipping-known-binding|shipping-zero-branch|shipping-readahead|shipping-writeback|shipping-two-workers|shipping-semispace|shipping-aa)
        env -u HARMOSAIL_DECODER_EXPERIMENT scripts/prepare-uml-el0.sh "$sdk" ;;
    shipping-scanner-cpu) env -u HARMOSAIL_DECODER_EXPERIMENT scripts/prepare-uml-el0.sh "$sdk" ;;
    shipping-call-profile)
        HARMOSAIL_DECODER_EXPERIMENT=shipping-hot-calls scripts/prepare-uml-el0.sh "$sdk"
        python3 tests/uml/full/count-call-handoffs.py "$sdk/el0" ;;
    shipping-scanner-spans)
        env -u HARMOSAIL_DECODER_EXPERIMENT scripts/prepare-uml-el0.sh "$sdk"
        python3 tests/uml/full/scanner-spans.py instrument "$sdk/el0" "$root/opt/node/bin/node" ;;
    shipping-decoder-traces)
        env -u HARMOSAIL_DECODER_EXPERIMENT scripts/prepare-uml-el0.sh "$sdk"
        python3 tests/uml/full/decoder-traces.py instrument "$sdk/el0" ;;
    shipping-immutable-groups|shipping-fetch-victim|shipping-pc-sets|shipping-lazy-state|shipping-hot-calls|shipping-address-pair|shipping-offset-pair|shipping-stack-pairs|shipping-load-chains) scripts/prepare-uml-el0.sh "$sdk" ;;
    shipping-compact) HARMOSAIL_DECODER_EXPERIMENT=compact-engine scripts/prepare-uml-el0.sh "$sdk" ;;
    shipping-direct-pages|shipping-direct-profile|shipping-combined*) env -u HARMOSAIL_DECODER_EXPERIMENT scripts/prepare-uml-el0.sh "$sdk" ;;
esac
python3 scripts/link-uml-target.py "$sdk" "$work/engine/libharmosail_linux.so"
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-writeback-recovery ]]; then
    bash tests/uml/full/writeback-recovery-host.sh "$work" "$build" "$disk"
    exit 0
fi
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-decoder-traces || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-scanner-spans || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-scanner-cpu || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-call-profile || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-branch-route ]]; then
    HARMOSAIL_DATA_DIR="$volume" HARMOSAIL_TEST_STARTER="$disk" HARMOSAIL_TEST_MAX_RAM=1 \
        LD_LIBRARY_PATH="$work/engine:$build" timeout 420 "$build/run-full" "$work/engine/libharmosail_linux.so" \
        </dev/null > "$work/traces" 2>&1
    tr -d '\r' < "$work/traces" > "$work/clean-traces"
    grep -qx HS_FINISHED "$work/clean-traces"
    if [[ $HARMOSAIL_DECODER_EXPERIMENT == shipping-branch-route ]]; then
        python3 tests/uml/full/aot-branch-route.py report "$work/clean-traces"
        exit 0
    fi
    if [[ $HARMOSAIL_DECODER_EXPERIMENT == shipping-call-profile ]]; then
        awk '$1=="HS_PHASE_INSTALL" {p="install";seen[p]++} $1=="HS_PHASE_HELP" {p="help";seen[p]++} $1=="HS_PHASE_DONE" {p=""}
             p && $1=="HS_CALL_HINT" {n[p]++} p && $1=="HS_CALL_REENTRY" {hits[p,$2]++}
             END { for (i=1;i<=2;i++) {p=i==1?"install":"help";
                 print "CALL_HINTS",p,"sampled",0+n[p],"progress",0+hits[p,"progress"],"no-progress",0+hits[p,"no-progress"];
             } if (seen["install"]!=1 || seen["help"]!=1) exit 1 }' "$work/clean-traces"
        exit 0
    fi
    if [[ $HARMOSAIL_DECODER_EXPERIMENT == shipping-scanner-cpu ]]; then
        awk '$1=="HS_PHASE_INSTALL" {p="install"} $1=="HS_PHASE_HELP" {p="help"} $1=="HS_PHASE_DONE" {p=""}
             p && $1=="HS_SCAN_CPU" {print p,$0; split($2,t,"="); n[p]+=t[2]}
             p && ($1=="HS_SCAN_BIN" || $1=="HS_SCAN_CALLEES") {print p,$0}
             END {exit !(n["install"] && n["help"])}' "$work/clean-traces"
        exit 0
    fi
    if [[ $HARMOSAIL_DECODER_EXPERIMENT == shipping-scanner-spans ]]; then
        python3 tests/uml/full/scanner-spans.py report "$work/clean-traces"
        exit 0
    fi
    python3 tests/uml/full/decoder-traces.py report "$work/clean-traces" "$sdk/el0/predecode.h"
    exit 0
fi
if [[ ${HARMOSAIL_AOT_EXIT_CENSUS:-0} == 1 ]]; then
    llvm-nm -D "$work/engine/libharmosail_linux.so" | grep -w harmosail_bench_load_fusion
    arms=(reference)
    if [[ ${HARMOSAIL_COMPARE_LSE:-0} == 1 ]]; then arms+=(lse); fi
    for arm in "${arms[@]}"; do
        dir="$work/census-$arm"
        mkdir "$dir"
        cp --reflink=auto "$volume/$disk" "$dir/$disk"
        policy=()
        if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == branch-destinations ]]; then policy+=(HARMOSAIL_RESUME_BUDGET_LOOP=1 HARMOSAIL_EXPECT_RESUME_LOOP=1); fi
        if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == reprobe-census ]]; then policy+=(HARMOSAIL_REPROBE_128=1 HARMOSAIL_EXPECT_REPROBE=128); fi
        if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == static-step-census ]]; then policy+=(HARMOSAIL_SKIP_STATIC_STEP=1 HARMOSAIL_EXPECT_STATIC_STEP=1); fi
        if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == syscall-census ]]; then policy+=(HARMOSAIL_COUNT_SYSCALLS=1); fi
        if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == missing-images || ${HARMOSAIL_DECODER_EXPERIMENT:-} == aot-exit-census-cxx ]]; then
            policy+=(HARMOSAIL_SAMPLE_PUBLIC_TEXT=1)
        fi
        if [[ $arm == lse ]]; then policy+=(HARMOSAIL_GUEST_LSE=1); fi
        # Only phase markers, exact workload counters and opcode samples are needed.
        # Keep asynchronous SIGPROF off the UML kernel's per-task stacks.
        env -u HARMOSAIL_GUEST_LSE "${policy[@]}" HARMOSAIL_COUNTERS_ONLY=1 \
            HARMOSAIL_EXPECT_FUSION_COUNTS=1 HARMOSAIL_PHASE_PROFILE=1 HARMOSAIL_SAMPLE_AOT_EXITS=1 \
            HARMOSAIL_AOT_LEGACY_BACKOFF=1 HARMOSAIL_DATA_DIR="$dir" HARMOSAIL_TEST_STARTER="$disk" \
            HARMOSAIL_TEST_MAX_RAM=1 LD_LIBRARY_PATH="$work/engine:$build" timeout 540 \
            "$build/run-full" "$work/engine/libharmosail_linux.so" </dev/null > "$dir/serial" 2>&1 || {
                tail -35 "$dir/serial"; exit 1;
            }
        echo "AOT census arm=$arm"
        if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == static-step-census ]]; then
            tr -d '\r' < "$dir/serial" | awk '$1=="HS_STEP_BYPASSES" && $3>0 {print; n++} END {exit n!=2}'
        fi
        if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == aot-exit-census-loops ]]; then
            tr -d '\r' < "$dir/serial" | awk '$1=="HS_EXCLUSIVE_LOOPS" && $3>0 {print; n++} END {exit n!=2}'
        fi
        if [[ ${HARMOSAIL_COMPARE_LSE:-0} == 1 ]]; then
            if [[ $arm == lse ]]; then grep -q 'HS_LSE_RESULT 32768 pair-cas-ok' "$dir/serial"
            else grep -q 'HS_LSE_CAP 0' "$dir/serial"; fi
        fi
        tr -d '\r' < "$dir/serial" | awk '$1 == "HS_FUSION" && $3 >= $4 && $4 >= $5 && $4 > 0 {print; n++} END {exit n!=2}'
        python3 tests/uml/full/aot-exit-report.py "$dir/serial" upstream/tools/aot > "$dir/summary"
        cat "$dir/summary"
        if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == aot-exit-census-cxx ]]; then
            tr -d '\r' < "$dir/serial" | awk '$1=="HS_CXX_ENTRIES" && $3>0 {print; n++} END {exit n!=2}'
        fi
        if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == branch-destinations ]]; then
            tr -d '\r' < "$dir/serial" | awk '$1=="HS_PHASE_INSTALL" {p="install"} $1=="HS_PHASE_HELP" {p="help"}
                $1=="HS_PHASE_DONE" {p=""} p && $1=="HS_BRANCH_DEST" {seen[p]++; bins[p,$2,$3]++}
                END {if (!seen["install"] || !seen["help"]) exit 1; for (k in bins) {
                    split(k,a,SUBSEP); print "AOT_BRANCH_DEST",a[1],a[2],a[3],bins[k]
                }}'
        fi
        if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == syscall-census ]]; then
            for phase in install.cpu help.cpu; do
                tr -d '\r' < "$dir/serial" | awk -v phase="$phase" '$1=="HS_SYSCALL" && $2==phase {sum+=$4; print} END {if (!sum) exit 1; print "SYSCALL_TOTAL",phase,0,sum}' \
                    | sort -k4,4nr > "$dir/$phase.calls"
                head -19 "$dir/$phase.calls"
            done
        fi
        if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == missing-images || ${HARMOSAIL_DECODER_EXPERIMENT:-} == aot-exit-census-cxx ]]; then
            sudo python3 tests/uml/full/attribute-aot-pages.py "$dir/serial" "$root"
        fi
        if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == reprobe-census ]]; then
            tr -d '\r' < "$dir/serial" | awk '$1=="HS_PHASE_INSTALL" {p="install"} $1=="HS_PHASE_HELP" {p="help"}
                $1=="HS_PHASE_DONE" {p=""} p && $1=="HS_REPROBE_ENTRY" {counts[p]++}
                p && $1=="HS_REPROBE_YIELD" {yields[p,$2,$3]++; matched[p]++}
                END {for (i=1;i<=2;i++) {p=(i==1?"install":"help"); if (!counts[p] || !matched[p]) exit 1
                    print "AOT_REPROBE_SAMPLES",p,counts[p],"paired",matched[p]
                    for (k in yields) {split(k,a,SUBSEP); if (a[1]==p) print "AOT_REPROBE_YIELD",p,a[2],a[3],yields[k]}
                }}'
        fi
        if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == cold-step-census ]]; then
            tr -d '\r' < "$dir/serial" | awk '$1=="HS_PHASE_INSTALL" {p="install"} $1=="HS_PHASE_HELP" {p="help"}
                $1=="HS_PHASE_DONE" {p=""} p && $1=="HS_COLD_SLICE" {counts[p,$2]++}
                END {for (i=1;i<=2;i++) {p=(i==1?"install":"help"); s=counts[p,"signed-step"]+0; o=counts[p,"other"]+0;
                     if (!(s+o)) exit 1; print "COLD_HANDOFF_SAMPLES",p,"signed-step",s,"other",o}}'
        fi
        if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == decoder-pages ]]; then
            sudo python3 tests/uml/full/attribute-aot-pages.py "$dir/serial" "$root" --decoder
        fi
        if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == frame-census* ]]; then
            grep -q '^PAGE_PROOF install ' "$dir/summary"
            grep -q '^PAGE_PROOF help ' "$dir/summary"
        fi
    done
    exit 0
fi
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == execution-ceiling || ${HARMOSAIL_DECODER_EXPERIMENT:-} == *quantum-study ]]; then
    modes=(off on on off)
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-quantum-study ]]; then
        llvm-nm -D "$work/engine/libharmosail_blocks.so" > "$work/shipping-symbols"
        grep -w harmosail_aot_bind_disk "$work/shipping-symbols"
        if grep -E 'harmosail_bench_|harmosail_test_resumed_loops' "$work/shipping-symbols"; then exit 1; fi
    fi
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == quantum-study ]]; then modes=(normal wide wide normal); fi
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == adaptive-quantum-study ]]; then modes=(normal adaptive adaptive normal); fi
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == resume-quantum-study ]]; then modes=(normal resume resume normal); fi
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == continued-quantum-study ]]; then modes=(normal continued continued normal); fi
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == loop-quantum-study ]]; then modes=(normal loop loop normal); fi
    for n in 0 1 2 3; do
        dir="$work/tier-$n"
        mkdir "$dir"
        cp --reflink=auto "$volume/$disk" "$dir/$disk"
        if [[ ${modes[n]} == off ]]; then touch "$dir/.harmosail-disable-aot"; fi
        ceiling=(HARMOSAIL_EXPECT_AOT_BUDGET=512)
        if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-quantum-study ]]; then ceiling=(); fi
        if [[ ${modes[n]} == wide ]]; then ceiling=(HARMOSAIL_WIDE_AOT=1 HARMOSAIL_EXPECT_AOT_BUDGET=2048); fi
        if [[ ${modes[n]} == adaptive ]]; then ceiling=(HARMOSAIL_WIDE_AOT=continuation HARMOSAIL_EXPECT_AOT_BUDGET=2048 HARMOSAIL_EXPECT_CONTINUATION=1); fi
        if [[ ${modes[n]} == resume ]]; then ceiling+=(HARMOSAIL_RESUME_BUDGET_LOOP=1 HARMOSAIL_EXPECT_RESUME_LOOP=1); fi
        if [[ ${modes[n]} == loop ]]; then
            ceiling=(HARMOSAIL_WIDE_AOT=self-loop HARMOSAIL_EXPECT_AOT_BUDGET=2048 HARMOSAIL_EXPECT_LOOP_QUANTUM=1 HARMOSAIL_RESUME_BUDGET_LOOP=1 HARMOSAIL_EXPECT_RESUME_LOOP=1)
        fi
        if [[ ${modes[n]} == continued ]]; then
            ceiling=(HARMOSAIL_WIDE_AOT=continuation HARMOSAIL_EXPECT_AOT_BUDGET=2048 HARMOSAIL_EXPECT_CONTINUATION=1 HARMOSAIL_RESUME_BUDGET_LOOP=1 HARMOSAIL_EXPECT_RESUME_LOOP=1)
        fi
        env -u HARMOSAIL_RESUME_BUDGET_LOOP -u HARMOSAIL_WIDE_AOT "${ceiling[@]}" HARMOSAIL_AOT_LEGACY_BACKOFF=1 HARMOSAIL_DATA_DIR="$dir" HARMOSAIL_TEST_STARTER="$disk" \
            HARMOSAIL_TEST_MAX_RAM=1 LD_LIBRARY_PATH="$work/engine:$build" timeout 420 "$build/run-full" \
            "$work/engine/libharmosail_linux.so" </dev/null > "$dir/serial" 2>&1 || { tail -35 "$dir/serial"; exit 1; }
        tr -d '\r' < "$dir/serial" > "$work/tier-$n.txt"
        grep '^HS_TIER' "$work/tier-$n.txt"
    done
    python3 tests/uml/full/execution-probe-report.py "$work" "${modes[@]}"
    exit 0
fi
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == kde-entry ]]; then
    for n in 0 1 2 3; do
        dir="$work/kde-$n"
        mkdir "$dir"
        cp --reflink=auto "$volume/$disk" "$dir/$disk"
        enabled=1
        if [[ $n == 0 || $n == 3 ]]; then touch "$dir/.harmosail-disable-aot"; enabled=0; fi
        env HARMOSAIL_DATA_DIR="$dir" HARMOSAIL_TEST_STARTER="$disk" HARMOSAIL_TEST_MAX_RAM=1 LD_LIBRARY_PATH="$work/engine:$build" \
            timeout 420 "$build/run-full" "$work/engine/libharmosail_linux.so" </dev/null > "$dir/serial" 2>&1 || { tail -35 "$dir/serial"; exit 1; }
        tr -d '\r' < "$dir/serial" > "$dir/clean"
        grep -qx HS_FINISHED "$dir/clean"
        awk -v on="$enabled" -v trial="$n" '$1=="HS_KDE_ENTRY" && $5>$4 && (($6>0)==on) {
            print "KDE_ENTRY",trial,on,$2,$3,$5-$4,$6; seen[$2,$3]++
        } END {for (i=1;i<=2;i++) if (seen["plasmashell",i]!=1 || seen["kwin_wayland",i]!=1) exit 1}' "$dir/clean"
    done
    exit 0
fi
if [[ ${HARMOSAIL_PERF_QUALIFY:-0} == 1 ]]; then
    bash tests/uml/full/perf-phase.sh "$work" "$build" "$disk"
    exit 0
fi
if [[ ${HARMOSAIL_NODE_CACHE_TEST:-0} == 1 ]]; then
    bash tests/uml/full/node-cache-reboot.sh "$work" "$build" "$disk"
    exit 0
fi
if [[ ${HARMOSAIL_VERDICT_BENCH:-0} == 1 ]]; then
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-direct-* || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-cli-libraries ]]; then
        mkdir "$work/reference"
        ln "$work/engine/libharmosail_linux.so" "$work/reference/"
        mv "$work/engine/libharmosail_blocks.so" "$work/reference/"
        export HARMOSAIL_AOT_PACK="$work/candidate-pack"
        if [[ $HARMOSAIL_DECODER_EXPERIMENT == shipping-cli-libraries ]]; then
            python3 tests/uml/full/cli-loaded-libraries.py "$work/native-root" "$work/libraries" "$work/loaded-libraries"
            pack_args=(--libraries "$work/loaded-libraries")
        else
            pack_args=(--libraries "$work/libraries" --bind-direct-pages)
        fi
        sudo python3 scripts/build-debian-aot.py "$root" "$volume/$disk" upstream "$HARMOSAIL_AOT_PACK" "${pack_args[@]}"
        if [[ $HARMOSAIL_DECODER_EXPERIMENT == shipping-direct-profile ]]; then export HARMOSAIL_DIRECT_GATE_COUNTS=1; fi
        bash scripts/build-kernarium-blocks.sh "$sdk/blocks" "$work/engine/libharmosail_blocks.so"
        python3 tests/uml/full/elf-text-digest.py "$work/reference/libharmosail_blocks.so" "$work/engine/libharmosail_blocks.so" | grep -F 'equal=False'
    elif [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-aa || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-tier[12] || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-writeback* || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-readahead || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-two-workers || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-semispace ]]; then
        export HARMOSAIL_IDENTICAL_ARMS=1
        case "$HARMOSAIL_DECODER_EXPERIMENT" in
            shipping-writeback*|shipping-tier[12]) export HARMOSAIL_CLI_RUNTIME="${HARMOSAIL_DECODER_EXPERIMENT#shipping-}" ;;
            shipping-readahead) export HARMOSAIL_CLI_RUNTIME=readahead ;;
            shipping-two-workers) export HARMOSAIL_CLI_RUNTIME=two-workers ;;
            shipping-semispace) export HARMOSAIL_CLI_RUNTIME=semispace ;;
        esac
    elif [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-zero-branch || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-known-binding || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-entry-cache || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-loops || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-short-steps || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-page-hints ]]; then
        # Both arms load the same Linux ELF and EROFS. Only the compiled
        # block library differs. Neither library accepts benchmark switches.
        mkdir "$work/reference"
        ln "$work/engine/libharmosail_linux.so" "$work/reference/"
        reference_policy=(HARMOSAIL_SIGNED_LOOP_POLICY=legacy)
        if [[ $HARMOSAIL_DECODER_EXPERIMENT == shipping-short-steps ]]; then reference_policy=(HARMOSAIL_SIGNED_SHORT_STEP_BACKOFF=0); fi
        if [[ $HARMOSAIL_DECODER_EXPERIMENT == shipping-page-hints ]]; then reference_policy=(HARMOSAIL_SIGNED_PAGE_HINTS=0); fi
        case "$HARMOSAIL_DECODER_EXPERIMENT" in
            shipping-known-binding|shipping-entry-cache|shipping-zero-branch) reference_policy=(HARMOSAIL_DECODER_EXPERIMENT=default) ;;
        esac
        env "${reference_policy[@]}" bash scripts/build-kernarium-blocks.sh "$sdk/blocks" "$work/reference/libharmosail_blocks.so"
        for arm in reference engine; do
            so="$work/$arm/libharmosail_blocks.so"
            llvm-nm -D "$so" > "$work/$arm.exports"
            grep -w harmosail_aot_bind_disk "$work/$arm.exports"
            if grep -E 'harmosail_bench_|harmosail_test_resumed_loops' "$work/$arm.exports"; then exit 1; fi
        done
        python3 tests/uml/full/elf-text-digest.py "$work/reference/libharmosail_blocks.so" "$work/engine/libharmosail_blocks.so" | grep -F 'equal=False'
    elif [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-load-chains || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-immutable-groups || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-fetch-victim || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-pc-sets || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-lazy-state || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-hot-calls || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-address-pair || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-offset-pair || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-stack-pairs || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-compact || ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-combined* ]]; then
        # The reference always uses the previous decoder layout. To measure
        # both shipping changes, give it the previous signed loop policy too.
        bash tests/uml/full/reference-decoder.sh "$sdk" "$work/engine" "$repo" "$work"
        test "$work/reference/libharmosail_blocks.so" -ef "$work/engine/libharmosail_blocks.so"
        if [[ $HARMOSAIL_DECODER_EXPERIMENT == shipping-load-chains ]]; then
            # All three Linux libraries link against the same block library.
            # Reuse device object files; only restage the decoder sources.
            mkdir "$work/grouped"
            cp -as "$work/reference/." "$work/grouped/"
            unlink "$work/grouped/libharmosail_linux.so"
            HARMOSAIL_DECODER_EXPERIMENT=grouped-loads scripts/prepare-uml-el0.sh "$work/reference-sdk"
            python3 scripts/link-uml-target.py "$work/reference-sdk" "$work/grouped/libharmosail_linux.so" --reuse-devices
            for other in engine reference; do
                python3 tests/uml/full/elf-text-digest.py "$work/grouped/libharmosail_linux.so" "$work/$other/libharmosail_linux.so" | grep -F 'equal=False'
            done
        fi
        if [[ $HARMOSAIL_DECODER_EXPERIMENT == shipping-combined* ]]; then
            unlink "$work/reference/libharmosail_blocks.so"
            HARMOSAIL_SIGNED_LOOP_POLICY=legacy HARMOSAIL_SIGNED_SHORT_STEP_BACKOFF=0 HARMOSAIL_SIGNED_PAGE_HINTS=0 bash scripts/build-kernarium-blocks.sh "$sdk/blocks" "$work/reference/libharmosail_blocks.so"
            python3 tests/uml/full/elf-text-digest.py "$work/reference/libharmosail_blocks.so" "$work/engine/libharmosail_blocks.so" | grep -F 'equal=False'
        fi
        llvm-nm -D "$work/engine/libharmosail_blocks.so" > "$work/compact.exports"
        grep -w harmosail_aot_bind_disk "$work/compact.exports"
        if grep -q harmosail_bench_ "$work/compact.exports"; then exit 1; fi
        python3 tests/uml/full/elf-text-digest.py "$work/reference/libharmosail_linux.so" "$work/engine/libharmosail_linux.so" | grep -F 'equal=False'
    elif [[ ${HARMOSAIL_DECODER_PROFILE:-0} == 1 ]]; then
        if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == trained-decoder ]]; then
            bash tests/uml/full/train-decoder.sh "$work" "$build" "$disk" "$sdk"
        fi
        if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == exclusive-loops ]]; then
            llvm-nm -D "$work/engine/libharmosail_blocks.so" > "$work/loop-symbols"
            grep -w harmosail_run_blocks_ram_checked "$work/loop-symbols"
            test -f "$sdk/el0/exclusive-loops"
        fi
        bash tests/uml/full/reference-decoder.sh "$sdk" "$work/engine" "$repo/reference-source" "$work"
        if [[ ${HARMOSAIL_COMPARE_WINDOW:-0} != 0 || ${HARMOSAIL_COMPARE_HINTS:-0} == 1 || ${HARMOSAIL_COMPARE_SHA512:-0} == 1 || ${HARMOSAIL_DECODER_EXPERIMENT:-} == cxx-aot ]]; then
            # Both packs are generated against this exact EROFS image. Keep
            # the original shared library beside its matching reference ELF.
            test -L "$work/reference/libharmosail_blocks.so"
            unlink "$work/reference/libharmosail_blocks.so"
            mv "$work/engine/libharmosail_blocks.so" "$work/reference/"
            export HARMOSAIL_AOT_PACK="$work/candidate-pack"
            if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == cxx-aot ]]; then
                pack_option=(--cxx-runtime)
            elif [[ ${HARMOSAIL_COMPARE_SHA512:-0} == 1 ]]; then
                pack_option=(--sha512)
            elif [[ ${HARMOSAIL_COMPARE_HINTS:-0} == 1 ]]; then
                pack_option=(--feature-absent-hints)
            else
                pack_option=(--large-elf-window-kib "$HARMOSAIL_COMPARE_WINDOW")
            fi
            sudo python3 scripts/build-debian-aot.py "$root" "$volume/$disk" upstream "$HARMOSAIL_AOT_PACK" \
                --libraries "$work/libraries" "${pack_option[@]}"
            bash scripts/build-kernarium-blocks.sh "$sdk/blocks" "$work/engine/libharmosail_blocks.so"
        fi
    fi
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-direct-profile ]]; then
        HARMOSAIL_RESUME_BUDGET_LOOP=1 bash tests/uml/full/perf-phase.sh "$work" "$build" "$disk"
        exit 0
    fi
    bash tests/uml/full/verdict-benchmark.sh "$work" "$build" "$disk"
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-writeback* ]]; then
        # Trial 4 is the first completed candidate overlay. Reopen it with
        # the standard mount policy and execute the installed original CLI.
        HARMOSAIL_TEST_BOOT_OPTION=verify-writeback HARMOSAIL_DATA_DIR="$work/verdict-4" \
            HARMOSAIL_TEST_STARTER="$disk" HARMOSAIL_TEST_MAX_RAM=1 LD_LIBRARY_PATH="$work/engine:$build" \
            timeout 420 "$build/run-full" "$work/engine/libharmosail_linux.so" </dev/null > "$work/reopen" 2>&1
        tr -d '\r' < "$work/reopen" > "$work/reopen.clean"
        grep -Fx HS_WRITEBACK_REBOOT "$work/reopen.clean"
        grep -Fx HS_FINISHED "$work/reopen.clean"
    fi
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-load-chains ]]; then
        bash tests/uml/full/count-load-chains.sh "$work" "$build" "$disk" "$sdk"
    fi
    if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == shipping-stack-pairs ]]; then
        # Count only on a separate, untimed boot after all production pairs.
        { printf '%s\n' '#include <stdio.h>' '#define HARMOSAIL_SAMPLE_STACK_PAIRS 1'; cat "$sdk/el0/predecode.c"; } > "$work/counted-predecode.c"
        cp "$work/counted-predecode.c" "$sdk/el0/predecode.c"
        python3 scripts/link-uml-target.py "$sdk" "$work/engine/libharmosail_linux.so" --reuse-devices
        dir="$work/stack-counts"
        mkdir "$dir"; cp --reflink=auto "$volume/$disk" "$dir/$disk"
        HARMOSAIL_DATA_DIR="$dir" HARMOSAIL_TEST_STARTER="$disk" HARMOSAIL_TEST_MAX_RAM=1 \
            LD_LIBRARY_PATH="$work/engine:$build" timeout 420 "$build/run-full" "$work/engine/libharmosail_linux.so" \
            </dev/null > "$dir/serial" 2>&1
        tr -d '\r' < "$dir/serial" > "$dir/clean"
        grep -qx HS_FINISHED "$dir/clean"
        awk '$1=="HS_PHASE_INSTALL" {p="install"} $1=="HS_PHASE_HELP" {p="help"} $1=="HS_PHASE_DONE" {p=""}
             p && $1=="HS_STACK_PAIR_CHUNK" {n[p]++} END {for (i=1;i<=2;i++) {p=(i==1?"install":"help");
             if (!n[p]) exit 1; print "STACK_SUCCESSOR_CHUNKS",p,n[p],"chunk_size",65536}}' "$dir/clean"
    fi
    exit 0
fi
expected=$(python3 -c 'import hashlib; print(hashlib.sha256(bytes(range(128))).hexdigest())')
cc -O2 -pthread -Ikernel/uml/full/port tests/uml/full/code-stamp.c kernel/uml/full/port/code_stamp.c -o "$work/check-stamps"
"$work/check-stamps"
for mode in off on; do
    marker="$volume/.harmosail-disable-aot"
    if [[ $mode == off ]]; then touch "$marker"; else rm "$marker"; fi
    status=0
    HARMOSAIL_DATA_DIR="$volume" HARMOSAIL_TEST_STARTER="$disk" HARMOSAIL_TEST_MAX_RAM=1 \
        LD_LIBRARY_PATH="$work/engine:$build" timeout 420 "$build/run-full" "$work/engine/libharmosail_linux.so" \
        </dev/null > "$work/$mode.log" 2>&1 || status=$?
    tr -d '\r' < "$work/$mode.log" > "$work/$mode.txt"
    tail -30 "$work/$mode.txt"
    test "$status" = 0
    grep -q "HS_DIGEST $expected" "$work/$mode.txt"
    grep -q HS_FINISHED "$work/$mode.txt"
done
grep -q HS_PERSISTENT "$work/on.txt"
python3 - "$work" <<'CHECK'
import re, sys
from pathlib import Path
for mode in ("off","on"):
    log = (Path(sys.argv[1])/(mode+".txt")).read_text(errors="replace")
    pid = re.search(r"HS_PY_PID (\d+)", log)[1]
    counts = re.findall(rf"(?m)^{pid} \d+ (\d+)$", log)
    entries = sum(map(int, counts))
    if (mode == "on") != (entries > 0):
        raise SystemExit(f"Python process {pid}: unexpected native entries {entries} with AOT {mode}")
    # Two advancing entries passed the initial smoke test even though an
    # unrelated data fault discarded almost every executable mapping.
    if mode == "on" and entries < 100:
        raise SystemExit(f"Python process {pid}: only {entries} advancing AOT entries")
    print(f"Guest Debian CPython, AOT {mode}, native entries {entries}, digest verified")
CHECK

if [[ ${HARMOSAIL_AOT_NPM:-0} == 1 ]]; then
    python3 - "$work" <<'NODE_CHECK'
import re, sys
from pathlib import Path
for mode in ("off", "on"):
    log = (Path(sys.argv[1]) / (mode + ".txt")).read_text()
    pid = re.search(r"(?m)^HS_NODE_PID (\d+)$", log)[1]
    entries = sum(map(int, re.findall(rf"(?m)^{pid} \d+ (\d+)$", log)))
    assert (entries > 0) == (mode == "on"), (mode, pid, entries)
    times = re.search(r"(?m)^HS_AOT_NPM ([\d.]+) ([\d.]+) ([\d.]+) ([\d.]+)$", log)
    start, end, help_start, ready = map(float, times.groups())
    assert start < end <= help_start < ready
    print(f"Debian AOT {mode}: npm={end-start:.2f}s nrm={ready-help_start:.2f}s Node probe entries={entries}")
NODE_CHECK
fi

# Compare AOT policies on pristine writable overlays with one identical AOT pack.
if [[ ${HARMOSAIL_AOT_NPM:-0} == 1 ]]; then
    if [[ -n ${GITHUB_STEP_SUMMARY:-} ]]; then
        {
            echo '### Fresh Debian overlays · original CLI times'
            echo
            echo 'Reference and candidate use the same AOT pack. Each boot starts from an empty writable overlay.'
            echo
            echo '| Boot | AOT policy | npm install, s | nrm -h, s | Node probe entries |'
            echo '| ---: | --- | ---: | ---: | ---: |'
        } >> "$GITHUB_STEP_SUMMARY"
    fi
    trial=0
    for variant in off reference candidate candidate reference off; do
        ((trial+=1))
        dir="$work/aot-$trial-$variant"
        mkdir "$dir"
        cp --reflink=auto "$volume/$disk" "$dir/$disk"
        if [[ $variant == off ]]; then touch "$dir/.harmosail-disable-aot"; fi
        policy=(env -u HARMOSAIL_AOT_LEGACY_BACKOFF)
        if [[ $variant == reference ]]; then policy=(env HARMOSAIL_AOT_LEGACY_BACKOFF=1); fi
        HARMOSAIL_DATA_DIR="$dir" HARMOSAIL_TEST_STARTER="$disk" HARMOSAIL_TEST_MAX_RAM=1 \
            LD_LIBRARY_PATH="$work/engine:$build" timeout 420 "${policy[@]}" "$build/run-full" \
            "$work/engine/libharmosail_linux.so" </dev/null > "$dir/serial" 2>&1 || { tail -35 "$dir/serial"; exit 1; }
        tr -d '\r' < "$dir/serial" > "$dir/clean"
        grep -q HS_FINISHED "$dir/clean"
        python3 - "$variant" "$trial" "$dir/clean" <<'RESULT'
import os, re, sys
from pathlib import Path
log = Path(sys.argv[3]).read_text()
pid = re.search(r"(?m)^HS_NODE_PID (\d+)$", log)[1]
progress = sum(map(int, re.findall(rf"(?m)^{pid} \d+ (\d+)$", log)))
assert (progress > 0) == (sys.argv[1] != "off"), (sys.argv[1], pid, progress)
sample = re.search(r"(?m)^HS_AOT_NPM ([\d.]+) ([\d.]+) ([\d.]+) ([\d.]+)$", log)
start, installed, help_start, ready = map(float, sample.groups())
assert start < installed <= help_start < ready
print(f"AOT pair {sys.argv[1]} boot {sys.argv[2]} npm={installed-start:.2f}s nrm={ready-help_start:.2f}s")
if summary := os.environ.get("GITHUB_STEP_SUMMARY"):
    with open(summary, "a") as out:
        print(f"| {sys.argv[2]} | {sys.argv[1]} | {installed-start:.2f} | {ready-help_start:.2f} | {progress} |", file=out)
RESULT
        # This synthetic overlay can be several GiB. Keep only the serial log.
        find "$dir" -maxdepth 1 -type f ! -name clean ! -name serial -delete
    done
fi

# Boot once more with an offline synthetic GPT as migration input. Use a fresh
# state disk and the same EROFS so the production early init does the copy.
migration="$work/migration"
original="$work/original"
name=harmosail-vm-existing.img
mkdir -p "$migration" "$original"/{bin,sbin,dev,sys,proc,root}
cp "$volume/$disk" "$migration/$disk"
cp /bin/busybox "$original/bin/busybox"
ln -s busybox "$original/bin/sh"
echo migration-proof > "$original/root/proof"
cat > "$original/sbin/init" <<'PROOF'
#!/bin/sh
set -eu
read -r proof < /root/proof
test "$proof" = migration-proof
test -f /.uml-state/migrated/complete
echo HS_MIGRATED_GPT
/bin/busybox sync
exec /bin/busybox poweroff -f
PROOF
chmod 755 "$original/sbin/init"
truncate -s 128M "$migration/$name"
printf 'label: gpt\nstart=2048, size=200704, type=linux\n' | sudo sfdisk "$migration/$name" >/dev/null
mkfs.ext4 -q -F -b 4096 -E offset=1048576 -d "$original" "$migration/$name" 25088
echo "$name" > "$migration/.harmosail-migrate-source"
before=$(sha256sum "$migration/$name")
status=0
HARMOSAIL_DATA_DIR="$migration" HARMOSAIL_TEST_STARTER="$disk" HARMOSAIL_TEST_MAX_RAM=1 \
    LD_LIBRARY_PATH="$work/engine:$build" timeout 240 "$build/run-full" "$work/engine/libharmosail_linux.so" \
    </dev/null > "$work/migration.log" 2>&1 || status=$?
tail -35 "$work/migration.log"
test "$status" = 0
grep -q HS_MIGRATED_GPT "$work/migration.log"
test "$before" = "$(sha256sum "$migration/$name")"
