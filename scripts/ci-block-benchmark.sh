#!/usr/bin/env bash
# Repeat just the interpreter experiment on a previously verified kernel SDK.
set -euo pipefail
umask 077
build="$RUNNER_TEMP/uml"
mkdir -p "$build/artifact"
[[ $BENCH_SDK =~ ^([0-9]+):([a-f0-9]{64})$ ]]
artifact_id=${BASH_REMATCH[1]}
digest=${BASH_REMATCH[2]}
gh api "repos/$GITHUB_REPOSITORY/actions/artifacts/$artifact_id/zip" > "$build/input.zip"
echo "$digest  $build/input.zip" | sha256sum -c -
unzip -p "$build/input.zip" uml-sdk.cms > "$build/input.cms"
# The job receives only this artifact's AES key. The RSA recipient key and
# the HarmonyOS developer signing key stay on the signing machine.
/usr/bin/python3 - "$build/input.cms" <<'PY' | tar xz -C "$build/artifact"
from asn1crypto import cms
from cryptography.hazmat.primitives import padding
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
from pathlib import Path
import os, sys
content = cms.ContentInfo.load(Path(sys.argv[1]).read_bytes())['content']['encrypted_content_info']
scheme = content['content_encryption_algorithm']
assert scheme['algorithm'].native == 'aes256_cbc'
cipher = Cipher(algorithms.AES(bytes.fromhex(os.environ['BENCH_KEY'])), modes.CBC(scheme['parameters'].native))
decrypt = cipher.decryptor()
unpad = padding.PKCS7(128).unpadder()
sys.stdout.buffer.write(unpad.update(decrypt.update(content['encrypted_content'].native) + decrypt.finalize()) + unpad.finalize())
PY
unset BENCH_KEY GH_TOKEN
(cd "$build/artifact" && sha256sum -c --quiet SHA256SUMS)
sdk="$build/artifact/full/sdk"
port="$sdk/src/arch/um/os-Harmony"
if [[ ${HARMOSAIL_DECODER_EXPERIMENT:-} == sdk-frame-history ]]; then
    mkdir "$build/artifact/full/legacy-frame"
    cp "$port"/{vm.c,code_stamp.c,code_stamp.h} "$build/artifact/full/legacy-frame/"
fi
# The signed device build refreshes these host units when using a sealed
# kernel SDK. Use the same source here, even when the SDK predates a fix.
cp kernel/uml/full/port/carrier.c "$port/"
if [[ -f "$port/code_stamp.c" || ${HARMOSAIL_DEBIAN_ONLY:-0} == 1 ]]; then
    for unit in vm.c code_stamp.c code_stamp.h; do
        test -f "$port/$unit"
        cp "kernel/uml/full/port/$unit" "$port/$unit"
    done
    cc -O2 -pthread -I"$port" tests/uml/full/code-stamp.c "$port/code_stamp.c" -o "$build/check-sdk-stamps"
    "$build/check-sdk-stamps"
    cc -O2 -pthread -DHARMOSAIL_ASSOCIATIVE_FRAMES -I"$port" tests/uml/full/code-stamp.c "$port/code_stamp.c" -o "$build/check-frame-ways"
    "$build/check-frame-ways"
    cc -O2 -pthread -DHARMOSAIL_ASSOCIATIVE_FRAMES -DHARMOSAIL_ASSOCIATIVE_BINDINGS -I"$port" \
        tests/uml/full/code-stamp.c "$port/code_stamp.c" -o "$build/check-binding-ways"
    "$build/check-binding-ways"
    sha256sum "$port"/{vm.c,code_stamp.c,code_stamp.h}
fi
scripts/prepare-uml-el0.sh "$sdk"
python3 scripts/prepare-kernarium-blocks.py upstream "$sdk/blocks"
if [[ ${HARMOSAIL_STAGE_PHONE:-0} == 1 ]]; then
    echo "harmosail-blocks=$(git rev-parse HEAD)" >> "$build/artifact/source.txt"
    (cd "$build/artifact" && find . -type f ! -name SHA256SUMS -print0 | sort -z | xargs -0 sha256sum > SHA256SUMS)
    exit 0
fi
if [[ ${HARMOSAIL_DEBIAN_ONLY:-0} == 1 && ${HARMOSAIL_CPU_PROFILE:-0} == 1 ]]; then
    cc tests/uml/full/phase-profile-test.c -ldl -pthread -o "$build/check-phase-stream"
    "$build/check-phase-stream" > "$build/check-phase.log" 2>&1
    grep -qx 'HS_HASHES install.cpu 22' "$build/check-phase.log"
    grep -qx 'HS_HASHES help.cpu 22' "$build/check-phase.log"
fi
cc -I kernel/uml/full/port tests/uml/full/runner.c -ldl -o "$build/run-full"
# The EROFS job links the same kernel once its matched AOT pack exists.
if [[ ${HARMOSAIL_DEBIAN_ONLY:-0} == 1 ]]; then exit 0; fi
python3 scripts/link-uml-target.py "$sdk" "$build/libharmosail_linux.so"
tests/uml/full/npm-install.sh "$build" reference-source
