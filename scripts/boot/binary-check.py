#!/usr/bin/env python3
"""ELF entry/segments and no machine-mode RISC-V instructions."""
import json,os,re,subprocess
from pathlib import Path
ROOT=Path(__file__).resolve().parents[2];os.chdir(ROOT);results=[]
for profile,machine,prefix in [('riscv-qemu','RISC-V',os.getenv('RISCV_TOOLPREFIX','riscv64-unknown-elf-')),
                             ('loongarch-qemu','LoongArch',os.getenv('LOONGARCH_TOOLPREFIX','loongarch64-linux-gnu-'))]:
    kernel=f'build/{profile}/kernel.elf'
    h=subprocess.check_output([prefix+'readelf','-h',kernel],text=True)
    assert machine.lower() in h.lower()
    ph=subprocess.check_output([prefix+'readelf','-lW',kernel],text=True)
    loads=[x for x in ph.splitlines() if re.match(r'\s*LOAD\s',x)]
    assert len(loads)==3 and not any('RWE' in x for x in loads)
    dis=subprocess.check_output([prefix+'objdump','-d',kernel],text=True)
    if profile=='riscv-qemu':
        assert not re.search(r'\b(mret|mhartid|mstatus|mepc|medeleg|mideleg|menvcfg|pmpcfg0|pmpaddr0|mcounteren)\b',dis)
    symbols={}
    for line in subprocess.check_output([prefix+'nm','-S','--defined-only',kernel],text=True).splitlines():
        fields=line.split()
        symbols[fields[-1]]=(int(fields[0],16),int(fields[1],16) if len(fields)==4 else 0)
    first,last=symbols['bss_start'][0],symbols['bss_end'][0]
    assert first<last
    ncpu=8 if profile=='riscv-qemu' else 12
    stack=symbols['stack0' if profile=='riscv-qemu' else 'boot_stack']
    faultstack=symbols['boot_exception_stack']
    for (base,size),expected in ((stack,ncpu*8192),(faultstack,ncpu*2048)):
        assert size==expected and base%16==0
        assert base+size<=first or base>=last, 'BSS clearing would overwrite a live stack'
    assert stack[0]+stack[1]<=faultstack[0] or faultstack[0]+faultstack[1]<=stack[0]
    alignment=4 if profile=='riscv-qemu' else 64
    assert symbols['boot_early_vector'][0]%alignment==0
    assert symbols['boot_early_park'][0]%alignment==0
    results.append(dict(test=profile+' ELF/entry/permissions/stacks',status='passed',segments=loads,
                        bss=[first,last],boot_stack=stack,exception_stack=faultstack))
out=Path('logs/run/implementation/binary-check.json');out.parent.mkdir(parents=True,exist_ok=True)
out.write_text(json.dumps(results,indent=2)+'\n');print('binary contracts: passed')
