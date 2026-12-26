#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Service desktop V4L2 sessions. No client-supplied paths or command arguments."""
import fcntl
import os
from pathlib import Path
import pwd
import select
import subprocess
import time

params = Path("/sys/module/cannon_venc/parameters")
uid = pwd.getpwnam("qq").pw_uid
root = Path.cwd()
assert os.getuid() == 0 and uid > 0 and root.stat().st_uid == 0
assert root.stat().st_mode & 0o777 == 0o700
common = dict(PATH="/usr/bin:/bin:/usr/sbin:/sbin", LC_ALL="C", PERSISTENT="1",
           VPUD_PRELOAD="/vendor/lib/libcannon_event.so", INIT_H264="1", TRACE_FRAME="1")
decoder = dict(common, LIVE="1", V4L2_DEC="1", DECODE="1", INTER="1", NEGOTIATE="1", LAZY_DECODE="1",
           EXTERNAL_DEC="1", VPUD_SECONDS="21600", NATIVE_UID=str(uid))
profiles = {(320, 240), (1280, 720), (1920, 1080), (3840, 2160)}


def fail(current):
    try:
        (params/"failed_id").write_text(str(current))
    except OSError:
        # The client may already have closed or cancelled its request.
        pass


lock = os.open(".", os.O_RDONLY | os.O_DIRECTORY)
with (params/"request_id").open("rb", buffering=0) as req:
    poll = select.poll()
    poll.register(req, select.POLLPRI | select.POLLERR)
    previous = 0
    (params/"desktop_uid").write_text(str(uid))
    try:
        while True:
            req.seek(0)
            current = int(req.read(64))
            if not current or previous == current:
                poll.poll(2000)
                continue
            try:
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                time.sleep(.1)
                continue
            try:
                previous = current
                kind = int((params/"request_kind").read_text())
                width = int((params/"request_width").read_text())
                height = int((params/"request_height").read_text())
                if not (320 <= width <= 3840 and 240 <= height <= 2160) or (width | height) & 1:
                    fail(current)
                    continue
                if kind not in (0, 1, 2) or (kind and (width, height) not in profiles):
                    fail(current)
                    continue
                if int((params/"request_id").read_text()) != current:
                    continue
                if Path("/sys/module/cannon_vcu_caps").exists():
                    raise SystemExit("backend did not shut down")
                Path("client-exited").unlink(missing_ok=True)
                if kind:
                    job = dict(common, NATIVE_ENC=str(current), CONFIGURE="1",
                               HEIGHT=str(height), HEVC_ENC=str(kind - 1), VPUD_SECONDS="4")
                else:
                    job = dict(decoder, NATIVE_ID=str(current), WIDTH=str(width), HEIGHT=str(height))
                    if width * height > 1920 * 1080:
                        job.update(STOCK_CLOCK="1", UHD_CLOCK="1")
                proc = subprocess.run(["unshare", "-m", "--propagation", "private",
                                       "bash", "vcu-session.sh"], env=job,
                                      stdout=subprocess.PIPE, text=True, pass_fds=(lock,))
                if proc.returncode:
                    fail(current)
                print("request", current, "kind", kind, "rc", proc.returncode, proc.stdout.splitlines()[-1:], flush=True)
                if Path("/sys/module/cannon_vcu_caps").exists():
                    raise SystemExit("codec not quiescent, hardware disabled")
            finally:
                fcntl.flock(lock, fcntl.LOCK_UN)
    finally:
        (params/"desktop_uid").write_text("0")
