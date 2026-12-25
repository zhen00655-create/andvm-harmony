#!/bin/dash
# The native chroot and the cloud UML guest run the same Debian ELF files.
set -eu
export QT_QPA_PLATFORM=xcb DISPLAY=:81 XDG_RUNTIME_DIR=/tmp/hs-kde-runtime HOME=/root KDE_DEBUG=1
mkdir -p "$XDG_RUNTIME_DIR"
chmod 700 "$XDG_RUNTIME_DIR"
# Plasma initializes its window system before parsing --version.
# Give both execution paths the same local X11 server.
Xvfb "$DISPLAY" -screen 0 800x600x24 -nolisten tcp -ac > /tmp/hs-xvfb.log 2>&1 &
xpid=$!
trap 'kill "$xpid" 2>/dev/null || true; wait "$xpid" 2>/dev/null || true' EXIT
for attempt in $(seq 1 80); do
    if xdpyinfo > /dev/null 2>&1; then break; fi
    kill -0 "$xpid" || { cat /tmp/hs-xvfb.log; exit 1; }
    sleep 0.25
done
xdpyinfo > /dev/null
for program in plasmashell kwin_wayland; do
    expected="/usr/local/lib/harmosail/$program.version"
    if test "${1:-guest}" = native; then
        "$program" --version > "$expected"
        grep -E "[0-9]+[.][0-9]+" "$expected"
        continue
    fi
    for attempt in 1 2; do
        read -r start _ < /proc/uptime
        "$program" --version > /tmp/hs-kde-version &
        pid=$!
        wait "$pid"
        read -r end _ < /proc/uptime
        cmp "$expected" /tmp/hs-kde-version
        entries=$(awk -v pid="$pid" '$1==pid {n+=$3} END {print n+0}' /proc/harmosail_aot)
        echo "HS_KDE_ENTRY $program $attempt $start $end $entries"
    done
done
