#!/usr/bin/env python3
"""A fixed import and integer workload for the Debian interpreter comparison."""
import hashlib
import json
from pathlib import PurePosixPath
from urllib.parse import urlsplit

table = [urlsplit("https://localhost/packages/" + str(i)).path for i in range(512)]
payload = json.dumps([PurePosixPath(p).name for p in table], separators=(",", ":")).encode()
digest = hashlib.sha256(payload).hexdigest()
assert digest == "a2babe48f10e34b186be50abf38ce3a5df7047ebea82e5632e32afe921e3cbb0"
print("digest", digest)
