#!/usr/bin/env python3
from pathlib import Path
import os, subprocess, tempfile
repo=Path(__file__).resolve().parents[1]; f='audio/build-modules.sh'
old=subprocess.check_output(['git','-C',str(repo),'show',f'HEAD:{f}'],text=True)
new=(repo/f).read_text()
with tempfile.TemporaryDirectory() as d:
    p=Path(d); bindir=p/'bin'; bindir.mkdir(); k=p/'kernel'; k.mkdir()
    (k/'Module.symvers').write_text('0xaaaaaaaa\tcore\tvmlinux\tEXPORT_SYMBOL\t\n')
    good=p/'Module.symvers'; good.write_text('0xbbbbbbbb\textra\taux\tEXPORT_SYMBOL\t\n')
    bad=p/'foreign'; bad.write_text('0xbbbbbbbb\tcore\taux\tEXPORT_SYMBOL\t\n')
    same_crc=p/'same-crc'; same_crc.write_text('0xaaaaaaaa\tcore\taux\tEXPORT_SYMBOL\t\n')
    mal=p/'malformed'; mal.write_text('0xaaaaaaaa extra aux EXPORT_SYMBOL\n')
    double=p/'double'; double.write_text(good.read_text()*2)
    for nx,body in [('make','printf "%s|" "$@" >>"$LOG"; echo >>"$LOG"'),
                    ('install','echo called >>"$INSTALL_LOG"')]:
        test=bindir/nx; test.write_text('#!/bin/sh\n'+body+'\n'); test.chmod(0o755)
    def run(src,arg=None,success=True):
        log=p/'make.log'; ilog=p/'install.log'
        for x in (log,ilog): x.unlink(missing_ok=True)
        args=[str(k),str(p/'out')]+([] if arg is None else [str(arg)])
        builder=p/'audio'/'build-modules.sh'; builder.parent.mkdir(exist_ok=True)
        builder.write_text(src)
        q=subprocess.run(['bash',str(builder),*args],cwd=p,env=dict(os.environ,PATH=str(bindir)+':'+os.environ['PATH'],LOG=str(log),INSTALL_LOG=str(ilog)),capture_output=True)
        assert (q.returncode==0)==success,q.stderr
        return log.read_text().splitlines() if log.exists() else [],ilog.read_text().splitlines() if ilog.exists() else []
    cmds,outs=run(old,'Module.symvers'); assert len(cmds)==len(outs)==4 and all('KBUILD_EXTRA_SYMBOLS' not in x for x in cmds)
    cmds,outs=run(new,'Module.symvers'); assert len(cmds)==len(outs)==4 and all(f'KBUILD_EXTRA_SYMBOLS={good}|' in x for x in cmds)
    assert all(x.endswith('|modules|') for x in cmds)
    cmds,outs=run(new); assert len(cmds)==len(outs)==4 and all('KBUILD_EXTRA_SYMBOLS' not in x for x in cmds)
    assert run(new,bad,False)==([],[])
    assert all(f'M={p}/audio/{sub}|' in cmd for sub,cmd in zip(('mfd','machine','pinmux','amp'),cmds))
    for rejected in ('missing',same_crc,mal,double):
        assert run(new,rejected,False)==([],[])
    (k/'Module.symvers').unlink()
    assert run(new,good,False)==([],[])
print('audio helper: absent argument unchanged, valid extra ABI forwarded, invalid/foreign CRC fail before output')
