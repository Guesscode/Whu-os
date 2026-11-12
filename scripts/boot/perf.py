#!/usr/bin/env python3
"""Repeated timer/page A/B microbenchmarks plus syscall workload. No build changes."""
import argparse,json,os,re,statistics
from pathlib import Path
from smoke import Guest,command,ROOT
p=argparse.ArgumentParser();p.add_argument('--profile',default='riscv-qemu');p.add_argument('--runs',type=int,default=7)
p.add_argument('--logs',required=True);a=p.parse_args();os.chdir(ROOT)
out=Path(a.logs);out.mkdir(parents=True,exist_ok=True);results=[]
for mode in ('auto','sbi') if a.profile=='riscv-qemu' else ('auto',):
    for i in range(a.runs):
        c=command(a.profile,1,f'boot.selftest=perf timer.backend={mode}')
        g=Guest(c,out/f'{mode}-{i}.log')
        try:
            g.expect(b'$ ');g.send('bench');g.expect(b'BENCH syscall operations=');g.expect(b'\n');g.expect(b'$ ')
            for kind,backend,ops,ticks,hz in re.findall(rb'PERF (timer|page)=([a-z]+) operations=(\d+) ticks=(\d+) hz=(\d+)',g.data):
                results.append(dict(mode=mode,run=i,kind=kind.decode(),backend=backend.decode(),operations=int(ops),ns_per_op=int(ticks)*1e9/int(hz)/int(ops)))
            ops,elapsed,p95=re.search(rb'BENCH syscall operations=(\d+) ns=(\d+) p95_batch_ns=(\d+)',g.data).groups()
            results.append(dict(mode=mode,run=i,kind='syscall',backend=mode,operations=int(ops),ns_per_op=int(elapsed)/int(ops),p95_batch_ns=int(p95)))
        finally:g.close()
        (out/'samples.json').write_text(json.dumps(results,indent=2)+'\n')
summary=[]
for key in sorted({(r['mode'],r['kind'],r['backend']) for r in results}):
    values=[r['ns_per_op'] for r in results if (r['mode'],r['kind'],r['backend'])==key]
    summary.append(dict(mode=key[0],kind=key[1],backend=key[2],runs=len(values),median_ns=statistics.median(values),min_ns=min(values),max_ns=max(values)))
(out/'summary.json').write_text(json.dumps(summary,indent=2)+'\n');print(json.dumps(summary,indent=2))
