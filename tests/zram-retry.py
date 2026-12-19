#!/usr/bin/env python3
from pathlib import Path
import os, shlex, subprocess, tempfile
repo=Path(__file__).resolve().parents[1]; name='cannon-support/files/usr/lib/cannon/zram'
old=subprocess.check_output(['git','-C',str(repo),'show',f'HEAD:{name}'],text=True)
new=(repo/name).read_text()
with tempfile.TemporaryDirectory() as d:
    p=Path(d)
    def prep(active=False):
        for f in ('reset','ok','swapon_called'): (p/f).unlink(missing_ok=True)
        (p/'disksize').write_text('0\n')
        (p/'swaps').write_text('Filename Type Size Used Priority\n'+('/dev/zram0 partition 1 0 150\n' if active else ''))
    def run(text, behavior):
        text=text.replace('test -b /dev/zram0','test -f "$MOCK/dev"').replace('/sys/block/zram0/',d+'/').replace('/proc/swaps',d+'/swaps')
        fn=r'''
mkswap() {
 case "$BEHAVIOR" in
  failed) return 17;;
  active) echo '/dev/zram0 partition 1 0 150' >>"$MOCK/swaps"; return 17;;
  unknown) rm "$MOCK/swaps"; return 17;;
 esac
 touch "$MOCK/ok"
}
swapon() {
 touch "$MOCK/swapon_called"
 [ -f "$MOCK/ok" ] || return 18
 if [ "$BEHAVIOR" = swapon_failed ]; then return 19; fi
}
'''
        q=subprocess.run(['sh','-c',fn+text],env=dict(os.environ,MOCK=d,BEHAVIOR=behavior),capture_output=True)
        if (p/'reset').exists(): # emulate sysfs reset
            (p/'reset').unlink()
            (p/'disksize').write_text('0\n')
        return q.returncode
    (p/'dev').touch()
    prep(); assert run(old,'failed')==17 and (p/'disksize').read_text().strip()!='0'
    assert run(old,'ok')==18
    prep(); assert run(new,'failed')==17 and (p/'disksize').read_text().strip()=='0'
    assert not (p/'swapon_called').exists()
    assert run(new,'ok')==0
    prep(); assert run(new,'active')==17 and (p/'disksize').read_text().strip()!='0'
    prep(); assert run(new,'unknown')==17 and (p/'disksize').read_text().strip()!='0'
    prep(); assert run(new,'swapon_failed')==19 and (p/'disksize').read_text().strip()!='0'
    assert run(new,'ok')==0
    prep(True); assert run(new,'failed')==0 and not (p/'swapon_called').exists()
print('zram: old failure reproduction and corrected retry/active/unknown cases pass')
