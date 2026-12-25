#!/usr/bin/env bash
# Install the official ARM64 distribution into a freshly built Debian root.
set -euo pipefail
root=${1:?expected a Debian root directory}
version=v26.14.0
npm_version=11.21.3
checksum=99064162db575e6a4cf77a6c34ea278b41d535808078766ec6ebd833915e872b
registry=https://registry.npmmirror.com/
test -f "$root/etc/debian_version"
archive=$(mktemp)
trap 'rm -f "$archive"' EXIT
curl -fsSL --retry 3 "https://nodejs.org/dist/$version/node-$version-linux-arm64.tar.xz" -o "$archive"
echo "$checksum  $archive" | sha256sum -c -
prefix="$root/usr/local/lib/nodejs"
mkdir -p "$prefix" "$root/usr/local/bin"
tar --no-same-owner -xJf "$archive" -C "$prefix" --strip-components=1
for bin in node npm npx; do
    ln -s "/usr/local/lib/nodejs/bin/$bin" "$root/usr/local/bin/$bin"
done
mkdir -p "$prefix/etc"
printf 'registry=%s\n' "$registry" > "$prefix/etc/npmrc"
# Verify the same PATH and config resolution used by a regular guest user.
chroot "$root" /usr/sbin/runuser -u debian -- /usr/bin/env -i HOME=/home/debian \
    PATH=/usr/local/bin:/usr/bin:/bin /bin/sh -ec '
        test "$(command -v node)" = /usr/local/bin/node
        test "$(node -v)" = "$1"
        test "$(npm -v)" = "$2"
        test "$(npm config get registry)" = "$3"
        test -z "$(command -v chromium)"
        test ! -d "$HOME/.nvm"
        printf "System Node %s, npm %s, registry %s, no bundled Chromium\n" "$1" "$2" "$3"
    ' sh "$version" "$npm_version" "$registry"
