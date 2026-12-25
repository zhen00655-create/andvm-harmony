#!/usr/bin/env bash
# Decrypt the ARM64 Actions artifact into a complete AndVMHarmony-unsigned.hap.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
run_id=${1:?GitHub Actions run ID required}
out=${2:-$root/.work/phone-hap}
cert=$root/.local/transfer/cert.pem
key=$root/.local/transfer/key.pem
[[ -f "$cert" && -f "$key" ]] || { echo 'Missing .local/transfer/{cert,key}.pem' >&2; exit 1; }
mkdir -p "$out"
gh run download "$run_id" -n harmosail-unsigned-hap-sealed -D "$out"
openssl cms -decrypt -binary -inform DER -in "$out/phone-hap.cms" \
  -recip "$cert" -inkey "$key" -out "$out/AndVMHarmony-unsigned.hap"
sha256sum "$out/AndVMHarmony-unsigned.hap"
echo "Ready: $out/AndVMHarmony-unsigned.hap"
