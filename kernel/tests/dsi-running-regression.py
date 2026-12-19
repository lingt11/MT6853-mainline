#!/usr/bin/env python3
"""Exercise the actual DSI lifecycle functions with host-side power stubs."""
import pathlib
import re
import subprocess
import sys
import tempfile

source = pathlib.Path(sys.argv[1]).read_text()
functions = (
    "mtk_dsi_poweron", "mtk_dsi_poweroff", "mtk_dsi_bridge_atomic_disable",
    "mtk_dsi_bridge_atomic_enable", "mtk_dsi_bridge_atomic_pre_enable",
    "mtk_dsi_bridge_atomic_post_disable", "mtk_dsi_ddp_start", "mtk_dsi_ddp_stop",
    "mtk_dsi_host_transfer",
)
parts = []
for name in functions:
    match = re.search(r"^(?:static )?(?:int|void|ssize_t) " + name + r"\([^{}]*\n\{.*?^\}", source, re.S | re.M)
    assert match, name
    parts.append(match[0])
transfer = source.split("static ssize_t mtk_dsi_host_transfer", 1)[1].split("static ", 1)[0]
assert transfer.index("guard(mutex)") < transfer.index("return -EHOSTDOWN") < transfer.index("readl(")
fixture = pathlib.Path(__file__).with_name("dsi-running-regression.inc").read_text()
full = fixture.replace("/* DRIVER FUNCTIONS */", "\n".join(parts))
with tempfile.TemporaryDirectory() as td:
    c = pathlib.Path(td) / "test.c"
    c.write_text(full)
    bin_path = pathlib.Path(td) / "test"
    subprocess.run(["cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", str(c), "-o", str(bin_path)], check=True)
    subprocess.run([str(bin_path)], check=True)
