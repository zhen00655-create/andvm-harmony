#!/bin/dash
# Runs exclusively on the CI scratch overlay. The host interrupts the second boot.
set -eu
export PATH=/opt/node/bin:/usr/bin:/bin HOME=/root npm_config_cache=/var/cache/npm-bench
export npm_config_offline=true npm_config_update_notifier=false
mountpoint=/.uml-state
marker=$mountpoint/harmosail-async-writeback
state=$mountpoint/recovery-test
prefix=/opt/cli-recovery
mode=$(awk '$2=="/.uml-state" && $3=="ext4" {print index(","$4",",",sync,")?"sync":"async"}' /proc/mounts)
if test ! -d "$state"; then
    test "$mode" = sync
    mkdir "$state"
    touch "$marker"
    echo install > "$state/next"
    sync -f "$mountpoint"
    echo HS_POLICY_SEEDED
    exit 0
fi
case "$(cat "$state/next")" in
install)
    test "$mode" = async
    npm install --offline --global --prefix "$prefix" nrm@2.1.0 > /tmp/install-output
    grep -q 'added 31 packages' /tmp/install-output
    "$prefix/bin/nrm" -h > "$state/help"
    grep -q -- '--help' "$state/help"
    find "$prefix" -type f -print0 > /tmp/package-paths
    xargs -0 -r sha256sum < /tmp/package-paths > "$state/manifest"
    test "$(wc -l < "$state/manifest")" -gt 31
    echo verify > "$state/next"
    sync -f "$mountpoint"
    echo HS_KILL_AFTER_SYNCFS
    exec sleep 600 ;;
verify|restored)
    next=$(cat "$state/next")
    if test "$next" = verify; then test "$mode" = async; else test "$mode" = sync; fi
    sha256sum --check --status "$state/manifest"
    "$prefix/bin/nrm" -h > /tmp/reopened-help
    cmp "$state/help" /tmp/reopened-help
    echo "HS_CHECKED_FILES $mode $(wc -l < "$state/manifest")"
    if test "$next" = verify; then
        rm -- "$marker"
        echo restored > "$state/next"
        sync -f "$mountpoint"
    fi ;;
*) exit 1 ;;
esac
