"""Summarize diagnostic AOT exits inside each guest console phase."""
from collections import Counter
from pathlib import Path
import re
import sys

sys.path.insert(0, sys.argv[2])
from a64decode import Decoder

decoder = Decoder()
reasons = {"install": Counter(), "help": Counter()}
steps = {"install": Counter(), "help": Counter()}
shapes = {"install": Counter(), "help": Counter()}
encodings = {phase: Counter() for phase in reasons}
frames = {phase: Counter() for phase in reasons}
uncharged = Counter()
phase = None
log = Path(sys.argv[1]).read_text()
assert re.search(r"^HS_FINISHED$", log, re.M) and re.search(r"^HS_AOT_NPM ", log, re.M)
for line in log.splitlines():
    if line in ("HS_PHASE_INSTALL", "HS_PHASE_HELP", "HS_PHASE_DONE"):
        phase = {"HS_PHASE_INSTALL": "install", "HS_PHASE_HELP": "help"}.get(line)
        continue
    frame = re.fullmatch(r"HS_FRAME (hit|no_live_binding|different_mapping|different_backing|expired_frame|frame_without_proof|frame_slot_conflict|renewed_frame|no_backing)", line)
    if phase and frame:
        frames[phase][frame[1]] += 1
    adjacent = re.fullmatch(r"HS_EXCLUSIVE((?: [0-9a-f]{8}){5})", line)
    if phase and adjacent:
        encodings[phase][adjacent[1].strip()] += 1
        decoded = [decoder.decode(int(word, 16)) for word in adjacent[1].split()]
        shapes[phase][tuple(e.mnemonic if e else "?" for e in decoded)] += 1
    sample = re.fullmatch(r"HS_AOT_EXIT (\d+) (\d+) ([0-9a-f]{8}|-)", line)
    if phase is None or not sample:
        continue
    reason, budget, word = sample.groups()
    reasons[phase][int(reason)] += 1
    if reason == "2" and budget == "0": uncharged[phase] += 1
    if reason == "2":
        encoding = decoder.decode(int(word, 16)) if word != "-" else None
        name = (encoding.mnemonic if encoding else ("different-page" if word == "-" else "unknown-encoding"))
        steps[phase][name] += 1
# The serial console and host sampler share a stream. CRCRLF, blank
# lines and sampling records can separate any two guest output lines.
snapshots = []
fields = None
tag = None
for line in log.splitlines():
    if line.startswith("HS_COVERAGE "):
        tag = line.split()[-1]
        fields = None
    elif tag and line.startswith("workload "):
        fields = line.split(maxsplit=1)[1]
    elif tag and fields and re.fullmatch(r"node(?: +[0-9]+)+ *", line):
        snapshots.append((tag, fields, line.split(maxsplit=1)[1]))
        tag = None
assert [s[0] for s in snapshots] == ["start", "installed", "finished"], [
    line[:220] for line in log.splitlines() if line.startswith(("HS_COVERAGE", "workload ", "node "))
]
for phase, before, after in zip(("install", "help"), snapshots, snapshots[1:]):
    assert before[1] == after[1]
    keys = before[1].split()
    left, right = (list(map(int, s[2].split())) for s in (before, after))
    assert len(keys) == len(left) == len(right)
    changes = {name: b-a for name, a, b in zip(keys, left, right)}
    assert min(changes.values()) >= 0 and changes["native_progress"] > 0
    print("NODE_COVERAGE", phase, changes)
for phase in reasons:
    assert sum(reasons[phase].values()) > 0 and sum(steps[phase].values()) > 0, phase
    print("AOT_EXIT", phase, dict(reasons[phase]))
    print("AOT_STEP", phase, steps[phase].most_common(16))
    print("AOT_UNCHARGED_STEP", phase, uncharged[phase], "of", sum(steps[phase].values()))
    print("AOT_EXCLUSIVE_WORDS", phase, sum(shapes[phase].values()), shapes[phase].most_common(10))
    print("AOT_EXCLUSIVE_ENCODINGS", phase, encodings[phase].most_common(12))
    if frames[phase]: print("PAGE_PROOF", phase, dict(frames[phase]))
