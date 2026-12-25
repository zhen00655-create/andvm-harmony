#!/bin/sh
# Run in the Debian guest, using its local systemd-managed Docker Engine.
set -eu
phase=$1
token=$2
case "$token" in ''|*[!0-9a-f]*) exit 2;; esac
base=/var/tmp/harmosail-docker-"$token"
cd "$base"
unset DOCKER_CONTEXT
export DOCKER_HOST=unix:///var/run/docker.sock
name=harmosail-check-"$token"
image=$name:local

case "$phase" in
prepare)
    if ! systemctl start docker; then
        journalctl -u docker -n 18 --no-pager >&2
        exit 1
    fi
    if docker image inspect "$image" >/dev/null 2>&1 || docker volume inspect "$name" >/dev/null 2>&1; then
        echo 'Test resource name already in use' >&2
        exit 1
    fi
    mkdir -p root/bin root/state root/tmp
    # busybox-static comes from Debian's authenticated ARM64 package.
    cp "$(command -v busybox)" root/bin/busybox
    tar -C root -cf root.tar .
    docker image import root.tar "$image" >image.id
    docker volume create --label "org.harmosail.test=$token" "$name" >volume.name
    ;;
reopen)
    systemctl is-active --quiet docker
    test "$(docker image inspect --format '{{.Id}}' "$image")" = "$(cat image.id)"
    test "$(docker volume inspect --format '{{index .Labels "org.harmosail.test"}}' "$name")" = "$token"
    ;;
cleanup)
    if test -s volume.name; then docker volume rm "$name" >/dev/null; fi
    if test -s image.id; then docker image rm "$image" >/dev/null; fi
    cd /
    rm -r "$base"
    exit 0
    ;;
*) exit 2;;
esac

docker info --format 'engine={{.ServerVersion}} storage={{.Driver}} cgroup={{.CgroupVersion}}'
# Default bridge, normal seccomp profile and an automatically allocated veth.
docker run --rm --network bridge --hostname harmosail-container \
    --mount "type=volume,src=$name,dst=/state" "$image" /bin/busybox sh -ec '
    b=/bin/busybox
    test "$$" = 1
    test "$($b hostname)" = harmosail-container
    echo "container-pid=$$"
    echo "container-hostname=$($b hostname)"
    $b ip -4 addr show eth0 | $b grep "inet "
    if test "$1" = prepare; then
        echo "$2" >/state/restart-check
    fi
    test "$($b cat /state/restart-check)" = "$2"
    echo "volume-marker=$($b cat /state/restart-check)"
    reply=$($b wget -T 30 -qO- http://www.msftconnecttest.com/connecttest.txt)
    test "$reply" = "Microsoft Connect Test"
    echo "container-http=$reply"
' sh "$phase" "$token"
# Publish a container port on the Debian loopback only. Docker chooses a
# vacant host port. Verify the actual response from a second network namespace.
server=$(docker run --rm -d -p 127.0.0.1::8080 \
    --mount "type=volume,src=$name,dst=/www,readonly" "$image" /bin/busybox httpd -f -p 8080 -h /www)
trap 'docker rm -f "$server" >/dev/null' EXIT
address=$(docker port "$server" 8080/tcp)
case "$address" in 127.0.0.1:*) ;; *) exit 1;; esac
for attempt in 1 2 3 4 5; do
    reply=$(busybox wget -T 5 -qO- "http://$address/restart-check") && break
    sleep 1
done
test "$reply" = "$token"
echo "published-http=$reply"
sync
printf 'container-image=%s\n' "$(cat image.id)"
