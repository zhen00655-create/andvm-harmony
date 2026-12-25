"""Time the unmodified CLIs on the runner CPU, in a disposable Debian root."""
import os
from pathlib import Path
import subprocess
import sys
from time import monotonic

root = sys.argv[1]
guest = ["sudo", "chroot", root, "/usr/bin/env", "-i",
         "PATH=/opt/node/bin:/usr/bin:/bin", "HOME=/root",
         "npm_config_cache=/var/cache/npm-bench", "npm_config_offline=true",
         "npm_config_update_notifier=false"]


def measure(command, expected):
    start = monotonic()
    output = subprocess.check_output(guest + command, text=True)
    elapsed = monotonic() - start
    if expected not in output:
        raise RuntimeError(f"Unexpected output from {command[0]}")
    return elapsed


summary = []
for trial in (1, 2):
    prefix = f"/tmp/native-{trial}"
    install = measure(["npm", "install", "--offline", "--global", "--prefix", prefix, "nrm@2.1.0"],
                      "added 31 packages")
    help_time = measure([f"{prefix}/bin/nrm", "-h"], "--help")
    python_time = measure(["python3", "-I", "/usr/local/lib/harmosail/python-startup.py"],
                          "digest a2babe48f10e34b186be50abf38ce3a5df7047ebea82e5632e32afe921e3cbb0")
    print(f"Native Debian trial={trial} install={install:.3f} help={help_time:.3f} python={python_time:.3f}")
    summary.append(f"| {trial} | {install:.3f} | {help_time:.3f} | {python_time:.3f} |")

if dest := os.getenv("GITHUB_STEP_SUMMARY"):
    with Path(dest).open("a") as out:
        print("### Native runner CPU, identical Debian files\n", file=out)
        print("Times include a fresh chroot invocation per command.\n", file=out)
        print("| Trial | npm install (s) | nrm -h (s) | CPython (s) |", file=out)
        print("| --- | ---: | ---: | ---: |", *summary, sep="\n", file=out)
