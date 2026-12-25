#!/bin/dash
# Run in the disposable immutable Debian fixture, after /proc and /sys mount.
set -eu
export PATH=/opt/node/bin:/usr/bin:/bin HOME=/root npm_config_cache=/var/cache/npm-bench
export npm_config_offline=true npm_config_update_notifier=false
cmdline=$(cat /proc/cmdline)
settings=default
case " $cmdline " in
    *" hsbench.jitless=1 "*) export NODE_OPTIONS=--jitless; settings=jitless ;;
    *" hsbench.worker=2 "*) export UV_THREADPOOL_SIZE=2; settings=two-workers ;;
    *" hsbench.semispace=16 "*) export NODE_OPTIONS=--max-semi-space-size=16; settings=semispace ;;
    *" hsbench.worker=1 "*) export UV_THREADPOOL_SIZE=1; settings=single-worker ;;
esac
disk_test=/usr/local/lib/harmosail/test-disk-policy
if test -f "$disk_test"; then
    disk_mount=/.uml-state
    saved="$disk_mount/cli-test-prefix"
    read_ahead=/sys/block/ubda/queue/read_ahead_kb
    original=$(cat "$read_ahead")
    mode() {
        awk '$2=="/.uml-state" && $3=="ext4" {print index(","$4",", ",sync,")?"sync":"async"; found=1}
             END {exit !found}' /proc/mounts
    }
    test "$(mode)" = sync
    test "$(stat -f -c %T /tmp)" = overlayfs
    case " $cmdline " in
        *" hsbench.verify_writeback=1 "*)
            read -r previous < "$saved"
            "$previous/bin/nrm" -h > /tmp/reboot-help
            grep -q -- '--help' /tmp/reboot-help
            echo HS_WRITEBACK_REBOOT
            exit 0 ;;
        *" hsbench.writeback=1 "*|*" hsbench.runtime=writeback-tier"[12]" "*)
            mount -o remount,rw,async,noatime /dev/ubdb "$disk_mount"
            test "$(mode)" = async
            settings=writeback ;;
        *" hsbench.readahead=1 "*)
            target=512
            if test "$original" = 512; then target=1024; fi
            echo "$target" > "$read_ahead"
            test "$(cat "$read_ahead")" = "$target"
            settings=readahead ;;
    esac
    echo "HS_DISK_CONFIG $(mode) $original $(cat "$read_ahead")"
fi
case " $cmdline " in
    *" hsbench.runtime=tier1 "*|*" hsbench.runtime=writeback-tier1 "*) HS_V8_TIER=1 ;;
    *" hsbench.runtime=tier2 "*|*" hsbench.runtime=writeback-tier2 "*) HS_V8_TIER=2 ;;
    *) HS_V8_TIER= ;;
esac
if test -n "$HS_V8_TIER"; then
    export HS_V8_TIER
    if test "$settings" = writeback; then settings="writeback-tier$HS_V8_TIER"; else settings="tier$HS_V8_TIER"; fi
    # Preserve the npm/nrm entry points and their shebangs. Include the
    # extra launcher in every candidate command's wall-clock interval.
    mkdir -p /run/hs-cli-tier
    cat > /run/hs-cli-tier/node <<'NODE'
#!/bin/dash
exec /opt/node/bin/node "--max-opt=$HS_V8_TIER" "$@"
NODE
    chmod 755 /run/hs-cli-tier/node
    export PATH="/run/hs-cli-tier:$PATH"
fi
echo "HS_CLI_CONFIG $settings $(cat /sys/devices/system/cpu/online)"
if test -f /usr/local/lib/harmosail/test-nvm-backing; then
    bin=$HOME/.nvm/versions/node/v26.13.1/bin
    export PATH="$bin:/usr/bin:/bin"
    cp -p "$bin/node" "$bin/node-copy"
    cmp "$bin/node" "$bin/node-copy"
    case " $cmdline " in
        *" hsbench.writable_node=1 "*) mv -f "$bin/node-copy" "$bin/node"; backing=upper ;;
        *) rm "$bin/node-copy"; backing=lower ;;
    esac
    test "$(command -v node)" = "$bin/node"
    sync
    echo 3 > /proc/sys/vm/drop_caches
    echo "HS_NODE_BACKING $backing"
