#!/usr/bin/env python3
"""Collect only the 32-bit dependency closure from an extracted Cannon ROM."""
import re, shutil, subprocess
from pathlib import Path as P
base = P("stock")
dest = P("probe")
lib = dest/"vendor/lib"
lib.mkdir(parents=True,exist_ok=True)
paths = [base/p for p in ("lib","apex/lib/bionic","vndk/lib","sys/lib")]
seen = set()
def collect(f, out):
    if f.name in seen:
        return
    seen.add(f.name)
    assert f.is_file() and not f.is_symlink(), f
    assert f.read_bytes()[:5] == b"\x7fELF\x01", f
    out.parent.mkdir(parents=True,exist_ok=True)
    shutil.copyfile(f,out)
    out.chmod(0o755)
    dyn = subprocess.check_output(["readelf","-d",f],text=True,env={"LC_ALL":"C"})
    for n in re.findall(r"\(NEEDED\).*?\[(.*?)\]",dyn):
        assert P(n).name == n
        dep = next((p/n for p in paths if (p/n).is_file() and not (p/n).is_symlink()),None)
        if not dep:
            raise RuntimeError(n)
        collect(dep,lib/n)
collect(base/"apex/bin/linker",dest/"system/bin/linker")
collect(base/"bin/vpud",dest/"vendor/bin/vpud")
print("32-bit files",len(seen))
