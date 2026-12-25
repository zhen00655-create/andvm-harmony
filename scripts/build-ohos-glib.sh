#!/usr/bin/env bash
# Build the private static GLib used by libslirp against the phone's libc.
set -euo pipefail
ndk=$(cd "$1" && pwd)
root=$(cd "$(dirname "$0")/.." && pwd)
cache=$root/.work/ohos-network
key=$(printf '%s\n' "$ndk" "$("$ndk/llvm/bin/clang" --version)" "glib-2.80.5-pcre2-10.44-ffi-3.4.6-r1" | shasum | cut -c1-16)
work=$cache/build-$key
stage=$work/prefix
pc=$stage/lib/pkgconfig/glib-2.0.pc
if [[ -f $pc ]]; then echo "$stage"; exit 0; fi
mkdir -p "$work" "$cache/downloads" "$stage/lib/pkgconfig"
exec 3>&1 1>&2
cd "$work"
export PATH="$ndk/build-tools/cmake/bin:/opt/homebrew/bin:/usr/bin:/bin:$PATH"
if ! command -v meson >/dev/null; then
    if [[ ! -x $cache/tools/bin/meson ]]; then
        python3 -m venv "$cache/tools"
        "$cache/tools/bin/pip" install meson==1.9.2 packaging
    fi
    export PATH="$cache/tools/bin:$PATH"
fi
source_archive() {
    local dir=$1 url=$2 hash=$3 archive="$cache/downloads/${2##*/}"
    if [[ ! -f $archive ]]; then
        curl -fLsS --retry 3 "$url" -o "$archive.tmp"
        mv "$archive.tmp" "$archive"
    fi
    echo "$hash  $archive" | shasum -a 256 -c -
    if [[ ! -d $dir ]]; then tar -xf "$archive"; fi
}
source_archive pcre2-10.44 https://github.com/PCRE2Project/pcre2/releases/download/pcre2-10.44/pcre2-10.44.tar.bz2 d34f02e113cf7193a1ebf2770d3ac527088d485d4e047ed10e5d217c6ef5de96
cmake -S pcre2-10.44 -B pcre-build -G Ninja -DCMAKE_TOOLCHAIN_FILE="$ndk/build/cmake/ohos.toolchain.cmake" \
    -DOHOS_ARCH=arm64-v8a -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$stage" \
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DBUILD_SHARED_LIBS=OFF -DPCRE2_BUILD_TESTS=OFF -DPCRE2_BUILD_PCRE2GREP=OFF
cmake --build pcre-build -j 8
cmake --install pcre-build
source_archive libffi-3.4.6 https://github.com/libffi/libffi/releases/download/v3.4.6/libffi-3.4.6.tar.gz b0dea9df23c863a7a50e825440f3ebffabd65df1497108e5d437747843895a4e
cc="$ndk/llvm/bin/clang --target=aarch64-linux-ohos --sysroot=$ndk/sysroot"
if [[ ! -f "$stage/lib/pkgconfig/libffi.pc" ]]; then
    mkdir -p ffi-build
    (cd ffi-build && CC="$cc" AR="$ndk/llvm/bin/llvm-ar" RANLIB="$ndk/llvm/bin/llvm-ranlib" \
        CFLAGS="-O2 -fPIC" ../libffi-3.4.6/configure --host=aarch64-linux-musl --prefix="$stage" --disable-shared --enable-static --disable-docs && make -j8 && make install)
fi
source_archive glib-2.80.5 https://download.gnome.org/sources/glib/2.80/glib-2.80.5.tar.xz 9f23a9de803c695bbfde7e37d6626b18b9a83869689dd79019bf3ae66c3e6771
intl=glib-2.80.5/subprojects/proxy-libintl
if [[ ! -d $intl/.git ]]; then
    git -c advice.detachedHead=false clone --depth 1 --branch 0.4 https://github.com/frida/proxy-libintl.git "$intl"
fi
[[ $(git -C "$intl" rev-parse HEAD) == c03e1a74b17fa7ec467e110130775409e4828a4c ]]
cat > cross.ini <<CROSS
[binaries]
c = ['$ndk/llvm/bin/clang', '--target=aarch64-linux-ohos', '--sysroot=$ndk/sysroot']
cpp = ['$ndk/llvm/bin/clang++', '--target=aarch64-linux-ohos', '--sysroot=$ndk/sysroot']
ar = '$ndk/llvm/bin/llvm-ar'
strip = '$ndk/llvm/bin/llvm-strip'
pkg-config = 'pkg-config'
[properties]
needs_exe_wrapper = true
[host_machine]
system = 'linux'
cpu_family = 'aarch64'
cpu = 'aarch64'
endian = 'little'
[built-in options]
c_args = ['-ffunction-sections', '-fdata-sections']
CROSS
export PKG_CONFIG_LIBDIR="$stage/lib/pkgconfig"
unset PKG_CONFIG_PATH
meson setup glib-build glib-2.80.5 --cross-file cross.ini --buildtype=release --default-library=static \
    --prefix="$stage" --libdir=lib --wrap-mode=nodownload -Dtests=false -Dnls=disabled \
    -Dintrospection=disabled -Dselinux=disabled -Dlibmount=disabled -Dsysprof=disabled \
    -Dxattr=false -Ddtrace=false -Dsystemtap=false -Dlibelf=disabled
ninja -C glib-build -j8 glib/libglib-2.0.a subprojects/proxy-libintl/libintl.a
cat > "$pc.tmp" <<PC
Name: GLib
Description: OHOS static GLib
Version: 2.80.5
Cflags: -I"$work/glib-2.80.5/glib" -I"$work/glib-2.80.5" -I"$work/glib-build" -I"$work/glib-build/glib"
Libs: "$work/glib-build/glib/libglib-2.0.a" -L"$stage/lib" -lpcre2-8 "$work/glib-build/subprojects/proxy-libintl/libintl.a"
PC
mv "$pc.tmp" "$pc"
echo "$stage" >&3
