"""Compare full CLI commands on the runner Linux ABI, with identical Debian files."""
from pathlib import Path
from statistics import median
from time import monotonic
import os
import re
import subprocess
import sys

root = Path(sys.argv[1])
npm = "/opt/node/lib/node_modules/npm/bin/npm-cli.js"
node = "/opt/node/bin/node"
guest = ["chroot", str(root), "/usr/bin/env", "-i", "HOME=/root",
         "PATH=/opt/node/bin:/usr/bin:/bin", "npm_config_cache=/var/cache/npm-bench",
         "npm_config_offline=true", "npm_config_update_notifier=false"]
engines = {"native": [], "tcg": ["/opt/reference/qemu-tcg", "-cpu", "cortex-a72"],
           "tci": ["/opt/reference/qemu-tci", "-cpu", "cortex-a72"]}


def measure(engine, argv, expected, audit=False):
    command = ["sudo"]
    trace = root.parent / "children.trace"
    if audit:
        command += ["strace", "-f", "-qq", "-s", "200", "-e", "trace=execve,execveat", "-o", str(trace)]
    command += guest + engines[engine] + argv
    start = monotonic()
    result = subprocess.run(command, text=True, capture_output=True, timeout=240)
    elapsed = monotonic() - start
    if result.returncode or expected not in result.stdout:
        raise RuntimeError(f"{engine} rc={result.returncode}: {result.stderr[-1800:]} {result.stdout[-500:]}")
    if audit:
        # A successful host exec after the emulator was started would otherwise
        # let a same-ISA child silently escape translation on this runner.
        lines = [x for x in trace.read_text().splitlines() if re.search(r'= 0$', x)]
        begins = [i for i, x in enumerate(lines) if 'execve("' + engines[engine][0] + '"' in x]
        if len(begins) != 1 or begins[0] != len(lines)-1:
            raise RuntimeError(f"unexpected translated process tree: {lines}")
    return elapsed


results = {engine: [] for engine in engines}
for trial, order in enumerate((("native", "tci", "tcg"), ("tcg", "native", "tci"),
                               ("tci", "tcg", "native")), 1):
    for engine in order:
        prefix = f"/tmp/{engine}-{trial}"
        install = [node, npm, "install", "--offline", "--global", "--prefix", prefix, "nrm@2.1.0"]
        help_cmd = [node, prefix + "/bin/nrm", "-h"]
        times = (measure(engine, install, "added 31 packages"), measure(engine, help_cmd, "--help"),
                 measure(engine, ["/usr/bin/python3", "-I", "/opt/reference/python-startup.py"],
                         "digest a2babe48f10e34b186be50abf38ce3a5df7047ebea82e5632e32afe921e3cbb0"))
        results[engine].append(times)
        print("LINUX_USER", trial, engine, *(f"{n:.3f}" for n in times), flush=True)
        if trial == 1 and engine != "native":
            trace_install = list(install)
            trace_install[trace_install.index(prefix)] += "-audit"
            measure(engine, trace_install, "added 31 packages", audit=True)
            measure(engine, help_cmd, "--help", audit=True)

with open(os.environ["GITHUB_STEP_SUMMARY"], "a") as out:
    print("### Linux host syscall ABI, same Debian files\n", file=out)
    print("| Backend | Offline npm (s) | Original nrm help (s) | Python (s) |", file=out)
    print("| --- | ---: | ---: | ---: |", file=out)
    for engine, rows in results.items():
        print("|", engine, "|", " | ".join(f"{median(x):.3f}" for x in zip(*rows)), "|", file=out)
