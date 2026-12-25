#!/usr/bin/env bash
set -euo pipefail
sdk=$(realpath "$1")
bash scripts/build-kernarium-blocks.sh "$sdk" "$sdk/libharmosail_blocks.so"
clang++ -std=c++20 -DDARWIN_UML_GUEST_PAGE_SIZE=4096 -I"$sdk/include" -I"$sdk" tests/uml/full/block-entry.cpp -L"$sdk" -lharmosail_blocks -Wl,-rpath,"$sdk" -o "$sdk/test"
"$sdk/test"
