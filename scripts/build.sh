#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
mode=${1:-debug-hap}
case "$mode" in
    debug-hap) ;;
    release-app) python3 scripts/check-release-app.py --source-only ;;
    *) echo 'Usage: scripts/build.sh [debug-hap|release-app]' >&2; exit 2 ;;
esac
studio=${DEVECO_HOME:-/Applications/DevEco-Studio.app/Contents}
export DEVECO_SDK_HOME=${DEVECO_SDK_HOME:-$studio/sdk}
if [ -x "$studio/bin/hvigorw" ]; then
    export PATH="$studio/bin:$studio/tool/node/bin:$PATH"
else
    export PATH="$studio/tools/node/bin:$studio/tools/ohpm/bin:$studio/tools/hvigor/bin:$PATH"
fi
python3 scripts/prepare-image.py
ohpm install
if [ "$mode" = release-app ]; then
    rm -f build/outputs/default/HarmoSail.app build/outputs/default/HarmoSail-unsigned.app
    hvigorw --mode project -p product=default -p buildMode=release assembleApp --no-daemon
    python3 scripts/check-release-app.py build/outputs/default/HarmoSail-unsigned.app
    if [ -f build/outputs/default/HarmoSail.app ]; then
        python3 scripts/check-release-app.py build/outputs/default/HarmoSail.app
    fi
else
    hvigorw --mode module -p product=default -p module=entry@default -p buildMode=debug assembleHap --no-daemon
fi
