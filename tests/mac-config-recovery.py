#!/usr/bin/env python3
from pathlib import Path
import os, subprocess, sys, tempfile
repo=Path(__file__).resolve().parents[1]
for helper in ['arch/mac','cannon-support/files/usr/lib/cannon/mac']:
    with tempfile.TemporaryDirectory() as d:
        p=Path(d); mac=p/'mac'; cfg=p/'wifi.cfg'; stale=p/'wifi.cfg.cannon-new'
        mac.write_text('02:11:22:33:44:55\n')
        cfg.write_text('Keep yes\nMacOverride 0\n'); cfg.chmod(0o640)
        stale.write_text('interrupted')
        text=(repo/helper).read_text().replace("'/etc/wifi-mac'",repr(str(mac))).replace("'/lib/firmware/wifi.cfg'",repr(str(cfg)))
        def run(source, success=True):
            q=subprocess.run([sys.executable, '-c',source,'config'],capture_output=True)
            assert (q.returncode==0)==success,q.stderr
        if os.getenv('CHECK_BASELINE'):
            old=subprocess.check_output(['git','-C',str(repo),'show',f'HEAD:{helper}'],text=True)
            run(old.replace("'/etc/wifi-mac'",repr(str(mac))).replace("'/lib/firmware/wifi.cfg'",repr(str(cfg))),False)
            assert cfg.read_text()=='Keep yes\nMacOverride 0\n'
        run(text)
        assert cfg.read_text()=='Keep yes\nMacOverride 1\nMacAddr 02:11:22:33:44:55\n'
        assert cfg.stat().st_mode & 0o777 == 0o640
        ts=cfg.stat().st_mtime_ns
        run(text)
        assert cfg.stat().st_mtime_ns==ts
        mac.write_text('02:aa:bb:cc:dd:ee\n')
        stub='import os\ndef fail(*args): raise OSError("injected fsync failure")\nos.fsync=fail\n'
        run(stub+text,False)
        assert cfg.stat().st_mtime_ns==ts and stale.read_text()=='interrupted'
        assert not list(p.glob('.wifi.cfg.cannon-*'))
        run(text)
        assert '02:aa:bb:cc:dd:ee' in cfg.read_text()
print('MAC helper: baseline stale-file failure, recovery, idempotence, cleanup and retry pass for both copies')
