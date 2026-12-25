#!/usr/bin/env bash
set -euo pipefail
sdk=$1
work=$2
up=$3
src=$work/libslirp
mkdir -p "$src" "$sdk/net"
revision=ce12dcddf710a71dc0de6450ec95edbadf8e9f66
url=https://gitlab.freedesktop.org/slirp/libslirp/-/archive/$revision/libslirp-$revision.tar.gz
verified=0
for attempt in 1 2 3 4 5; do
    if curl -fsSL --retry 5 --retry-all-errors --connect-timeout 20 "$url" -o "$work/libslirp.tar.gz" && \
       echo "8980b037e16d9964b87945298568d4266bf6b8b7ea5a6eb28ce1b09112a38056  $work/libslirp.tar.gz" | sha256sum -c -; then
        verified=1
        break
    fi
    echo "libslirp download attempt $attempt failed checksum, retrying" >&2
    sleep $((attempt * 3))
done
if [[ $verified != 1 ]]; then
    echo "Unable to download a verified libslirp tarball" >&2
    exit 1
fi
tar -xzf "$work/libslirp.tar.gz" --strip-components=1 -C "$src"
while IFS=$'\t' read -r kind patch; do
    if [[ $kind == patch ]]; then
        git -C "$src" apply "$up/dependencies/patches/libslirp/$patch"
    fi
done < "$up/dependencies/patches/libslirp/series.tsv"
git -C "$src" apply "$(realpath "$(dirname "$0")/../kernel/uml/full/network/mtu.patch")"
cp -R "$src/src" "$sdk/net/"
cp "$src/LICENSE" "$src/COPYRIGHT" "$sdk/net/"
sed -e 's/@SLIRP_MAJOR_VERSION@/4/g;s/@SLIRP_MINOR_VERSION@/9/g;s/@SLIRP_MICRO_VERSION@/7/g;s/@SLIRP_VERSION_STRING@/"4.9.7"/g' \
    "$src/src/libslirp-version.h.in" > "$sdk/net/src/libslirp-version.h"
# The OHOS target obtains the DNS server for the active phone network.
python3 - "$sdk/net/src/slirp.c" <<'PY'
from pathlib import Path
import sys
p = Path(sys.argv[1])
s = p.read_text()
key = '    static struct stat dns_addr_stat;'
assert s.count(key) == 1
p.write_text(s.replace(key, '#ifdef HARMOSAIL_OHOS\n    extern int harmosail_network_dns(struct in_addr *, uint16_t *);\n    return harmosail_network_dns(pdns_addr, pdns_port);\n#endif\n' + key))
PY
cp "$(dirname "$0")"/../kernel/uml/full/network/*.c "$sdk/net/"
