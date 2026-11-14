#!/usr/bin/env python3
"""Run both architectures' official basic manifest with output validation."""
import argparse, concurrent.futures, json, os, re, sys
from pathlib import Path
from smoke import Guest, command, ROOT
sys.path.insert(0,str(ROOT/'scripts'))
from basic_validate import validate
p=argparse.ArgumentParser();p.add_argument('--profile',required=True);p.add_argument('--disk',required=True)
p.add_argument('--manifest',required=True);p.add_argument('--logs',required=True)
p.add_argument('--timeout',type=float,default=15);p.add_argument('--jobs',type=int,default=2)
p.add_argument('--shared',action='store_true',help='run the manifest sequentially in one guest and disk snapshot')
p.add_argument('--filter',default='');a=p.parse_args();os.chdir(ROOT)
if a.timeout <= 0 or a.jobs < 1: p.error('timeout and jobs must be positive')
out=Path(a.logs);out.mkdir(parents=True,exist_ok=True)
rows=[]
for line in Path(a.manifest).read_text().splitlines()[1:]:
    libc,ordinal,name,path,sha,interpreter=line.split('\t')
    if not re.fullmatch(r'[A-Za-z0-9_-]+',name) or path!=f'/{libc}/basic/{name}':raise SystemExit('bad manifest')
    if not a.filter or re.search(a.filter,path):rows.append((libc,ordinal,name,path))
if not rows: raise SystemExit('empty selected manifest')
def case(row, guest=None):
    libc,ordinal,name,path=row
    own = guest is None
    g=Guest(command(a.profile,1,disk=a.disk),out/f'{libc}-{ordinal}-{name}.log') if own else guest
    start=len(g.data)
    result=dict(libc=libc,case=name,path=path,status='timeout',exit=None)
    try:
        if own: g.expect(b'$ ')
        g.send('basic_run '+path)
        g.expect(('basic-run: '+path+' exit=').encode(),a.timeout)
        g.expect(b'\n',a.timeout)
        g.expect(b'$ ',a.timeout)
        output=bytes(g.data[start:])
        match=re.search(rb'basic-run: '+re.escape(path.encode())+rb' exit=(-?\d+)',output)
        code=int(match[1]);result['exit']=code
        if b'basic-run: exec failed' in output:result['status']='exec-failed'
        elif code:result['status']='nonzero-exit'
        else:result['status'],result['reason']=validate(name,output,"riscv64" if a.profile=="riscv-qemu" else "loongarch64")
    except Exception as e:result['reason']=str(e)[-1200:]
    finally:
        if own:g.close()
        else:(out/f'{libc}-{ordinal}-{name}.log').write_bytes(g.data[start:])
    print(path+': '+result['status'],flush=True);return result
results=[]
def record(r):
    results.append(r);(out/'results.json').write_text(json.dumps(results,indent=2)+'\n')
if a.shared:
    g=Guest(command(a.profile,1,disk=a.disk),out/'session.log')
    problem=''
    try:
        try:g.expect(b'$ ')
        except Exception as e:problem=str(e)[-1200:]
        for row in rows:
            if problem:
                libc,ordinal,name,path=row
                record(dict(libc=libc,case=name,path=path,status='not-run',exit=None,reason=problem))
                continue
            r=case(row,g);record(r)
            # A timed-out command may still be running; never feed the next case
            # into it or accept stale output from a previous test as evidence.
            if r['status']=='timeout':problem=r.get('reason','guest unavailable')
    finally:g.close()
else:
    with concurrent.futures.ThreadPoolExecutor(max_workers=a.jobs) as ex:
        for r in ex.map(case,rows):record(r)
counts={s:sum(r['status']==s for r in results) for s in sorted({r['status'] for r in results})}
(out/'summary.json').write_text(json.dumps(counts,indent=2)+'\n');print(counts)
(out/'mode.json').write_text(json.dumps({'shared':a.shared,'cpus':1,'jobs':1 if a.shared else a.jobs},indent=2)+'\n')
raise SystemExit(int(any(r['status'] in ('timeout','not-run','exec-failed') for r in results)))
