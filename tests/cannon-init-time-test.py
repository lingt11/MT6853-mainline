#!/usr/bin/env python3
from pathlib import Path
import os, subprocess, tempfile
r=Path(__file__).resolve().parents[1]
file='cannon-support/files/usr/lib/cannon/cannon-init.sh'
old=subprocess.check_output(['git','-C',str(r),'show',f'HEAD:{file}'],text=True)
new=(r/file).read_text()
stub=r'''
date() {
  if [ "$*" = '-u +%Y' ]; then echo "$YEAR"; return; fi
  if [ "$1" = '-u' ] && [ "$2" = '-s' ]; then
    printf '%s\n' "$3" >>"$D/sets"
    [ "$MODE" != set_failed ]; return
  fi
  command date "$@"
}
curl() {
  printf '%s\n' "$4" >>"$D/urls"
  case "$4" in
    *192.168*) printf 'Date: Sat, 01 Jan 2000 00:00:00 GMT\r\n';;
    *) case "$MODE" in
       no_valid) printf 'Date: Fri, 01 Jan 2100 00:00:00 GMT\r\n';;
       *) printf 'Date: Thu, 01 Jan 2026 00:00:00 GMT\r\n';;
       esac;;
  esac
}
sleep() { :; }
'''
with tempfile.TemporaryDirectory() as d:
    p=Path(d)
    def run(text, mode='good', year='1970'):
        for f in ('sets','urls','log'): (p/f).unlink(missing_ok=True)
        q=subprocess.run(['sh','-c',stub+text.replace('/var/log/boot.log',d+'/log')],env=dict(os.environ,MODE=mode,YEAR=year,D=d),capture_output=True)
        assert q.returncode==0,q.stderr
        return [(p/n).read_text().splitlines() if (p/n).exists() else [] for n in ('sets','urls','log')]
    sets,urls,log=run(old); assert sets==['2000-01-01 00:00:00'] and len(urls)==1 and '校时完成' in log[0]
    sets,urls,log=run(new); assert sets==['@1767225600'] and len(urls)==2 and '校时完成' in log[0]
    sets,urls,log=run(new,'no_valid'); assert not sets and len(urls)==8 and 'NTP' in log[0]
    sets,urls,log=run(new,'set_failed'); assert len(sets)==4 and len(urls)==8 and 'NTP' in log[0]
    sets,urls,log=run(new,year='2026'); assert not sets and not urls and 'skipped' in log[0]
print('time fallback: baseline incorrect success and four corrected paths pass')
