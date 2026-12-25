#!/bin/dash
# Compare stock npm and nrm with each user's own compile cache, across a real reboot.
set -eu
export PATH=/opt/node/bin:/usr/bin:/bin npm_config_cache=/var/cache/npm-bench
export npm_config_offline=true npm_config_update_notifier=false
echo N > /sys/module/aot_stats/parameters/profile
state=/root/cli-cache-bench
mkdir -p "$state"
if test -f "$state/installed"; then
    phase=reopen
    order="a2 b2 b1 a1"
else
    phase=first
    order="a1 b1 b2 a2"
fi
for label in $order; do
    (
        export HOME="$state/$label/home" TMPDIR="/tmp/cli-cache-$label"
        mkdir -p "$HOME" "$TMPDIR"
        prefix="$state/$label/prefix"
        case "$label" in
            b*) export NODE_COMPILE_CACHE="$HOME/.cache/node" ;;
            a*) unset NODE_COMPILE_CACHE ;;
        esac
        if test "$phase" = reopen; then
            prior_tmp=absent
            if test -f "$TMPDIR/first-marker"; then prior_tmp=present; fi
            echo "HS_CACHE_TMP $label $prior_tmp"
            test -x "$prefix/bin/nrm"
            target="$state/$label/second-prefix"
        else
            target="$prefix"
            touch "$TMPDIR/first-marker"
        fi
        read -r a _ < /proc/uptime
        # Only the installer uses the smaller pool. Ordinary Node services
        # and the newly installed command keep their usual concurrency.
        if test -f /usr/local/lib/harmosail/npm-single-worker-test && test -n "${NODE_COMPILE_CACHE:-}"; then
            UV_THREADPOOL_SIZE=1 npm install --offline --global --prefix "$target" nrm@2.1.0 > "$HOME/install.log"
        else
            npm install --offline --global --prefix "$target" nrm@2.1.0 > "$HOME/install.log"
        fi
        read -r b _ < /proc/uptime
        # Always invoke the original install path, especially after reboot.
        "$prefix/bin/nrm" -h > "$HOME/first-help"
        read -r c _ < /proc/uptime
        "$prefix/bin/nrm" -h > "$HOME/second-help"
        read -r d _ < /proc/uptime
        grep -q 'added 31 packages' "$HOME/install.log"
        grep -q -- '--help' "$HOME/first-help"
        cmp "$HOME/first-help" "$HOME/second-help"
        if test -n "${NODE_COMPILE_CACHE:-}"; then
            test -n "$(find "$NODE_COMPILE_CACHE" -type f -print -quit)"
            du -sk "$NODE_COMPILE_CACHE"
        fi
        echo "HS_CACHE_TIME $phase $label $a $b $c $d"
    )
done
touch "$state/installed"
