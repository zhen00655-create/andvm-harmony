#!/usr/bin/env bash
# Native Ubuntu ARM64 comparison with external CPU sampling of the public Node ELF.
set -euo pipefail
source tests/uml/full/perf-phase.sh
prepare_perf
report="$PWD/tests/uml/full/native-scanner-report.py"
work=$(mktemp -d "$RUNNER_TEMP/native-scanner.XXXXXXXX")
cd "$work"
curl -fsSL --retry 3 https://nodejs.org/dist/v26.13.1/node-v26.13.1-linux-arm64.tar.xz -o node.tar.xz
echo '89e1853138db51e8b82d3e98ba9c0d3f2956a28e5e55ea1b7e12d25aae92d5dd  node.tar.xz' | sha256sum -c -
mkdir node
tar -xJf node.tar.xz --strip-components=1 -C node
export PATH="$work/node/bin:$PATH" npm_config_cache="$work/cache" npm_config_update_notifier=false
npm install --global --no-audit --no-fund --ignore-scripts --prefix "$work/seed" nrm@2.1.0
export npm_config_offline=true
# Repeat the original short commands to collect enough samples. Check each
# result inside the wrapper. Wall-time promotion uses the uninstrumented guest.
case "$1" in
    install) command='for i in {1..8}; do npm install --offline --global --prefix "$PWD/trial-$i" nrm@2.1.0 > output && grep -q "added 31 packages" output || exit 1; done' ;;
    help) command='for i in {1..32}; do "$PWD/seed/bin/nrm" -h > output && grep -q -- "--help" output || exit 1; done' ;;
    *) exit 2 ;;
esac
# Run the collector with the runner's perf permission. Keep the measured
# command and its cache owned by the ordinary runner account.
sudo "$perf" record -F 997 -e cpu-clock:u --user-callchains --call-graph fp -o samples -- \
    sudo -u "$(id -un)" env PATH="$PATH" npm_config_cache="$npm_config_cache" \
        npm_config_offline=true npm_config_update_notifier=false bash -c "$command"
sudo chown "$(id -u):$(id -g)" samples
python3 "$report" samples "$PWD/node/bin/node" "$1"
