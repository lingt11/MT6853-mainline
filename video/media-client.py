#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exec a fixed distribution client, isolated from all camera nodes."""
import ctypes
import fcntl
import os
from pathlib import Path
import pwd
import stat
import subprocess
import sys

base = Path('/opt/cannon-player')
work = base / 'vdec'
media = work / 'input.mp4'
params = Path('/sys/module/cannon_vcu_caps/parameters')
user = pwd.getpwnam('qq')
uid = user.pw_uid
run = f'/run/user/{uid}'
libc = ctypes.CDLL(None, use_errno=True)


def mount(*args):
    subprocess.run(['/usr/bin/mount', *args], check=True)


def main(client):
    if (os.getuid() or uid == 0 or Path.cwd() != work or
            os.readlink('/proc/self/ns/mnt') == os.readlink('/proc/1/ns/mnt')):
        sys.exit('private launcher required')
    info = media.lstat()
    if (not stat.S_ISREG(info.st_mode) or info.st_uid or info.st_mode & 0o022 or
            not info.st_mode & 0o004 or info.st_nlink != 1):
        sys.exit('use a single root-owned 0644 approved input.mp4')
    env = dict(PATH='/usr/bin:/bin', LC_ALL='C.UTF-8', HOME=user.pw_dir,
               LD_LIBRARY_PATH=str(base / 'usr/lib'), XDG_RUNTIME_DIR=run,
               WAYLAND_DISPLAY='wayland-1', XDG_SESSION_TYPE='wayland',
               DBUS_SESSION_BUS_ADDRESS=f'unix:path={run}/bus')
    node, = [p.parent for p in Path('/sys/class/video4linux').glob('video*/name')
             if p.read_text().strip() == 'Cannon H264 Decoder']
    render = Path('/dev/dri/renderD128')
    render_id = render.stat().st_rdev
    major, minor = map(int, (node / 'dev').read_text().split(':'))
    mount('-t', 'tmpfs', '-o', 'nosuid,noexec,size=64m', 'tmpfs', '/dev')
    for name, n in [('null', 3), ('zero', 5), ('random', 8), ('urandom', 9)]:
        os.mknod('/dev/' + name, stat.S_IFCHR | 0o600, os.makedev(1, n))
        os.chown('/dev/' + name, uid, -1)
    Path('/dev/shm').mkdir()
    os.chown('/dev/shm', uid, -1)
    Path('/dev/fd').symlink_to('/proc/self/fd')
    dev = Path('/dev') / node.name
    os.mknod(dev, stat.S_IFCHR | 0o600, os.makedev(major, minor))
    os.chown(dev, uid, -1)
    target = Path('/dev/input.mp4')
    target.touch()
    mount('--bind', str(media), str(target))
    mount('-o', 'remount,bind,ro,nodev,nosuid,noexec', str(target))
    if client == 'ffmpeg':
        args = [str(base/'usr/bin/ffmpeg'), '-hide_banner', '-nostdin', '-nostats',
                '-loglevel', 'verbose', '-nofind_stream_info', '-c:v', 'h264_v4l2m2m',
                '-num_output_buffers', '6', '-num_capture_buffers', '6', '-i', str(target),
                '-map', '0:v:0', '-fps_mode', 'passthrough', '-pix_fmt', 'nv12',
                '-threads:v', '1', '-c:v', 'rawvideo', '-f', 'framehash', '-hash', 'sha256', '-']
        fd = os.open('distribution.framehash', os.O_WRONLY|os.O_CREAT|os.O_TRUNC|os.O_NOFOLLOW, 0o600)
        os.dup2(fd, 1)
        os.close(fd)
    elif client in ('mpv', 'mpv-check'):
        render.parent.mkdir()
        os.mknod(render, stat.S_IFCHR | 0o600, render_id)
        os.chown(render, uid, -1)
        args = [str(base/'usr/bin/mpv'), '--no-config', '--no-load-scripts', '--no-ytdl',
                '--no-sub-auto', '--no-input-terminal',
                '--vd=h264_v4l2m2m', '--vd-lavc-o=num_output_buffers=6,num_capture_buffers=6',
                '--vo=gpu', '--gpu-context=wayland', '--ao=pipewire,pulse', '--video-sync=audio',
                '--msg-level=vd=debug', '--force-media-title=Cannon V4L2',
                '--mute=yes' if client == 'mpv-check' else '--volume=50', str(target)]
    elif client in ('gst', 'gst-check'):
        env.update(GST_REGISTRY='/dev/shm/registry.bin', GST_REGISTRY_FORK='no',
                   GST_PLUGIN_PATH=str(base/'gst'))
        args = ['/usr/bin/gst-inspect-1.0', 'video4linux2']
        if client == 'gst-check':
            args = ['/usr/bin/gst-launch-1.0', '-q', 'filesrc', 'location=/dev/input.mp4',
                    '!', 'qtdemux', '!', 'h264parse', 'config-interval=-1', '!', 'v4l2h264dec', 'capture-io-mode=mmap', 'output-io-mode=mmap',
                    '!', 'checksumsink', 'hash=sha256', 'sync=false']
    else:
        sys.exit('unknown client')
    (params/'decoder_client').write_text('self')
    os.chdir('/')
    os.closerange(3, os.sysconf('SC_OPEN_MAX'))
    os.setgroups([])
    os.setgid(user.pw_gid)
    os.setuid(uid)
    if libc.prctl(38, 1, 0, 0, 0):
        raise OSError(ctypes.get_errno(), 'no_new_privs')
    os.execve(args[0], args, env)


if __name__ == '__main__':
    if os.geteuid() or Path.cwd() != work or len(sys.argv) != 2:
        sys.exit('launch through the media unit')
    with open('.media-lock', 'a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        pid = os.fork()
        if pid == 0:
            main(sys.argv[1])
            os._exit(1)
        status = os.waitpid(pid, 0)[1]
        Path("client-exited").touch()
        sys.exit(os.waitstatus_to_exitcode(status))
