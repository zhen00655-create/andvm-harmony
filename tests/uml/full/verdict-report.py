#!/usr/bin/env python3
"""Report only unprofiled fresh-boot measurements in runner order."""
import json
import os
import re
import sys
from pathlib import Path
from statistics import median

text = Path(sys.argv[1]).read_text()
study = sys.argv[2] if len(sys.argv) > 2 else "VERDICT"
if study == "VERDICT":
    arms = ["512", "16384"]
    labels = ["512 slots", "16,384 slots"]
    key = "slots"
    title = "Immutable-page verdict cache"
elif study == "DECODER":
    arms = ["reference", "candidate"]
    labels = ["Reference EL0", "Candidate EL0"]
    key = "engine"
    title = os.getenv("HARMOSAIL_DECODER_TITLE", "ARM64 userspace decoder")
else:
    raise SystemExit(f"Unknown comparison: {study}")
rows = re.findall(rf"^{study} timing trial=(\d+) {key}=(\w+) install=([\d.]+) help=([\d.]+)$", text, re.M)
if study == "DECODER" and os.getenv("HARMOSAIL_DECODER_EXPERIMENT") == "shipping-load-chains":
    arms = ["reference", "grouped", "candidate"]
    expected = [arms[i] for i in (0,1,2, 1,2,0, 2,0,1, 2,1,0, 0,2,1, 1,0,2)]
    def triplets(samples, metrics):
        if [(int(t), arm) for t, arm, *_ in samples] != list(enumerate(expected, 3)):
            raise SystemExit("Missing or out-of-order load-chain triplets")
        for i, metric in enumerate(metrics, 2):
            groups = [[float(row[i]) for row in samples if row[1] == arm] for arm in arms]
            cells = [f"{median(group):.3f}" for group in groups]
            comparisons = []
            for first, second in ((0, 1), (1, 2), (0, 2)):
                ratios = [b / a - 1 for a, b in zip(groups[first], groups[second])]
                comparisons.append(f"{median(ratios):+.1%} ({sum(r < 0 for r in ratios)}/6 faster)")
            print("| " + " | ".join([metric, *cells, *comparisons]) + " |")
    print("### Consecutive scalar reads on ARM64\n")
    print("Fresh Debian overlays, all six orderings. Medians in seconds. "
          "Relative changes compare commands within a triplet.\n")
    print("| Command | Default | Grouped | Grouped + page reuse | Grouping | Incremental reuse | Combined |")
    print("| --- | ---: | ---: | ---: | ---: | ---: | ---: |")
    triplets(rows, ["npm install (31 packages)", "nrm -h"])
    if os.getenv("HARMOSAIL_VERIFY_CLI_MIX") == "1":
        warm = re.findall(r"^CLI_MIX timing trial=(\d+) engine=(\w+) warm_install=([\d.]+) warm_help=([\d.]+) python=([\d.]+)$", text, re.M)
        triplets(warm, ["Second install", "Second help", "Python"])
    cpu = re.findall(r"^CLI_CPU trial=(\d+) engine=(\w+) install=([\d.]+) help=([\d.]+)$", text, re.M)
    triplets(cpu, ["Install child CPU", "Help child CPU"])
    sys.exit()
expected = [arms[i] for i in (0, 1, 1, 0, 1, 0, 0, 1)]
if [(int(row[0]), row[1]) for row in rows] != list(enumerate(expected, 3)):
    raise SystemExit("Missing or out-of-order unprofiled boots")

print(f"### {title} · Debian CLI timings\n")
probe = ("The candidate Node probe had zero signed entries. The reference probe entered signed code."
         if os.getenv("HARMOSAIL_COMPARE_PURE") == "1" else "Each Node probe confirmed AOT execution.")
if os.getenv("HARMOSAIL_DECODER_EXPERIMENT") == "nvm-backing":
    labels = ["Writable nvm binary", "Immutable nvm binary"]
    probe = "The same Node executable at the same nvm path was verified to enter AOT only on the immutable lower filesystem."
if os.getenv("HARMOSAIL_DECODER_EXPERIMENT") == "nvm-signed":
    labels = ["Node AOT off", "Node AOT on"]
    probe = "Both arms use the same immutable nvm executable. The Node-only AOT pack was active exclusively in the candidate."
packs = ("two verified AOT window sizes" if os.getenv("HARMOSAIL_COMPARE_WINDOW", "0") != "0" else "the same AOT pack")
if os.getenv("HARMOSAIL_COMPARE_HINTS") == "1":
    packs = "two separately verified AOT hint policies"
if os.getenv("HARMOSAIL_COMPARE_SHA512") == "1":
    packs = "two verified SHA-512 policies"
if os.getenv("HARMOSAIL_DECODER_EXPERIMENT") == "cxx-aot":
    packs = "matched packs differing only in coverage of libstdc++"
if os.getenv("HARMOSAIL_DECODER_EXPERIMENT") == "shipping-cli-libraries":
    packs = "two signed packs that differ in coverage of the DSOs initialized by the original CLIs"
print(f"Each boot starts with an empty writable overlay and uses {packs}. "
      "Samples are in seconds. " + probe + "\n")
print(f"| CLI | {labels[0]} | {labels[1]} | Median change | Faster pairs | Median paired change |")
print("| --- | --- | --- | ---: | ---: | ---: |")



def show_measurements(samples, columns):
    for column, label in columns:
        groups = [[float(row[column]) for row in samples if row[1] == arm] for arm in arms]
        change = median(groups[1]) / median(groups[0]) - 1
        cells = [" / ".join(f"{sample:.2f}" for sample in group) for group in groups]
        ratios = []
        for index in range(0, len(samples), 2):
            pair = {row[1]: float(row[column]) for row in samples[index:index+2]}
            ratios.append(pair[arms[1]] / pair[arms[0]] - 1)
        faster = sum(ratio < 0 for ratio in ratios)
        print(f"| {label} | {cells[0]} | {cells[1]} | {change:+.1%} | "
              f"{faster}/{len(ratios)} | {median(ratios):+.1%} |")


show_measurements(rows, [(2, "npm install (31 packages)"), (3, "nrm -h")])
if os.getenv("HARMOSAIL_VERIFY_CLI_MIX") == "1":
    warm = re.findall(r"^CLI_MIX timing trial=(\d+) engine=(\w+) warm_install=([\d.]+) warm_help=([\d.]+) python=([\d.]+)$", text, re.M)
    if [(int(row[0]), row[1]) for row in warm] != list(enumerate(expected, 3)):
        raise SystemExit("Missing unprofiled warm CLI or Python measurements")
    show_measurements(warm, [(2, "Second npm install, fresh prefix"), (3, "Help from second install"),
                             (4, "CPython imports and digest")])


# The parallel workflow publishes only these numeric measurements.
if dest := os.getenv("HARMOSAIL_MATRIX_RESULT"):
    measurements = {}
    for i, metric in ((2, "install"), (3, "help")):
        measurements[metric] = {
            arm: median(float(row[i]) for row in rows if row[1] == arm)
            for arm in arms
        }
    record = {"study": title, "repeat": os.environ["HARMOSAIL_MATRIX_REPEAT"],
              "measurements": measurements}
    Path(dest).write_text(json.dumps(record) + "\n")
