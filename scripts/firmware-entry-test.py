#!/usr/bin/env python3
"""Full dual-architecture entry validation. Run in an isolated source snapshot."""
import json, os, re, subprocess, sys, tempfile
from pathlib import Path
root=Path(__file__).resolve().parents[1];os.chdir(root)
(root/'logs/run').mkdir(parents=True,exist_ok=True)
out=Path(tempfile.mkdtemp(prefix='firmware-full-',dir=root/'logs/run'))
results=[]
def run(name,argv):
    with (out/(name+'.log')).open('wb') as log:
        p=subprocess.run(argv,stdout=log,stderr=subprocess.STDOUT)
    results.append(dict(test=name,status='passed' if p.returncode==0 else 'failed',returncode=p.returncode))
    (out/'results.json').write_text(json.dumps(results,indent=2)+'\n')
    print(name+': '+results[-1]['status'],flush=True)
    if p.returncode: print((out/(name+'.log')).read_text()[-2500:],flush=True)
    return p.returncode==0
print('日志:',out,flush=True)
if not run('build', [sys.executable,'scripts/boot/build-check.py']):raise SystemExit(1)
run('binary-contracts',[sys.executable,'scripts/boot/binary-check.py'])
run('fdt-sanitizers',[sys.executable,'scripts/boot/fdt-test.py'])
run('chacha20-vectors',['bash','scripts/boot/chacha20-test.sh'])
dis=subprocess.check_output(['riscv64-unknown-elf-objdump','-d','build/riscv-qemu/kernel.elf'])
assert not re.search(rb'\b(mret|mhartid|mstatus|mepc|medeleg|mideleg|menvcfg|pmpcfg0|pmpaddr0|mcounteren)\b',dis)
for profile,counts in (('riscv-qemu',(1,3,8)),('loongarch-qemu',(1,4,12))):
    for cpus in counts:
        modes=(False,True) if profile=='riscv-qemu' else (False,)
        for fallback in modes:
            name=f'{profile}-{cpus}cpu-'+('sbi' if fallback else 'auto')
            argv=[sys.executable,'scripts/boot/smoke.py','--profile',profile,'--cpus',str(cpus),
                  '--bootargs','boot.selftest=services','--commands',
                  'abi_test,linux_p0,linux_static,linux_dyn,fp_test','--logs',str(out/name)]
            if fallback:argv+=['--no-sstc']
            run(name,argv)
rvboots=list(out.glob('riscv-qemu-*cpu-*/results.json'))
nonzero=any(any(r.get('boot_hwid',0)>0 for r in json.loads(p.read_text())) for p in rvboots)
for attempt in range(8):
    if nonzero:break
    name=f'riscv-nonzero-primary-{attempt}'
    if run(name,[sys.executable,'scripts/boot/smoke.py','--cpus','8',
                '--bootargs','boot.selftest=services','--commands','abi_test,fp_test',
                '--logs',str(out/name)]):
        nonzero=any(r.get('boot_hwid',0)>0 for r in json.loads((out/name/'results.json').read_text()))
results.append(dict(test='riscv-nonzero-primary-coverage',status='passed' if nonzero else 'failed'))
(out/'results.json').write_text(json.dumps(results,indent=2)+'\n')
for profile,cpus in (('riscv-qemu',8),('loongarch-qemu',12)):
    name=profile+'-usertests'
    run(name,[sys.executable,'scripts/boot/smoke.py','--profile',profile,'--cpus',str(cpus),
        '--bootargs','boot.selftest=services',
        '--commands','abi_test,linux_p0,linux_static,linux_dyn,fp_test,usertests -q','--logs',str(out/name)])
run('negative-boot-power',[sys.executable,'scripts/boot/negative.py','--logs',str(out/'negative')])
for profile in ('riscv-qemu','loongarch-qemu'):
    run(profile+'-performance',[sys.executable,'scripts/boot/perf.py','--profile',profile,
      '--runs','7','--logs',str(out/(profile+'-performance'))])
print('验证记录:',out,flush=True)
raise SystemExit(int(any(r['status']=='failed' for r in results)))
