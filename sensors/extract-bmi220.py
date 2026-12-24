# SPDX-License-Identifier: GPL-2.0-only
"""Extract the verified Cannon BMI220 payload from a local scp1 image."""
import hashlib
import sys
from pathlib import Path

if len(sys.argv) != 2:
    raise SystemExit("usage: python3 extract-bmi220.py /path/to/scp1")
with open(sys.argv[1], "rb") as source:
    source.seek(0x574D0)
    payload = source.read(8192)
if hashlib.sha256(payload).hexdigest() != "fba203514dce0d91ed12a5dba6564b1d19f4d5ee96856ffcb3c5ff7e310e405a":
    raise SystemExit("Unsupported SCP image, no firmware written")
with Path("cannon-bmi220.fw").open("xb") as out:
    out.write(payload)
