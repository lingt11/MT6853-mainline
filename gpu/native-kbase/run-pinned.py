#!/usr/bin/env python3
"""Run a previously built smoke client against an explicitly pinned system ICD."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess


def pinned(path, digest):
    p = Path(path).resolve(strict=True)
    if not p.is_file() or hashlib.sha256(p.read_bytes()).hexdigest() != digest.lower():
        raise SystemExit(f"pin mismatch: {path}")
    return p


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("binary")
    for label in ("manifest", "icd", "loader"):
        p.add_argument(label)
        p.add_argument(label + "_sha256")
    p.add_argument("--allow-lavapipe", action="store_true")
    a = p.parse_args()
    manifest = pinned(a.manifest, a.manifest_sha256)
    icd = pinned(a.icd, a.icd_sha256)
    # Use a trusted package directory holding the loader SONAME link.
    loader_path = Path(a.loader).absolute()
    loader = pinned(loader_path, a.loader_sha256)
    if loader_path.name != "libvulkan.so.1":
        raise SystemExit("loader path must name the trusted libvulkan.so.1 entry")
    doc = json.loads(manifest.read_text(encoding="utf-8"))
    lib = Path(doc["ICD"]["library_path"])
    if not lib.is_absolute():
        lib = manifest.parent / lib
    if not lib.is_file() or lib.resolve(strict=True) != icd:
        raise SystemExit("manifest must resolve directly to the pinned ICD")
    exe = Path(a.binary).resolve(strict=True)
    # The smoke executable uses normally linked libvulkan.so.1 (no DT_RPATH).
    # Stable trusted package files are a precondition; hashing does not
    # secure concurrent file replacement or the ICD's dependency tree.
    env = {
        "PATH": "/usr/bin:/bin",
        "LC_ALL": "C",
        "MESA_SHADER_CACHE_DISABLE": "true",
        "LD_LIBRARY_PATH": str(loader_path.parent),
        "VK_DRIVER_FILES": str(manifest),
        "VK_ICD_FILENAMES": str(manifest),
        "VK_LOADER_LAYERS_DISABLE": "~implicit~",
    }
    if loader_path.resolve(strict=True) != loader:
        raise SystemExit("loader entry changed")
    args = [str(exe)] + (["--allow-lavapipe"] if a.allow_lavapipe else [])
    try:
        rc = subprocess.run(args, env=env, timeout=15, check=False).returncode
    except subprocess.TimeoutExpired:
        raise SystemExit("Vulkan harness timed out (not a pass)")
    raise SystemExit(rc if rc >= 0 else 128 - rc)

if __name__ == "__main__":
    main()
