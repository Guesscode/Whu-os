#!/usr/bin/env python3
"""Guest reset, strict startup failure, retired options and malformed resources."""
import argparse,json,os,struct,subprocess
from pathlib import Path
from smoke import Guest,command,ROOT
p=argparse.ArgumentParser();p.add_argument('--logs',required=True);a=p.parse_args();os.chdir(ROOT)
out=Path(a.logs);out.mkdir(parents=True,exist_ok=True);results=[]
def case(name,c,token,exit_expected=False,late=False):
    (out/(name+'-command.json')).write_text(json.dumps(c,indent=2)+'\n')
    g=Guest(c,out/(name+'.log'))
    try:
        g.expect(token,allow_failure=True)
        if exit_expected and g.p.wait(timeout=10)!=0:raise RuntimeError('bad QEMU reset exit')
        if late:
            g.expect(b'rejected failed boot',timeout=10,allow_failure=True)
            if b'scheduler-ready' in g.data or b'$ ' in g.data:raise RuntimeError('failed boot reached scheduler')
        results.append(dict(test=name,status='passed'))
    except Exception as e:results.append(dict(test=name,status='failed',error=str(e)))
    finally:g.close()
    (out/'results.json').write_text(json.dumps(results,indent=2)+'\n');print(name+': '+results[-1]['status'],flush=True)
for profile in ('riscv-qemu','loongarch-qemu'):
    for kind in ('poweroff','reboot'):
        case(profile+'-'+kind,command(profile,1,'boot.selftest='+kind)+(['-no-reboot'] if kind=='reboot' else []),
             ('BOOT-SELFTEST: '+kind).encode(),True)
    case(profile+'-early-fault',command(profile,1,'boot.selftest=early-fault'),b'BOOT-FAULT cpu=')
    case(profile+'-strict-late-cpu',command(profile,3,'boot.selftest=late-cpu'),
         b'BOOT-FAIL: secondary online timeout',late=True)
    for option in ('smp.policy=invalid','smp.policy=allow-degraded','dtb.relocate=1',
                   'sync.backend=ipi','sync.backend=sbi','sync.backend=auto'):
        case(profile+'-reject-'+option,command(profile,1,option),b'BOOT-FAIL: invalid boot option')
    case(profile+'-cpu-capacity',command(profile,9 if profile=='riscv-qemu' else 13),b'exceeds profile capacity')
case('riscv-forced-sstc-unavailable',command('riscv-qemu',1,'timer.backend=sstc',sstc=False),
     b'BOOT-FAIL: Sstc requested but not accessible')
case('loongarch-reject-sbi-timer',command('loongarch-qemu',1,'timer.backend=sbi'),
     b'BOOT-FAIL: RISC-V timer backend unavailable')

# Patch real QEMU resources in-place; no dtc/fdtput dependency in the image.
c=command('riscv-qemu',3);c[c.index('-machine')+1]='virt,dumpdtb='+str(out/'qemu.dtb')
subprocess.run(c,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,check=True,timeout=10)
original=(out/'qemu.dtb').read_bytes()
def properties(blob):
    offset,strings=struct.unpack_from('>II',blob,8);nodes=[]
    while True:
        token=struct.unpack_from('>I',blob,offset)[0];offset+=4
        if token==1:
            end=blob.index(0,offset);nodes.append(blob[offset:end].decode());offset=(end+4)&~3
        elif token==2:nodes.pop()
        elif token==3:
            size,name=struct.unpack_from('>II',blob,offset);offset+=8
            end=blob.index(0,strings+name)
            yield '/'.join(nodes),blob[strings+name:end].decode(),offset,size
            offset=(offset+size+3)&~3
        elif token==9:return
        elif token!=4:raise RuntimeError('unexpected QEMU DTB token')
def malformed(name,predicate,value,token):
    blob=bytearray(original);patched=0
    for path,prop,offset,size in properties(original):
        if predicate(path,prop):
            if value is None:
                end=(offset+size+3)&~3
                blob[offset-12:end]=struct.pack('>I',4)*((end-offset+12)//4)
            else:blob[offset:offset+size]=value(size)
            patched+=1
    if patched!=1:raise RuntimeError('QEMU resource fixture did not match exactly once')
    dtb=out/(name+'.dtb');dtb.write_bytes(blob)
    case('riscv-'+name,command('riscv-qemu',1)+['-dtb',str(dtb)],token)
malformed('sparse-cpu',lambda path,prop:path=='/cpus/cpu@2' and prop=='reg',
          lambda n:(5).to_bytes(n,'big'),b'BOOT-FAIL: QEMU CPU IDs must be contiguous')
malformed('missing-console-irq',lambda path,prop:path.endswith('/serial@10000000') and prop=='interrupts',
          None,b'BOOT-FAIL: missing RISC-V clock/IRQ/console resource')
malformed('image-outside-ram',lambda path,prop:path.startswith('/memory@') and prop=='reg',
          lambda n:struct.pack('>QQ',0x80000000,0x200000),b'BOOT-FAIL: image/DTB outside declared RAM')
raise SystemExit(int(any(r['status']=='failed' for r in results)))
