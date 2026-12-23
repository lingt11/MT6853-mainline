#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Launch only the fixed, private FFmpeg decoder in a private mount namespace."""
import ctypes
import errno
import os
from pathlib import Path
import shutil
import stat
import subprocess
import sys

uid = gid = 65534
libc = ctypes.CDLL(None, use_errno=True)


def drop(root):
    os.chroot(root)
    os.chdir("/")
    os.closerange(3, os.sysconf("SC_OPEN_MAX"))
    os.setgroups([])
    os.setgid(gid)
    os.setuid(uid)
    if libc.prctl(38, 1, 0, 0, 0):  # PR_SET_NO_NEW_PRIVS
        raise OSError(ctypes.get_errno(), "no_new_privs")


def main():
    if os.geteuid() or len(sys.argv) != 1:
        raise SystemExit("Run via systemd-decode.sh")
    node, = [p.parent for p in Path("/sys/class/video4linux").glob("video*/name")
             if p.read_text().strip() == "Cannon H264 Decoder"]
    major, minor = map(int, (node / "dev").read_text().split(":"))
    # Mount only in a private namespace. Keep the client root in RAM.
    if os.readlink("/proc/self/ns/mnt") == os.readlink("/proc/1/ns/mnt"):
        raise SystemExit("private mount namespace required")
    root = Path("client-root").absolute()
    root.mkdir(exist_ok=True)
    if root.is_symlink():
        raise SystemExit("invalid client root")
    subprocess.run(["mount", "-t", "tmpfs", "-o", "nosuid,exec,size=32m,mode=755",
                    "tmpfs", str(root)], check=True)
    os.umask(0o022)
    (root / "dev").mkdir()
    (root / "lib").mkdir()
    for name in ["libm.so.6", "libpthread.so.0", "libc.so.6", "ld-linux-aarch64.so.1"]:
        shutil.copyfile(Path("/lib") / name, root / "lib" / name)
        (root / "lib" / name).chmod(0o555)
    shutil.copyfile("ffmpeg", root / "ffmpeg")
    (root / "ffmpeg").chmod(0o555)
    target = root / "input.mp4"
    target.touch()
    subprocess.run(["mount", "--bind", "input.mp4", str(target)], check=True)
    subprocess.run(["mount", "-o", "remount,bind,ro,nosuid,nodev,noexec", str(target)], check=True)
    if not os.stat(target).st_mode & stat.S_IROTH:
        raise SystemExit("private test input must be readable inside the client root")
    dev = root / "dev" / node.name
    os.mknod(dev, stat.S_IFCHR | 0o600, os.makedev(major, minor))
    os.chown(dev, uid, gid)
    for name, n in [("null", 3), ("zero", 5), ("urandom", 9)]:
        os.mknod(root / "dev" / name, stat.S_IFCHR | 0o600, os.makedev(1, n))
        os.chown(root / "dev" / name, uid, gid)
    Path("/sys/module/cannon_vcu_caps/parameters/decoder_client").write_text("self")
    pid = os.fork()
    if not pid:
        drop(root)
        try:
            os.open("/dev/" + node.name, os.O_RDWR)
        except OSError as exc:
            os._exit(0 if exc.errno == errno.EPERM else 2)
        os._exit(1)
    if os.waitpid(pid, 0)[1]:
        raise SystemExit("unexpected decoder access from sibling")
    drop(root)
    print(f"client uid={os.geteuid()} gid={os.getegid()} sibling denied", file=sys.stderr)
    args = ("-hide_banner -nostdin -nostats -loglevel verbose -nofind_stream_info "
            "-c:v h264_v4l2m2m -num_output_buffers 6 -num_capture_buffers 6 "
            "-i /input.mp4 -map 0:v:0 -fps_mode passthrough -pix_fmt nv12 "
            "-c:v rawvideo -threads:v 1 -f framehash -hash sha256 -")
    os.execve("/ffmpeg", ["ffmpeg", *args.split()], {"LC_ALL": "C", "LD_LIBRARY_PATH": "/lib"})


if __name__ == "__main__":
    main()
