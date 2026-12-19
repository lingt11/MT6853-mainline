#!/usr/bin/env python3
from pathlib import Path
import subprocess,tempfile
r=Path(__file__).resolve().parents[1]; f='arch/load-gauge'
old=subprocess.check_output(['git','-C',str(r),'show',f'HEAD:{f}'],text=True)
new=(r/f).read_text()
assert (r/'arch/load-gauge.in').read_text().replace('@VERSION@',(r/'arch/version').read_text().strip()) == new
with tempfile.TemporaryDirectory() as d:
 p=Path(d); (p/'cannon_gauge').mkdir()
 def run(s, cap, status, ok, warnings=()):
    for name,v in [('capacity',cap),('status',status)]:
        item=p/name
        if item.is_dir(): item.rmdir()
        else: item.unlink(missing_ok=True)
        if v == 'missing': continue
        if v is None: item.mkdir() # Host read fails while test -r succeeds.
        else: item.write_text(v+'\n')
    s=s.replace('/usr/lib/cannon-147/modules/extra',d).replace('/sys/module/cannon_gauge',d+'/cannon_gauge').replace('/sys/class/power_supply/battery/',d+'/')
    s='sleep() { exit 99; }\n'+s
    q=subprocess.run(['sh','-c',s],capture_output=True)
    assert (q.returncode==0)==ok,q.stderr
    actual=tuple(line for line in q.stderr.decode().splitlines() if "cannon-gauge:" in line)
    assert actual==tuple("cannon-gauge: module loaded; "+w for w in warnings),q.stderr
 run(old,None,'Unknown',True)
 run(new,None,'Unknown',True,('capacity currently unavailable','charging status not known yet'))
 run(new,'52',None,True,('status currently unavailable',))
 run(new,'101','Full',True,('invalid capacity',))
 run(new,'bad','Charging',True,('invalid capacity',))
 run(new,'52','',True,('status currently unavailable',))
 run(new,None,None,True,('capacity currently unavailable','status currently unavailable'))
 run(new,'missing','Full',False)
 run(new,'0','Discharging',True)
 run(new,'52','Unknown',True,('charging status not known yet',))
 run(new,'100','Full',True)
print('gauge loader: original exit contract, independent diagnostics and no fixed sleep verified')
