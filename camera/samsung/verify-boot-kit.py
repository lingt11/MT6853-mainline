#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check a staged Samsung boot kit against independently recorded build hashes."""
import hashlib
import re
import sys
from pathlib import Path

MODULES = frozenset((
    "videobuf2-common.ko", "videobuf2-memops.ko", "videobuf2-vmalloc.ko",
    "videobuf2-v4l2.ko", "cannon-camera-i2c.ko", "cannon-cam-power.ko",
    "cannon-dual-overlay.ko", "cannon-cam-cycle.ko", "mt6853-camsv-reset.ko",
    "cannon-map-test.ko", "cannon-dual-id.ko",
))

def verify(kit, manifest, digest):
    expected = {}
    for line in manifest.splitlines():
        record = re.fullmatch(r"([0-9a-f]{64}) [ *]([a-z0-9-]+\.ko)", line)
        if not record:
            raise ValueError("expected a module-only sha256sum manifest")
        value, name = record.groups()
        if name not in MODULES or name in expected:
            raise ValueError("unexpected or duplicate module: " + name)
        expected[name] = value
    if expected.keys() != MODULES:
        raise ValueError("approved manifest does not contain all eleven modules")
    if {f.name for f in kit.glob("*.ko")} != MODULES:
        raise ValueError("staged kit does not contain exactly eleven modules")
    for name, value in sorted(expected.items()):
        f = kit / name
        if f.is_symlink() or not f.is_file() or digest(f) != value:
            raise ValueError("staged module does not match approved build: " + name)

def sha256(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()

def main(argv):
    if len(argv) != 3:
        print("usage: verify-boot-kit.py KIT APPROVED-MODULE-SHA256SUMS",
              file=sys.stderr)
        return 2
    try:
        kit, manifest = map(Path, argv[1:])
        if manifest.resolve().is_relative_to(kit.resolve()):
            raise ValueError("use an independently approved manifest outside KIT")
        verify(kit, manifest.read_text(encoding="ascii"), sha256)
    except (OSError, ValueError) as exc:
        print(f"camera kit rejected: {exc}", file=sys.stderr)
        return 1
    print("eleven camera modules match approved hashes")
    return 0

if __name__ == "__main__":
    sys.exit(main(sys.argv))
