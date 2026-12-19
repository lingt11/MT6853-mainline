#!/usr/bin/env python3
from pathlib import Path
import os,subprocess,tempfile
r=Path(__file__).resolve().parents[1]; f='wifi/wifinode/build.sh'
old=subprocess.check_output(['git','-C',str(r),'show',f'HEAD:{f}'],text=True)
new=(r/f).read_text()
with tempfile.TemporaryDirectory() as d:
 p=Path(d); tools=p/'bin'; tools.mkdir(); dtc=p/'kernel/scripts/dtc'; dtc.mkdir(parents=True)
 def script(path,text):
    path.write_text('#!/bin/sh\n'+text+'\n'); path.chmod(0o755)
 script(dtc/'dtc','[ "$MODE" != dtc_fail ] || exit 4; touch wifi.dtbo')
 script(tools/'xxd','if [ "$MODE" = xxd_fail ]; then printf partial; exit 42; fi; printf "unsigned char wifi_dtbo[] = { 0x1 };\\n"')
 script(tools/'make','touch "$CALLED"')
 (p/'wifi.dtso').touch()
 def run(src,mode,dest="file"):
    make=p/'make-called'; make.unlink(missing_ok=True)
    active=p/'wifi.inc'
    if active.is_symlink() or active.is_file(): active.unlink()
    elif active.is_dir(): active.rmdir()
    target=p/'target'; target.write_text('external\n')
    if dest == 'directory': active.mkdir()
    elif dest == 'symlink': active.symlink_to(target)
    else: active.write_text('prior\n')
    (p/'build.sh').write_text(src)
    q=subprocess.run(['bash',str(p/'build.sh'),str(p/'kernel')],env=dict(os.environ,PATH=str(tools)+':'+os.environ['PATH'],MODE=mode,CALLED=str(make)))
    assert not list(p.glob('wifi.inc.*'))
    assert target.read_text()=='external\n'
    return q.returncode,make.exists(),active.read_text() if active.is_file() else None
 assert run(old,'xxd_fail')==(0,True,'partial')
 assert run(new,'xxd_fail')==(42,False,'prior\n')
 assert run(new,'dtc_fail')==(4,False,'prior\n')
 assert run(new,'ok')==(0,True,'unsigned char wifi_dtbo[] __aligned(8) = { 0x1 };\n')
 assert (p/'wifi.inc').stat().st_mode & 0o777 == 0o644
 rc,called,contents=run(new,'ok','directory')
 assert rc and not called and contents is None and not list((p/'wifi.inc').iterdir())
 assert run(new,'ok','symlink')==(0,True,'unsigned char wifi_dtbo[] __aligned(8) = { 0x1 };\n')
 assert not (p/'wifi.inc').is_symlink() and (p/'wifi.inc').stat().st_mode & 0o777 == 0o644
print('Wi-Fi node build: baseline masks xxd failure; corrected pipeline, previous header, and success verified')