fi
prefix=$(mktemp -d /tmp/nrm.XXXXXXXX)
snapshot() {
    if test -f /usr/local/lib/harmosail/measure-aot-coverage; then
        echo Y > /sys/module/aot_stats/parameters/profile
        echo "HS_COVERAGE $1"
        cat /proc/harmosail_aot_profile
    fi
}
echo N > /sys/module/aot_stats/parameters/profile
# cutime/cstime in /proc/<shell>/stat are the waited-for children and
# their waited-for descendants. This shell is dash (comm has no spaces).
child_ticks() {
    read -r pid comm state ppid pgrp sid tty tpgid flags minflt cminflt majflt cmajflt utime stime cu cs rest < "/proc/$$/stat"
    ticks=$((cu + cs))
}
measure_cpu=0
if test -f /usr/local/lib/harmosail/measure-cli-cpu; then
    hz=$(getconf CLK_TCK)
    measure_cpu=1
fi
if test -f /usr/local/lib/harmosail/scanner-main.so; then
    export LD_PRELOAD=/usr/local/lib/harmosail/scanner-main.so
fi
snapshot start
echo HS_PHASE_INSTALL
if test "$measure_cpu" = 1; then child_ticks; install_ticks=$ticks; fi
read -r start _ < /proc/uptime
npm install --offline --global --prefix "$prefix" nrm@2.1.0 > /tmp/npm.log
read -r installed _ < /proc/uptime
if test "$measure_cpu" = 1; then child_ticks; install_ticks=$((ticks - install_ticks)); fi
if test -f "$disk_test"; then
    # Record both the ordinary command and the time through guest syncfs.
    sync -f "$disk_mount"
    read -r flushed _ < /proc/uptime
    echo "HS_INSTALL_FLUSH $start $installed $flushed"
    case "$settings" in writeback*) echo "$prefix" > "$saved" ;; esac
fi
snapshot installed
echo HS_PHASE_HELP
if test "$measure_cpu" = 1; then child_ticks; help_ticks=$ticks; fi
read -r help_start _ < /proc/uptime
"$prefix/bin/nrm" -h > /tmp/help
read -r ready _ < /proc/uptime
if test "$measure_cpu" = 1; then
    child_ticks
    echo "HS_CLI_CPU $install_ticks $((ticks - help_ticks)) $hz"
fi
echo HS_PHASE_DONE
snapshot finished
grep -q 'added 31 packages' /tmp/npm.log && grep -q -- '--help' /tmp/help || exit 1
echo "HS_AOT_NPM $start $installed $help_start $ready"
# Keep counters and /proc reads outside the timed interval.
echo Y > /sys/module/aot_stats/parameters/profile
node -p '"HS_NODE_PID " + process.pid'
cat /proc/harmosail_aot

if test -f /usr/local/lib/harmosail/python-startup.py; then
    # Separate from the cold phases and probe. Reuse the existing Debian
    # session but install the second copy under a fresh global prefix.
    echo N > /sys/module/aot_stats/parameters/profile
    next=$(mktemp -d /tmp/nrm-warm.XXXXXXXX)
    read -r a _ < /proc/uptime
    npm install --offline --global --prefix "$next" nrm@2.1.0 > /tmp/warm-install
    read -r b _ < /proc/uptime
    "$next/bin/nrm" -h > /tmp/warm-help
    read -r c _ < /proc/uptime
    python3 -I /usr/local/lib/harmosail/python-startup.py > /tmp/python-result
    read -r d _ < /proc/uptime
    grep -q 'added 31 packages' /tmp/warm-install
    grep -q -- '--help' /tmp/warm-help
    grep -qx 'digest a2babe48f10e34b186be50abf38ce3a5df7047ebea82e5632e32afe921e3cbb0' /tmp/python-result
    echo "HS_CLI_MIX $a $b $c $d"
fi

if test -x /usr/local/lib/harmosail/lse-check; then
    /usr/local/lib/harmosail/lse-check
fi


if test -n "$HS_V8_TIER"; then
    node -e 'if (!process.execArgv.includes("--max-opt=" + process.env.HS_V8_TIER)) process.exit(1)'
    echo "HS_V8_TIER $HS_V8_TIER"
fi
