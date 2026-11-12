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
p.add_argument('--filter',default='');a=p.parse_args();os.chdir(ROOT)
out=Path(a.logs);out.mkdir(parents=True,exist_ok=True)
rows=[]
for line in Path(a.manifest).read_text().splitlines()[1:]:
    libc,ordinal,name,path,sha,interpreter=line.split('\t')
    if not re.fullmatch(r'[A-Za-z0-9_-]+',name) or path!=f'/{libc}/basic/{name}':raise SystemExit('bad manifest')
    if not a.filter or re.search(a.filter,path):rows.append((libc,ordinal,name,path))
def case(row):
    libc,ordinal,name,path=row
    g=Guest(command(a.profile,1,disk=a.disk),out/f'{libc}-{ordinal}-{name}.log')
    result=dict(libc=libc,case=name,path=path,status='timeout',exit=None)
    try:
        g.expect(b'$ ');g.send('basic_run '+path)
        g.expect(('basic-run: '+path+' exit=').encode(),a.timeout)
        g.expect(b'\n',a.timeout)
        match=re.search(rb'basic-run: '+re.escape(path.encode())+rb' exit=(-?\d+)',g.data)
        code=int(match[1]);result['exit']=code
        if b'basic-run: exec failed' in g.data:result['status']='exec-failed'
        elif code:result['status']='nonzero-exit'
        else:result['status'],result['reason']=validate(name,g.data,"riscv64" if a.profile=="riscv-qemu" else "loongarch64")
    except Exception as e:result['reason']=str(e)[-1200:]
    finally:g.close()
    print(path+': '+result['status'],flush=True);return result
results=[]
with concurrent.futures.ThreadPoolExecutor(max_workers=a.jobs) as ex:
    for r in ex.map(case,rows):
        results.append(r);(out/'results.json').write_text(json.dumps(results,indent=2)+'\n')
counts={s:sum(r['status']==s for r in results) for s in sorted({r['status'] for r in results})}
(out/'summary.json').write_text(json.dumps(counts,indent=2)+'\n');print(counts)
