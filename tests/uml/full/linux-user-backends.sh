#!/usr/bin/env bash
# Cloud architectural comparison only. QEMU's Linux-user ABI uses the host kernel.
set -euo pipefail
work="$RUNNER_TEMP/linux-user-reference"
root="$work/root"
case "${1:?build or measure}" in
build)
    mkdir -p "$work"
    cd "$work"
    sudo sed -i -E 's/^Types: deb[[:space:]]*$/Types: deb deb-src/' /etc/apt/sources.list.d/ubuntu.sources
    sudo apt-get -o Acquire::Retries=3 update -qq
    sudo apt-get install -y qemu-user-static debootstrap debian-archive-keyring meson ninja-build \
        libglib2.0-dev libffi-dev libpixman-1-dev zlib1g-dev python3-venv pkg-config strace
    version=$(dpkg-query -W -f='${source:Version}' qemu-user-static)
    apt-get source "qemu=$version"
    mkdir tci
    cd tci
    ../qemu-*/configure --target-list=aarch64-linux-user --enable-tcg-interpreter --disable-tools \
        --disable-docs --disable-install-blobs --disable-plugins --disable-werror --disable-download --without-default-features | tee configure.log
    grep -E 'TCG backend.*TCI' configure.log
    ninja -j"$(nproc)" qemu-aarch64
    ;;
measure)
    sudo debootstrap --arch=arm64 --variant=minbase \
        --include=libatomic1,libstdc++6,libglib2.0-0t64,libffi8,python3 trixie "$root" https://deb.debian.org/debian >/dev/null
    sudo install -Dm755 "$work/tci/qemu-aarch64" "$root/opt/reference/qemu-tci"
    sudo install -m755 /usr/bin/qemu-aarch64-static "$root/opt/reference/qemu-tcg"
    for engine in tci tcg; do sudo chroot "$root" "/opt/reference/qemu-$engine" --version; done
    curl -fsSL --retry 3 https://nodejs.org/dist/v26.13.1/node-v26.13.1-linux-arm64.tar.xz -o "$work/node.tar.xz"
    echo "89e1853138db51e8b82d3e98ba9c0d3f2956a28e5e55ea1b7e12d25aae92d5dd  $work/node.tar.xz" | sha256sum -c -
    sudo mkdir -p "$root/opt/node"
    sudo tar -xJf "$work/node.tar.xz" --strip-components=1 -C "$root/opt/node"
    PATH="$root/opt/node/bin:$PATH" npm_config_cache="$work/seed-cache" "$root/opt/node/bin/npm" \
        install --global --ignore-scripts --no-audit --no-fund --prefix "$work/seed" nrm@2.1.0
    sudo cp -R "$work/seed-cache" "$root/var/cache/npm-bench"
    sudo install -Dm644 tests/uml/full/python-startup.py "$root/opt/reference/python-startup.py"
    sudo mount -t proc -o ro,nosuid,nodev,noexec proc "$root/proc"
    trap 'sudo umount "$root/proc"' EXIT
    python3 tests/uml/full/linux-user-backends.py "$root"
    ;;
*) exit 2 ;;
esac
