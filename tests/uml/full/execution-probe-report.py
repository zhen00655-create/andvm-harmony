from collections import defaultdict
from pathlib import Path
from statistics import median
import re
import sys

work = Path(sys.argv[1])
native = [line.split() for line in (work / "native-probe").read_text().splitlines()]
assert len(native) == 5 and all(len(row) == 7 and row[0] == "HS_PROBE" for row in native)
digest, cursor = native[0][2:4]
groups = defaultdict(list)
for row in native:
    assert row[2:4] == [digest, cursor]
    groups["native"].append(list(map(int, row[4:])))
modes = sys.argv[2:] or ["off", "on", "on", "off"]
assert modes == ["off", "on", "on", "off"] or any(
    modes == ["normal", policy, policy, "normal"] for policy in ("wide", "adaptive", "resume", "continued", "loop"))
for i, mode in enumerate(modes):
    serial = (work / f"tier-{i}.txt").read_text()
    assert re.search(r"^HS_FINISHED$", serial, re.M)
    rows = re.findall(r"^HS_TIER (sealed|copy) ([0-9a-f]+) (\d+) (\d+) (\d+) (\d+) (\d+)$", serial, re.M)
    assert [r[0] for r in rows] == ["sealed", "copy", "copy", "sealed"]
    for image, found, index, math, load, calls, entries in rows:
        assert (found, index) == (digest, cursor)
        assert (int(entries) > 0) == (image == "sealed" and mode != "off"), (i, image, entries)
        groups[f"{image}-aot-{mode}"].append([int(math), int(load), int(calls)])
for group, values in groups.items():
    assert all(min(v) > 0 for v in values)
    times = [median(v[k] for v in values)/1e6 for k in range(3)]
    print("TIER_MEDIAN", group, "trials", len(values), "math_ms %.3f load_ms %.3f syscall_ms %.3f" % tuple(times))
