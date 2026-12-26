"""Check module symbol CRCs against the current kernel and staged providers."""
from pathlib import Path
import subprocess, sys

symbols = {}
def register(name, crc):
    old = symbols.setdefault(name, int(crc, 16))
    if old != int(crc, 16):
        raise SystemExit(f"conflicting providers for {name}")

for line in Path(sys.argv[1]).read_text().splitlines():
    crc, name, *_ = line.split()
    register(name, crc)
files = sorted(Path(sys.argv[2]).rglob('*.ko'))
if not files:
    raise SystemExit("no modules")
def rows(option, path):
    for line in subprocess.check_output(['modprobe', option, path], text=True).splitlines():
        yield line.split()
for path in files:
    if "__ksymtab " not in subprocess.check_output(["readelf", "-SW", path], text=True):
        continue
    for crc, name in rows('--show-exports', path):
        register(name, crc)
errors = 0
for path in files:
    for crc, name in rows('--show-modversions', path):
        if symbols.get(name) != int(crc, 16):
            print(path, name, crc, symbols.get(name))
            errors += 1
print(len(files), 'modules checked,', errors, 'unresolved or mismatched CRCs')
sys.exit(bool(errors))
