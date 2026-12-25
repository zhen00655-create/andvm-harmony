#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
import importlib.util
import os
from pathlib import Path
import subprocess
import tempfile

repo = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location("migrate", repo/"kernel/uml/rootfs/migrate-desktop.py")
migrate = importlib.util.module_from_spec(spec)
spec.loader.exec_module(migrate)
with tempfile.TemporaryDirectory() as tmp:
    t = Path(tmp)
    migrate.root = t
    original, baseline, state, view = (t/name for name in ("original","baseline","volume","view"))
    for d in original, baseline, state, view:
        d.mkdir()
    for d in original, baseline:
        (d/"common").write_bytes(b"same")
        os.utime(d/"common", ns=(0,0))
    (baseline/"removed").write_text("should stay removed")
    (baseline/"changed").write_text("stock")
    (original/"changed").write_text("private")
    (original/"with\na newline").symlink_to("changed")
    os.link(original/"changed", original/"hardlink")
    os.setxattr(original/"changed", "user.harmosail", b"value")
    abandoned = state/".harmosail-migration-v1"
    abandoned.mkdir()
    (abandoned/"format").write_text("harmosail-ext4-to-overlay-v1\n")
    (abandoned/"partial").write_bytes(b"previous interrupted attempt")
    migrate.migrate(original,baseline,state)
    assert not abandoned.exists()
    upper, work = state/"migrated/upper",state/"migrated/work"
    assert not (upper/"common").exists()
    subprocess.run(["mount","-t","overlay","overlay","-o",f"lowerdir={baseline},upperdir={upper},workdir={work}",view],check=True)
    try:
        assert (view/"common").read_bytes()==b"same" and not (view/"removed").exists()
        assert (view/"with\na newline").read_bytes()==b"private"
        assert os.path.samefile(view/"hardlink",view/"changed")
        assert os.getxattr(view/"changed","user.harmosail")==b"value"
        (view/"common").write_text("user edit")
        migrate.migrate(original,baseline,state)
        assert (view/"common").read_text()=="user edit"
        assert (original/"common").read_bytes()==(baseline/"common").read_bytes()==b"same"
    finally:
        subprocess.run(["umount",view],check=True)
