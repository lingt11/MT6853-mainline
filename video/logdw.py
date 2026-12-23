import socket, os, time
s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
s.bind('probe/dev/socket/logdw')
os.chmod('probe/dev/socket/logdw', 0o666)
s.settimeout(.2)
end=time.monotonic()+2.3
seen=set()
while time.monotonic()<end:
    if os.environ.get("PERSISTENT") == "1" and os.path.exists("probe/dev/logger-done"):
        break
    try:
        msg=s.recv(4096)[12:].replace(b'\0', b' ').decode(errors="replace").strip()
    except socket.timeout:
        continue
    if msg not in seen and len(seen)<60:
        print(ascii(msg[:180]),flush=True)
        seen.add(msg)
