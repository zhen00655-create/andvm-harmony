#!/bin/sh
# Start the guest Docker engine and run a local ARM64 image on its normal bridge.
set -eu
if ! docker info >/dev/null 2>&1; then
    dockerd >/var/log/harmosail-dockerd.log 2>&1 &
    daemon=$!
    tries=0
    until docker info >/dev/null 2>&1; do
        if ! kill -0 "$daemon" 2>/dev/null || [ "$tries" -ge 90 ]; then
            tail -20 /var/log/harmosail-dockerd.log
            exit 1
        fi
        tries=$((tries + 1))
        sleep 1
    done
fi
base=$(mktemp -d /tmp/harmosail-image.XXXXXX)
image=
cleanup() {
    if [ -n "$image" ]; then docker image rm "$image" >/dev/null; fi
    rm -rf "$base"
}
trap cleanup EXIT
mkdir -p "$base/root/bin" "$base/root/lib"
cp /bin/busybox "$base/root/bin/"
cp -L /lib/ld-musl-aarch64.so.1 "$base/root/lib/"
tar -C "$base/root" -cf "$base/root.tar" .
image=$(docker import "$base/root.tar")
docker run --rm --hostname harmosail-docker "$image" /bin/busybox sh -ec '
    test $$ = 1
    echo pid=$$
    /bin/busybox hostname
    /bin/busybox ip -4 addr show eth0 | /bin/busybox grep "inet "
' >"$base/output"
cat "$base/output"
grep -qx 'pid=1' "$base/output"
grep -qx 'harmosail-docker' "$base/output"
echo 'Docker bridge container passed'
