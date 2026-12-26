#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""On-demand VLD backend. Share the AVC broker's hardware lock."""
import fcntl
import os
from pathlib import Path
import pwd
import select
import signal
import subprocess
import time
import sys

legacy = {'mpeg2': 2, 'mpeg4': 4, 'h263': 263}
if len(sys.argv) > 2 or (len(sys.argv) == 2 and sys.argv[1] not in ('vp8', 'vp9', *legacy)):
    raise SystemExit('unknown video backend')
codec = sys.argv[1] if sys.argv[1:] else 'hevc'
params = Path(f'/sys/module/cannon_{codec}/parameters')
caps = Path('/sys/module/cannon_vcu_caps')
uid = pwd.getpwnam('qq').pw_uid
root = Path.cwd().stat()
if os.getuid() or not uid or root.st_uid or root.st_mode & 0o777 != 0o700:
    raise SystemExit('requires private root-owned module directory')
lock = os.open('/opt/cannon-player/vdec', os.O_RDONLY | os.O_DIRECTORY)
stopping = False


def stop(*_):
    global stopping
    stopping = True


def run(*args):
    return subprocess.run(args, pass_fds=(lock,), check=False,
                          env={'PATH': '/usr/bin:/usr/sbin:/bin:/sbin'}).returncode


def unavailable(request):
    try:
        (params/'failed_id').write_text(request)
    except OSError:
        pass
    time.sleep(.05)


def serve(request):
    if caps.exists():
        unavailable(request)
        return
    mode = f'mpeg_stream={legacy[codec]}' if codec in legacy else f'{codec}_stream=1'
    if run('insmod', './cannon_vcu_caps.ko', mode):
        unavailable(request)
        return
    try:
        if (params/'request_id').read_text().strip() == request:
            try:
                (params/'ready_id').write_text(request)
            except OSError:
                return
            # Wait for the frontend to acquire the module reference or cancel.
            while (params/'request_id').read_text().strip() == request:
                time.sleep(.01)
    finally:
        while int((caps/'refcnt').read_text()):
            time.sleep(.05)
        if (caps/'parameters/dec_idle').read_text().strip() != '1':
            raise SystemExit('decoder busy, retaining allocation')
        if run('rmmod', 'cannon_vcu_caps'):
            raise SystemExit(f'{codec} backend still in use')


signal.signal(signal.SIGTERM, stop)
with (params/'request_id').open('rb', buffering=0) as req:
    poll = select.poll()
    poll.register(req, select.POLLPRI | select.POLLERR)
    (params/'desktop_uid').write_text(str(uid))
    try:
        while not stopping:
            req.seek(0)
            request = req.read(64).decode().strip()
            if not int(request):
                poll.poll(500)
                continue
            try:
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                unavailable(request)
                continue
            try:
                if (params/'request_id').read_text().strip() == request:
                    serve(request)
            finally:
                fcntl.flock(lock, fcntl.LOCK_UN)
    finally:
        (params/'desktop_uid').write_text('0')
