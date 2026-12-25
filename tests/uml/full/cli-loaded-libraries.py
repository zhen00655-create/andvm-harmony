"""Collect DSOs initialized by the original CLIs in a disposable native Debian copy."""
from pathlib import Path
import re
import subprocess
import sys

root, base, output = map(Path, sys.argv[1:])
prefix = "/tmp/aot-dependencies"
env = ["sudo", "chroot", str(root), "/usr/bin/env", "-i", "HOME=/root", "LD_DEBUG=libs",
       "PATH=/opt/node/bin:/usr/bin:/bin", "npm_config_cache=/var/cache/npm-bench",
       "npm_config_offline=true", "npm_config_update_notifier=false"]
commands = [(["npm", "install", "--offline", "--global", "--prefix", prefix, "nrm@2.1.0"], "added 31 packages"),
            ([prefix + "/bin/nrm", "-h"], "--help"),
            (["python3", "-I", "/usr/local/lib/harmosail/python-startup.py"],
             "a2babe48f10e34b186be50abf38ce3a5df7047ebea82e5632e32afe921e3cbb0")]
names = set(base.read_text().splitlines())
for command, expected in commands:
    done = subprocess.run(env + command, capture_output=True, text=True, check=True)
    if expected not in done.stdout:
        raise ValueError(command[0])
    paths = sorted(set(re.findall(r"calling init:\s*(/[^\s]+)", done.stderr)))
    if not paths:
        raise ValueError("no shared object initialization events for " + command[0])
    # Resolve /lib and SONAME symlinks inside the guest filesystem.
    canonical = subprocess.check_output(["sudo", "chroot", str(root), "/usr/bin/realpath", "-e", *paths], text=True)
    for path in canonical.splitlines():
        names.add(path.lstrip("/"))
added = names - set(base.read_text().splitlines())
if not any("libstdc++" in name for name in added) or len(added) < 2:
    raise RuntimeError(f"expected additional Debian DSOs, got {sorted(added)}")
for name in sorted(added):
    print("AOT_EXTRA_LIBRARY", name)
output.write_text("\n".join(sorted(names))+"\n")
