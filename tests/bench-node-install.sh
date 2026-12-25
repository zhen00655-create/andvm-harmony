#!/bin/sh
# Time the local work in an nvm binary install on the Debian guest.
# Run from the filesystem used by nvm, with its already downloaded Linux archive.
set -eu
archive=$(realpath "${1:?pass a cached node-*-linux-arm64.tar.xz}")
case ${archive##*/} in node-v*-linux-arm64.tar.xz) ;; *) echo "Expected an ARM64 Node binary archive" >&2; exit 2 ;; esac
root=$(mktemp -d ./.harmosail-node.XXXXXX)
trap 'rm -rf -- "$root"' EXIT
trap 'exit 1' HUP INT TERM
measure() {
    stage=$1
    shift
    start=$(date +%s%N)
    "$@"
    end=$(date +%s%N)
    echo "$stage $(((end-start)/1000000)) ms"
}
measure sha256 sha256sum "$archive"
measure unpack tar -xJf "$archive" -C "$root" --strip-components=1
measure startup "$root/bin/node" -p 'process.version + " " + process.arch + " " + (6 * 7)'
