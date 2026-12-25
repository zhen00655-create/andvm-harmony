#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Install the pinned upstream application into a newly built Debian root.
set -euo pipefail
root=$(realpath "$1")
repo=$(cd "$(dirname "$0")/.." && pwd)
prefix="$root/opt/harmosail/harness"
mkdir -p "$prefix" "$root/tmp/harmosail-npm"
cp "$repo/third_party/dsh/"{package.json,package-lock.json,LICENSE-DSH} "$prefix/"
# Do not pass CI credentials into third-party install scripts.
env -i PATH="$root/usr/local/lib/nodejs/bin:/usr/bin:/bin" HOME="$root/tmp/harmosail-npm" \
    npm_config_cache="$root/tmp/harmosail-npm/cache" \
    "$root/usr/local/lib/nodejs/bin/npm" ci --prefix "$prefix" --no-audit --no-fund
python3 "$repo/scripts/harness-notices.py" "$prefix"
rm -rf "$root/tmp/harmosail-npm"
mkdir -p "$root/usr/local/bin"
cat > "$root/usr/local/bin/dsh" <<'WRAPPER'
#!/bin/sh
exec /usr/local/bin/node /opt/harmosail/harness/node_modules/@deepseek-ai/dsh/lib/bin.js "$@"
WRAPPER
chmod 755 "$root/usr/local/bin/dsh"
