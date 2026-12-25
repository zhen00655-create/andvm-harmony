#!/usr/bin/env python3
"""Summarize the original CLI timings from independent UML boots."""
import csv
import sys
from pathlib import Path
from statistics import median

rows = list(csv.reader(Path(sys.argv[1]).read_text().splitlines(), delimiter="\t"))
print("### ARM64 Linux guest · original npm and nrm\n")
print("Times are seconds. Each install uses a new prefix and the same offline cache. "
      "Round 2 reuses the running guest. Negative changes indicate shorter elapsed time.\n")
print("| Operation | Round within boot | Reference samples | Candidate samples | Change in median |")
print("| --- | ---: | --- | --- | ---: |")
for operation, column in (("npm install (31 packages)", 3), ("nrm -h", 4)):
    for run in ("1", "2"):
        samples = [[float(r[column]) for r in rows if r[0] == engine and r[2] == run]
                   for engine in ("reference", "candidate")]
        before, after = map(median, samples)
        cells = [" / ".join(f"{value:.2f}" for value in group) for group in samples]
        print(f"| {operation} | {run} | {cells[0]} | {cells[1]} | {(after / before - 1):+.1%} |")
