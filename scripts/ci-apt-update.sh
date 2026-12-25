#!/usr/bin/env bash
# Refresh the disposable workflow runner. Ubuntu publishes the same signed
# ARM64 suites on its snapshot service when a live mirror is mid-sync.
set -euo pipefail
options=(-o Acquire::Languages=none -o Acquire::Retries=3)
if sudo apt-get "${options[@]}" update -qq; then exit 0; fi
[[ ${GITHUB_ACTIONS:-} == true && $(dpkg --print-architecture) == arm64 ]]
snapshot="https://snapshot.ubuntu.com/ubuntu/$(date -u -d yesterday +%Y%m%d)T000000Z/"
source_file=/etc/apt/sources.list.d/ubuntu.sources
grep -Eq '^URIs: https?://ports\.ubuntu\.com/ubuntu-ports/?$' "$source_file"
sudo sed -i -E "s|^URIs: https?://ports\.ubuntu\.com/ubuntu-ports/?$|URIs: $snapshot|" "$source_file"
echo "Using the previous UTC day's signed Ubuntu snapshot for ARM64 packages"
sudo apt-get "${options[@]}" update -qq
