#!/usr/bin/env bash
# Export immutable inputs into a new directory, leaving the caller's checkouts intact.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
upstream=${1:?Kernarium checkout required}
fex=${2:?FEX checkout required}
destination=${3:?new output directory required}
revision=9bda5e83127a1d56970eabe15f68be02083cfc22
math_revision=14c92681f4d62cf84d901460e0358de09c8847a7
mkdir "$destination"
destination=$(cd "$destination" && pwd)
git -C "$upstream" archive "$revision" darwin/cpu darwin/memory darwin/platform darwin/include \
    tests/unit/require tests/unit/x86_64/x86_64_flat_memory.hpp \
    tests/unit/x86_64/x86_64_gadget_body_tests.cpp dependencies/patches/fex |
    tar -x -C "$destination"
patch -s -d "$destination" -p1 < "$root/kernel/uml/x86/posix-engine.patch"
mkdir "$destination/math"
git -C "$fex" archive "$math_revision" External/SoftFloat-3e External/cephes | tar -x -C "$destination/math"
git -C "$destination/math" init -q
series="$destination/dependencies/patches/fex"
while IFS=$'\t' read -r record name; do
    if [[ $record == patch ]] && grep -Eq '^diff --git a/External/(SoftFloat-3e|cephes)/' "$series/$name"; then
        git -C "$destination/math" apply --whitespace=nowarn \
            --include='External/SoftFloat-3e/**' --include='External/cephes/**' "$series/$name"
    fi
done < "$series/series.tsv"
