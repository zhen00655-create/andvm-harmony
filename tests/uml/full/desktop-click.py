#!/usr/bin/env python3
"""Observe left clicks on Kernarium Mouse and CPU use of the Linux desktop.

Run as root inside the guest. The evdev timestamp and the sample timestamp
use CLOCK_MONOTONIC. A scheduling delay can separate the two. No keyboard
devices, pointer coordinates, window titles or command lines are read.
"""
import argparse
import fcntl
import json
import os
from pathlib import Path
import select
import struct
import time


def processes():
    return {int(name) for name in os.listdir("/proc") if name.isdecimal()}


def status(pid):
    try:
        line = Path(f"/proc/{pid}/stat").read_text()
    except (FileNotFoundError, ProcessLookupError, PermissionError):
        return "", 0, 0
    name, _, rest = line.rpartition(") ")
    fields = rest.split()
    return name.partition("(")[2], int(fields[11]) + int(fields[12]), int(fields[19])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("seconds", type=int)
    args = parser.parse_args()
    if not 1 <= args.seconds <= 300:
        parser.error("expected 1 to 300 seconds")
    device = next(p.parent.parent.name for p in sorted(Path("/sys/class/input").glob("event*/device/name"))
                  if p.read_text().strip() == "Kernarium Mouse")
    event = struct.Struct("@llHHi")
    names = {"kwin_wayland", "plasmashell", "chromium"}
    known = processes()
    tracked = {pid for pid in known if status(pid)[0] in names}
    tick = os.sysconf("SC_CLK_TCK")
    print(json.dumps(dict(clock="guest_monotonic_ns", ticks_per_second=tick)), flush=True)
    with open("/dev/input/" + device, "rb", buffering=0) as mouse:
        # EVIOCSCLOCKID from linux/input.h on Debian ARM64
        fcntl.ioctl(mouse, 0x400445A0, struct.pack("i", time.CLOCK_MONOTONIC))
        until = time.monotonic() + args.seconds
        sample = 0
        candidates = {}
        while time.monotonic() < until:
            if select.select([mouse], [], [], max(0, min(.5, sample-time.monotonic())))[0]:
                for sec, usec, kind, code, value in event.iter_unpack(mouse.read(event.size*32)):
                    if kind == 1 and code == 272:
                        print(json.dumps(dict(left=value, event_ns=sec*10**9+usec*1000,
                                              observed_ns=time.monotonic_ns())), flush=True)
            if time.monotonic() < sample:
                continue
            now = time.monotonic()
            present = processes()
            candidates.update({pid: now+4 for pid in present-known})
            known = present
            candidates = {p: end for p, end in candidates.items() if p in present and now<end}
            tracked.intersection_update(present)
            for pid in sorted(tracked | candidates.keys()):
                name, cpu, start = status(pid)
                if name in names:
                    tracked.add(pid)
                    print(json.dumps(dict(sample_ns=time.monotonic_ns(), name=name, pid=pid,
                                          cpu_ticks=cpu, start_ticks=start)), flush=True)
            sample = now + .5


if __name__ == "__main__":
    main()
