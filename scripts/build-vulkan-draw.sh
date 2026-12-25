#!/usr/bin/env bash
set -euo pipefail
output=${1:?provide the output executable path}
sources=$(cd "$(dirname "$0")/../tests/graphics" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
for stage in vert frag; do
    glslangValidator -V --vn "${stage}_code" "$sources/query.$stage" -o "$build/$stage.h"
done
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -O2 -s -I"$build" "$sources/vulkan-draw.c" -lvulkan -o "$output"
