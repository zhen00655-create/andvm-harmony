#!/bin/sh
# Exercise a stock OCI spec and its normal namespace and device isolation.
set -eu
scratch=$(mktemp -d /tmp/harmosail-oci.XXXXXX)
trap 'rm -rf "$scratch"' EXIT
cd "$scratch"
mkdir -p rootfs/bin rootfs/lib
cp /bin/busybox rootfs/bin/
ln -s busybox rootfs/bin/sh
cp -L /lib/ld-musl-aarch64.so.1 rootfs/lib/ld-musl-aarch64.so.1
runc spec
jq '.process.terminal=false
    | .process.args=["/bin/sh","-ec","echo pid=$$; test $$ = 1; /bin/busybox hostname"]
    | .hostname="harmosail-oci"' config.json > config.tmp
mv config.tmp config.json
test -f /sys/fs/cgroup/cgroup.controllers || mount -t cgroup2 cgroup2 /sys/fs/cgroup
runc --root "$scratch/state" run harmosail-proof > child.txt
cat child.txt
test "$(cat child.txt)" = "$(printf 'pid=1\nharmosail-oci')"
test "$(hostname)" = harmosail
echo 'OCI container passed'
