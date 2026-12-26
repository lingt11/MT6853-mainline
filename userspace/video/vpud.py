#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run the fixed ARM32 firmware helper for a kernel-owned VCU session."""
import os
from pathlib import Path
import select
import signal
import socket
import stat
import subprocess
import time

ROOT = Path('/opt/cannon-player/vdec/probe')
CTL = '/dev/cannon-vpud'
UID = 65534


def prepare():
    # This service runs in its own mount and PID namespaces.
    if os.geteuid() or ROOT.resolve() != ROOT:
        raise PermissionError('private VCU runtime required')
    for path in (ROOT, *ROOT.parents):
        info = path.stat()
        if info.st_uid or info.st_mode & 0o022:
            raise PermissionError(path)
    for path in ('system/bin/linker', 'vendor/bin/vpud', 'vendor/lib/libcannon_event.so',
                 'sys/firmware/devicetree/base/model',
                 'sys/firmware/devicetree/base/chosen/atag,devinfo'):
        item = ROOT / path
        if not item.is_file() or item.resolve() != item:
            raise FileNotFoundError(path)
    os.chdir(ROOT)
    for name in ('proc', 'dev', 'tmp'):
        Path(name).mkdir(exist_ok=True)
        if Path(name).resolve() != ROOT / name:
            raise PermissionError(name)
    Path('sys/firmware/devicetree/base/model').write_bytes(b'MT6853\\0')
    for fs, opts, target in [('proc', 'ro,nosuid,nodev,noexec,hidepid=2', 'proc'),
                             ('tmpfs', 'nosuid,noexec,size=2m,mode=755', 'dev'),
                             ('tmpfs', 'nosuid,nodev,noexec,size=2m,mode=1777', 'tmp')]:
        subprocess.run(['/usr/bin/mount', '-t', fs, '-o', opts, fs, target], check=True)
    for name in ('null', 'zero', 'random', 'urandom', 'vcu'):
        src = '/dev/' + ('cannon-vcu' if name == 'vcu' else name)
        info = os.stat(src)
        if not stat.S_ISCHR(info.st_mode):
            raise RuntimeError(src)
        os.mknod('dev/' + name, stat.S_IFCHR | 0o600, info.st_rdev)
        os.chown('dev/' + name, UID, UID)
    Path('dev/socket').mkdir()
    log = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
    log.bind('dev/socket/logdw')
    os.chmod('dev/socket/logdw', 0o666)
    return log


def launch(decode):
    # Python descriptors are non-inheritable. Close them before dropping privilege.
    os.closerange(3, os.sysconf('SC_OPEN_MAX'))
    os.chroot('.')
    os.chdir('/')
    os.setgroups([])
    os.setgid(UID)
    os.setuid(UID)
    env = dict(LD_LIBRARY_PATH='/vendor/lib', LD_PRELOAD='/vendor/lib/libcannon_event.so')
    if decode:
        env['CANNON_MV'] = '1'
    os.execve('/system/bin/linker', ['/system/bin/linker', '/vendor/bin/vpud', '-f'], env)


def serve(log):
    with open(CTL, 'rb', buffering=0) as ctl:
        job = ctl.read(1)
        if job not in (b'D', b'E'):
            raise RuntimeError('unknown VCU request')
        pid = os.fork()
        if not pid:
            try:
                launch(job == b'D')
            finally:
                os._exit(127)
        # Keep the control file until vpud and its VMAs have gone away.
        try:
            poll = select.poll()
            poll.register(ctl, select.POLLHUP | select.POLLERR)
            poll.register(log, select.POLLIN)
            end = time.monotonic() + (21600 if job == b'D' else 4)
            child = os.pidfd_open(pid)
            try:
                poll.register(child, select.POLLIN)
                while time.monotonic() < end:
                    for fd, _ in poll.poll(500):
                        if fd != log.fileno():
                            return
                        log.recv(4096)
            finally:
                os.close(child)
        finally:
            os.kill(pid, signal.SIGKILL)
            os.waitpid(pid, 0)


def terminate(signum, frame):
    raise SystemExit(0)


if __name__ == '__main__':
    signal.signal(signal.SIGTERM, terminate)
    with prepare() as logger:
        while True:
            serve(logger)
