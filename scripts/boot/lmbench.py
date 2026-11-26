#!/usr/bin/env python3
"""LM0: preserve official inputs and diagnose them in private QEMU snapshots.

prepare/inputs run on the host. build/run require an existing idle contest
container and <work>/source. No container creation, product kernel mutation,
benchmark rewriting, timing overrides or automatic pass credit.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import struct
import subprocess
import time

import libcbench as common
from busybox import image_cat
from smoke import Guest

ROOT = Path(__file__).resolve().parents[2]
PROFILES = common.PROFILES
LIBCS = common.LIBCS

LAUNCHER = r'''
#include "syscall_arch.h"
typedef unsigned long word;
#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0,$sp\n b entry\n");
#else
__asm__(".global _start\n_start:\n .option push\n .option norelax\n lla gp,__global_pointer$\n .option pop\n mv a0,sp\n tail entry\n");
#endif
static long call(word nr,word x,word y,word z,word w) {
 register word a0 asm(UREG("a0"))=x,a1 asm(UREG("a1"))=y;
 register word a2 asm(UREG("a2"))=z,a3 asm(UREG("a3"))=w;
 register word a4 asm(UREG("a4"))=0,a5 asm(UREG("a5"))=0;
 register word a7 asm(UREG("a7"))=nr;
 asm volatile(USER_SYSCALL : "+r"(a0):"r"(a1),"r"(a2),"r"(a3),"r"(a4),"r"(a5),"r"(a7):"memory");return a0;
}
static int equal(char *a,char *b){while(*a && *a==*b){a++;b++;}return *a==*b;}
/* LM0_FROZEN_COMMANDS */
static int ordinal(char *s){int n=0;if(!*s)return -1;for(;*s;s++){if(*s<'0'||*s>'9'||n>24)return -1;n=n*10+*s-'0';}return n>=1&&n<=24?n-1:-1;}
static void put(char *s){word n=0;while(s[n])n++;while(n){long r=call(64,1,(word)s,n,0);if(r==-4)continue;if(r<=0)return;s+=r;n-=r;}}
static void number(long value){char b[32],*p=b+sizeof(b);word v=value;*--p=0;if(value<0)v=0-v;do{*--p='0'+v%10;v/=10;}while(v);if(value<0)*--p='-';put(p);}
static void end(int status){call(94,status,0,0,0);for(;;){}}
void entry(word *s) {
 if(s[0]<3 || s[0]>31)end(2);
 char **args=(char **)(s+1);int musl=equal(args[1],"musl"),suite=equal(args[2],"suite"),item=equal(args[2],"item");
 if(!musl && !equal(args[1],"glibc"))end(2);
 if(!suite && ((!item && !equal(args[2],"one")) || s[0]<4))end(2);
 int selected=-1;if(item){if(s[0]!=4 || (selected=ordinal(args[3]))<0)end(2);}
 char *dir=musl?"/musl":"/glibc",*busybox=musl?"/musl/busybox":"/glibc/busybox";
 // Fresh private guest only. These ordinary directories/links are resources,
 // not replacements for the unchanged hello script or missing absolute target.
 long rc=call(34,-100,(word)"/tmp",0777,0);if(rc && rc!=-17)end(125);
 rc=call(34,-100,(word)"/bin",0755,0);if(rc && rc!=-17)end(125);
 rc=call(36,(word)busybox,-100,(word)"/bin/sh",0);if(rc)end(125);
 long child=call(220,17,0,0,0);if(child<0)end(123);
 if(child){int raw=-1;long waited=call(260,child,(word)&raw,0,0);put("LM0-DONE raw=");number(raw);put(" waited=");number(waited==child);put("\n");end(waited!=child || raw?1:0);}
 if(call(49,(word)dir,0,0,0))end(126);
 char *env[]={musl?"PATH=/musl":"PATH=/glibc","LC_ALL=C",0};
 char *argv[32];word n=0;
 if(item){
#if defined(__loongarch__)
  int profile=2;
#else
  int profile=0;
#endif
  for(;frozen[profile+(musl?0:1)][selected][n];n++)argv[n]=frozen[profile+(musl?0:1)][selected][n];
 }
 else if(suite){argv[n++]="busybox";argv[n++]="ash";argv[n++]="./lmbench_testcode.sh";}
 else {argv[n++]="./lmbench_all";for(word i=3;i<s[0];i++)argv[n++]=args[i];}
 argv[n]=0;rc=call(221,(word)(suite?busybox:"./lmbench_all"),(word)argv,(word)env,0);
 put("LM0-EXEC-ERROR rc=");number(rc);put("\n");end(127);
}
'''

DIAGNOSTIC = r'''
#include "types.h"
#include "param.h"
#include "arch.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
extern struct proc proc[NPROC];
struct record {uint64 cookie,calls,selects,errors,opens,maps,clones,waits,timers;
 uint64 faults,sigreturns,fault_address,fault_pc,fault_changed;uint64 seen[8],failed[8];};
static struct record records[NPROC];
static struct record *get(struct proc *p){struct record *r=&records[p-proc];if(r->cookie!=p->task_cookie){memset(r,0,sizeof(*r));r->cookie=p->task_cookie;}return r;}
void lm0_enter(struct proc *p,uint64 nr,uint64 *a){
 struct record *r=get(p);r->calls++;if(nr==139)r->sigreturns++;
 if(nr==221){char path[128];if(copyinstr(p->mm->root,p->mm->sz,path,a[0],sizeof(path)))safestrcpy(path,"<unreadable>",sizeof(path));printk("LM0-EXEC tid=%d path=%s\n",proc_tid(p),path);}
 if(nr==260 && r->waits<8)printk("LM0-WAIT-ENTER tid=%d child=%ld flags=%lx\n",proc_tid(p),(long)a[0],a[2]);
}
void lm0_leave(struct proc *p,uint64 nr,uint64 *a,uint64 value){
 struct record *r=get(p);long result=(long)value;uint bit=nr%64,slot=nr/64;
 int first=slot<8 && !(r->seen[slot]&(1UL<<bit));if(slot<8)r->seen[slot]|=1UL<<bit;
 if(nr==72){r->selects++;if(r->selects<=3){uint64 tv[2]={~0UL,~0UL},fds=0;
   if(a[4]){int rc=copyin(p->mm->root,p->mm->sz,(char *)tv,a[4],sizeof(tv));if(rc)tv[0]=~0UL;}
   if(a[1]){int rc=copyin(p->mm->root,p->mm->sz,(char *)&fds,a[1],sizeof(fds));if(rc)fds=~0UL;}
   printk("LM0-SELECT tid=%d nfds=%lu read=%lx write=%lx except=%lx timeout=%lu:%lu mask=%lx bits=%lx result=%ld\n",proc_tid(p),a[0],a[1],a[2],a[3],tv[0],tv[1],a[5],fds,result);
 }}
 if(result<0){r->errors++;int fresh=slot<8 && !(r->failed[slot]&(1UL<<bit));if(slot<8)r->failed[slot]|=1UL<<bit;
  if(fresh)printk("LM0-ERROR tid=%d nr=%lu result=%ld a0=%lx a1=%lx a2=%lx a3=%lx\n",proc_tid(p),nr,result,a[0],a[1],a[2],a[3]);}
 if(nr==56 && ++r->opens<=8){char path[128];if(copyinstr(p->mm->root,p->mm->sz,path,a[1],sizeof(path)))safestrcpy(path,"<unreadable>",sizeof(path));printk("LM0-OPEN tid=%d path=%s flags=%lx result=%ld\n",proc_tid(p),path,a[2],result);}
 if(nr==222 && (a[3]&3)==1 && ++r->maps<=4)printk("LM0-MAP tid=%d length=%lu prot=%lx flags=%lx fd=%ld offset=%lu result=%ld\n",proc_tid(p),a[1],a[2],a[3],(long)a[4],a[5],result);
 if(nr==220 && ++r->clones<=8)printk("LM0-CLONE tid=%d child=%ld flags=%lx\n",proc_tid(p),result,a[0]);
 if(nr==260 && ++r->waits<=8){int status=-1;if(a[1] && copyin(p->mm->root,p->mm->sz,(char *)&status,a[1],sizeof(status)))status=-1;printk("LM0-WAIT tid=%d child=%ld status=%d result=%ld\n",proc_tid(p),(long)a[0],status,result);}
 if(nr==103 && ++r->timers<=4){long tv[4]={-1,-1,-1,-1};if(a[1] && copyin(p->mm->root,p->mm->sz,(char *)tv,a[1],sizeof(tv)))tv[0]=-1;printk("LM0-TIMER tid=%d which=%ld interval=%ld:%ld value=%ld:%ld result=%ld\n",proc_tid(p),(long)a[0],tv[0],tv[1],tv[2],tv[3],result);}
 if((nr==103 || nr==165) && first && result>=0)printk("LM0-CALL tid=%d nr=%lu result=%ld\n",proc_tid(p),nr,result);
}
void lm0_exit(struct proc *p,int status){struct record *r=get(p);printk("LM0-EXIT tid=%d status=%d fatal=%d calls=%lu selects=%lu errors=%lu faults=%lu sigreturns=%lu fault_address=%lx fault_pc=%lx fault_changed=%lu\n",proc_tid(p),status,p->group->fatal_signum,r->calls,r->selects,r->errors,r->faults,r->sigreturns,r->fault_address,r->fault_pc,r->fault_changed);}
void lm0_fault(struct proc *p,int sig,int code,uint64 address){
 struct record *r=get(p);uint64 pc=p->trapframe->epc;
 if(!r->faults){r->fault_address=address;r->fault_pc=pc;}
 else if(r->fault_address!=address || r->fault_pc!=pc)r->fault_changed++;
 if(++r->faults<=4)printk("LM0-FAULT tid=%d sig=%d code=%d address=%lx pc=%lx\n",proc_tid(p),sig,code,address,pc);
}
'''


def extract_inputs(profile, disk, output, libcs, disk_sha256):
    if disk_sha256 != common.DISK_SHA[profile]:
        raise ValueError('unexpected official disk SHA: ' + profile)
    rows = {}
    for libc in libcs:
        out = output/libc
        out.mkdir(parents=True, exist_ok=False)
        files = {}
        for name in ('lmbench_testcode.sh', 'lmbench_all', 'busybox', 'hello', 'lat_sig'):
            data = image_cat(disk, f'/{libc}/{name}', out/(name+'.debugfs.log'))
            (out/name).write_bytes(data)
            stat = subprocess.run(['debugfs', '-R', f'stat /{libc}/{name}', str(disk)],
                                  capture_output=True, timeout=30, check=True)
            (out/(name+'.stat')).write_bytes(stat.stdout+stat.stderr)
            item = dict(path=f'/{libc}/{name}', bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
            if data.startswith(b'\x7fELF'):
                h = struct.unpack_from('<16sHHIQQQIHHHHHH', data)
                if data[:6] != b'\x7fELF\x02\x01' or h[2] != (243 if profile == 'riscv-qemu' else 258):
                    raise ValueError('wrong ELF ABI')
                ph = [struct.unpack_from('<IIQQQQQQ', data, h[5]+i*h[9]) for i in range(h[10])]
                item.update(machine=h[2], elf_type=h[1], interpreter=[
                    data[p[2]:p[2]+p[5]].rstrip(b'\0').decode() for p in ph if p[0]==3])
            files[name] = item
        commands = [shlex.split(line) for line in (out/'lmbench_testcode.sh').read_text().splitlines()
                    if line.startswith('./lmbench_all ')]
        if len(commands) != 24:
            raise ValueError('expected 24 original invocations')
        rows[libc] = dict(profile=profile, libc=libc, files=files, commands=commands,
                          disk_sha256=disk_sha256, runtime_status='not-run')
    return rows


def inputs(work, disks):
    work.mkdir(parents=True, exist_ok=True)
    rows = []
    for profile, disk in disks.items():
        before = common.sha(disk)
        rows.extend(extract_inputs(profile, disk, work/'inputs'/profile, LIBCS, before).values())
        if common.sha(disk) != before:
            raise ValueError('official input changed')
    common.save(work/'inputs.json', rows)


def private_build(work):
    if (ROOT/'.git').exists() or ROOT != work/'source':
        raise ValueError('build requires <work>/source, a source-only private snapshot')
    products = {}
    launcher = frozen_launcher(json.loads((work/'inputs.json').read_text()))
    for variant in ('reference', 'diagnostic'):
        dest = work/variant
        shutil.copytree(ROOT, dest)
        (dest/'user/lm0_entry.c').write_text(launcher)
        # Use the product kernel's diagnostic policy with an interactive init.
        # SUBMISSION=1 also changes userspace/autorun, which LM0 does not need.
        common.replace(dest/'Makefile', 'CFLAGS := $(BASE_FLAGS) $(KERNEL_ARCH_FLAGS) -DNCPU=$(MAX_CPUS)',
                       'CFLAGS := $(BASE_FLAGS) $(KERNEL_ARCH_FLAGS) -DNCPU=$(MAX_CPUS) -DPLATFORM_SUBMISSION')
        common.replace(dest/'Makefile', 'UPROGS := $(addprefix $(B)/user/_,$(NAMES))',
                       'NAMES += lm0_entry\nUPROGS := $(addprefix $(B)/user/_,$(NAMES))')
        with (dest/'Makefile').open('a') as stream:
            stream.write('''
$(B)/user/_lm0_entry: user/lm0_entry.c $(B)/user-config.stamp
\t@mkdir -p $(@D)
\t$(CC) $(UFLAGS) -g0 -nostdlib -static -no-pie -Wl,--strip-all,-Ttext-segment=0x10000,-z,max-page-size=4096 -o $@ $<
''')
        if variant == 'diagnostic':
            (dest/'kernel/lm0_diagnostic.c').write_text(DIAGNOSTIC)
            (dest/'kernel/lm0_diagnostic.h').write_text('''struct proc;
void lm0_enter(struct proc *,unsigned long,unsigned long *);
void lm0_leave(struct proc *,unsigned long,unsigned long *,unsigned long);
void lm0_exit(struct proc *,int);
void lm0_fault(struct proc *,int,int,unsigned long);
''')
            p = dest/'kernel/syscall.c'
            common.replace(p, '#include "futex.h"', '#include "futex.h"\n#include "lm0_diagnostic.h"')
            common.replace(p, '    linux_signal_syscall_enter(p);', '''    uint64 lm0_args[6];for(int i=0;i<6;i++)lm0_args[i]=argraw(i);
    lm0_enter(p,num,lm0_args);
    linux_signal_syscall_enter(p);''')
            common.replace(p, '    return;\n  }\n  if (num > 0',
                           '    lm0_leave(p,num,lm0_args,p->trapframe->a0);\n    return;\n  }\n  if (num > 0')
            p = dest/'kernel/proc.c'
            p.write_text('#include "lm0_diagnostic.h"\n'+p.read_text())
            common.replace(p, '  linux_wait_reset(p);\n  acquire(&wait_lock);acquire(&p->lock);',
                           '  if(p->syscall_abi==ABI_LINUX)lm0_exit(p,status);\n  linux_wait_reset(p);\n  acquire(&wait_lock);acquire(&p->lock);')
            p = dest/'kernel/linux_signal.c'
            p.write_text('#include "lm0_diagnostic.h"\n'+p.read_text())
            common.replace(p, 'linux_signal_force(struct proc *p, int sig, int code, uint64 address)\n{',
                           'linux_signal_force(struct proc *p, int sig, int code, uint64 address)\n{\n  lm0_fault(p,sig,code,address);')
        products[variant] = {}
        for profile in PROFILES:
            common.run(['make', '-j4', 'build', 'PROFILE='+profile], dest,
                       work/f'build-{variant}-{profile}.log')
            conf = dest/f'build/{profile}/run.conf'
            config = dict(line.split('=',1) for line in conf.read_text().splitlines())
            products[variant][profile] = dict(root=str(dest), kernel_sha256=common.sha(dest/config['KERNEL']),
                                             fs_sha256=common.sha(dest/config['FS_IMAGE']))
    common.save(work/'build.json', products)
    patch = []
    for variant in products:
        dest = work/variant
        for p in sorted(dest.rglob('*')):
            rel = p.relative_to(dest)
            if not p.is_file() or (rel.parts[0] not in ('kernel','user') and rel!=Path('Makefile')):
                continue
            if not (ROOT/rel).exists() or common.sha(p)!=common.sha(ROOT/rel):
                patch.append(dict(variant=variant, path=str(rel), sha256=common.sha(p)))
    common.save(work/'private-patch.json', patch)


def original_invocation(original, ordinal):
    commands = original['commands']
    if (len(commands) != 24 or any(not a or a[0] != './lmbench_all' for a in commands)
            or not isinstance(ordinal, int) or not 1 <= ordinal <= 24):
        raise ValueError('select an ordinal 1..24 from the complete original inventory')
    return list(commands[ordinal-1])


def frozen_launcher(manifest):
    rows = {(r['profile'], r['libc']): r for r in manifest}
    if len(manifest) != 4 or set(rows) != {(p, l) for p in PROFILES for l in LIBCS}:
        raise ValueError('launcher requires the four complete original inventories')
    tables = []
    for profile in PROFILES:
        for libc in LIBCS:
            commands = [original_invocation(rows[profile, libc], n) for n in range(1, 25)]
            if any(len(a) >= 32 or any('\0' in word for word in a) for a in commands):
                raise ValueError('original argv exceeds launcher bounds')
            tables.append('{'+','.join('{'+','.join(json.dumps(s) for s in a)+'}' for a in commands)+'}')
    table = 'static char *const frozen[4][24][32] = {'+','.join(tables)+'};'
    return LAUNCHER.replace('/* LM0_FROZEN_COMMANDS */', table)


def execute(work, disks, profiles, libcs, variants, suite, timeout, label, ordinal=1):
    info = json.loads((work/'build.json').read_text())
    manifest = json.loads((work/'inputs.json').read_text())
    for profile in profiles:
        disk_before = common.sha(disks[profile])
        if disk_before != common.DISK_SHA[profile]:
            raise ValueError('official image changed')
        for libc in libcs:
            original = next(row for row in manifest if row['profile']==profile and row['libc']==libc)
            selected = None if suite else original_invocation(original, ordinal)
            arguments = 'suite' if suite else 'item '+str(ordinal)
            for variant in variants:
                out = work/'runs'/label/profile/libc/variant
                out.mkdir(parents=True, exist_ok=False)
                dest = Path(info[variant][profile]['root'])
                config = dict(line.split('=',1) for line in (dest/f'build/{profile}/run.conf').read_text().splitlines())
                rv = profile=='riscv-qemu'
                fs = dest/config['FS_IMAGE']
                cmd = [f'/qemu-9.2.1/bin/qemu-system-{"riscv64" if rv else "loongarch64"}',
                       '-machine','virt','-kernel',str(dest/config['KERNEL']),'-m','1G','-smp','1',
                       '-nographic','-net','none','-snapshot','-drive',
                       f'file={disks[profile]},if=none,format=raw,readonly=on,id=x0']
                if rv:
                    cmd += ['-bios','default','-cpu','rv64','-global','virtio-mmio.force-legacy=false']
                cmd += ['-device','virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0' if rv else 'virtio-blk-pci,drive=x0,romfile=',
                        '-drive',f'file={fs},if=none,format=raw,id=x1','-device',
                        'virtio-blk-device,drive=x1,bus=virtio-mmio-bus.1' if rv else 'virtio-blk-pci,drive=x1,romfile=']
                command = 'linux_run /lm0_entry '+libc+' '+arguments
                before = dict(official=disk_before, auxiliary=common.sha(fs))
                common.save(out/'command.json', dict(argv=cmd, guest=command, images_before=before,
                     observation_seconds=timeout, original_timeout='unchanged', cwd='/'+libc,
                     original_ordinal=None if suite else ordinal, original_argv=selected,
                     env=['PATH=/'+libc,'LC_ALL=C'], kernel_sha256=info[variant][profile]['kernel_sha256']))
                guest = Guest(cmd,out/'guest.log')
                error = None
                stage = 'boot'
                started = time.monotonic()
                try:
                    guest.expect(b'$ ',60)
                    stage = 'workload'
                    guest.send(command)
                    guest.expect(b'linux-run: /lm0_entry exit=',timeout)
                    guest.expect(b'$ ',30)
                except RuntimeError as exc:
                    error = str(exc)
                finally:
                    guest.close()
                raw = bytes(guest.data)
                after = dict(auxiliary=common.sha(fs))
                # The large official image is readonly in every VM. Hash it
                # before/after the serialized profile batch, not per variant.
                # An interrupted batch deliberately has no final SHA receipt.
                common.save(out/'images.json',dict(before=before,after=after,
                            official_after='pending-profile-batch'))
                if after['auxiliary']!=before['auxiliary']:
                    raise ValueError('input disk changed')
                match = re.search(rb'linux-run: /lm0_entry exit=(-?\d+)',raw)
                record = dict(profile=profile, libc=libc, variant=variant, suite=suite,
                    original_ordinal=None if suite else ordinal, original_argv=selected,
                    wall_seconds=time.monotonic()-started, observation_error=error,
                    launcher_exit=int(match[1]) if match else None,
                    group_start=f'START lmbench-{libc}'.encode() in raw,
                    group_end=f'END lmbench-{libc}'.encode() in raw,
                    select_records=[x.decode() for x in re.findall(rb'LM0-SELECT [^\r\n]+',raw)],
                    errors=[x.decode() for x in re.findall(rb'LM0-ERROR [^\r\n]+',raw)],
                    execs=[x.decode() for x in re.findall(rb'LM0-EXEC [^\r\n]+',raw)],
                    images_before=before, images_after=after,
                    stage=stage,
                    status=('boot-failure' if error and stage=='boot' else
                            'observation-timeout' if error and error.startswith('timeout ') else
                            'transport-failure' if error else
                            'nonzero-exit' if match and int(match[1]) else
                            'completed-needs-workload-audit'), pass_credit=0)
                common.save(out/'result.json',record)
                print(json.dumps(record,ensure_ascii=False),flush=True)
        disk_after = common.sha(disks[profile])
        common.save(work/'runs'/label/profile/'images.json',
                    dict(before=disk_before,after=disk_after,readonly=True))
        if disk_after!=disk_before:
            raise ValueError('official disk changed during profile batch')


def analyze(work):
    """Replay observations without treating shell exit or absent errors as PASS."""
    manifest = json.loads((work/'inputs.json').read_text())
    identities = [(r['profile'],r['libc']) for r in manifest]
    if len(identities)!=4 or set(identities)!={(p,l) for p in PROFILES for l in LIBCS}:
        raise ValueError('analysis requires the four original input identities')
    if any(len(r['commands'])!=24 or any(not a or a[0]!='./lmbench_all' for a in r['commands']) for r in manifest):
        raise ValueError('analysis requires 24 original top-level calls per identity')
    runs, ledger, errors = [], [], []
    for original in manifest:
        profile, libc = original['profile'], original['libc']
        root = work/'runs/original-script'/profile/libc
        for variant in ('reference','diagnostic'):
            p = root/variant/'result.json'
            if not p.exists():
                errors.append(f'missing {profile}/{libc}/{variant} observation')
                continue
            row = json.loads(p.read_text())
            raw = p.with_name('guest.log').read_text(errors='replace')
            entered = [int(n) for n in re.findall(r'(?m)^LM0-EXEC tid=(\d+) path=\./lmbench_all\r?$',raw)]
            exited = {int(tid):int(status) for tid,status in
                      re.findall(r'LM0-EXIT tid=(\d+) status=(-?\d+)',raw)}
            if len(entered)>24:
                errors.append(f'{profile}/{libc}: extra top-level exec identities')
            runs.append(dict(profile=profile,libc=libc,variant=variant,
                             result=str(p.relative_to(work)),status=row['status'],
                             shell_exit=row['launcher_exit'],group_start=row['group_start'],
                             group_end=row['group_end'],observed_main_execs=len(entered) if variant=='diagnostic' else None,
                             per_case_visibility='kernel lifecycle trace' if variant=='diagnostic' else 'not available',
                             pass_credit=0))
            if variant!='diagnostic':
                continue
            for ordinal, argv in enumerate(original['commands'],1):
                tid = entered[ordinal-1] if ordinal<=len(entered) else None
                records = [line for line in raw.splitlines()
                           if tid is not None and re.match(r'LM0-(?:ERROR|SELECT|EXIT) tid='+str(tid)+r'\b',line)]
                bad_select = any(line.startswith('LM0-SELECT ') and ' result=-95' in line and
                                 not re.search(r' nfds=0\b',line) for line in records)
                status = ('not-reached' if tid is None else 'harness-blocked' if bad_select else
                          'observation-incomplete' if tid not in exited else
                          'nonzero-exit' if exited[tid] else 'completed-needs-workload-audit')
                ledger.append(dict(profile=profile,libc=libc,ordinal=ordinal,argv=argv,
                                   tid=tid,main_exit=exited.get(tid),status=status,
                                   diagnostic_records=records,pass_credit=0))
    disks = []
    for profile in PROFILES:
        p = work/'runs/original-script'/profile/'images.json'
        if not p.exists():
            errors.append('missing final disk receipt: '+profile)
        else:
            row = json.loads(p.read_text());disks.append(dict(profile=profile,**row))
            if row['before']!=row['after']:
                errors.append('official disk changed: '+profile)
    common.save(work/'items.json',ledger)
    common.save(work/'verification.json',dict(stage='LM0',
        status='baseline-observations-recorded' if not errors else 'incomplete-evidence',
        errors=errors,runs=runs,items=len(ledger),official_pass_credit=0,
        source_archive_sha256=json.loads((work/'source.json').read_text())['sha256'],
        analyzer_sha256=common.sha(Path(__file__)),disks=disks,
        limitations=['outer observation limit is not an official case timeout',
                     'reference runs do not expose per-case lifecycle',
                     'diagnostic top-level identities follow the frozen original script order',
                     'shell/group completion alone does not establish the requested workload',
                     'this is not a performance comparison or full platform acceptance']))
    print(json.dumps(dict(runs=len(runs),items=len(ledger),errors=errors,official_pass_credit=0),ensure_ascii=False))
    return int(bool(errors))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('phase',choices=('prepare','inputs','build','run','analyze'))
    p.add_argument('--work',type=Path,required=True)
    p.add_argument('--rv-disk',type=Path)
    p.add_argument('--la-disk',type=Path)
    p.add_argument('--profiles',nargs='+',choices=PROFILES,default=list(PROFILES))
    p.add_argument('--libcs',nargs='+',choices=LIBCS,default=list(LIBCS))
    p.add_argument('--variants',nargs='+',choices=('reference','diagnostic'),default=['reference','diagnostic'])
    selection = p.add_mutually_exclusive_group()
    selection.add_argument('--suite',action='store_true')
    selection.add_argument('--ordinal',type=int,choices=range(1,25))
    p.add_argument('--timeout',type=int,default=60)
    p.add_argument('--label',default='first')
    a = p.parse_args()
    if a.timeout<=0 or not re.fullmatch(r'[a-zA-Z0-9_-]+',a.label):
        p.error('timeout must be positive; label must be a simple directory name')
    if a.phase in ('inputs','run') and (not a.rv_disk or not a.la_disk):
        p.error('both original disks are required')
    work = a.work.resolve()
    disks = dict(zip(PROFILES,(a.rv_disk,a.la_disk)))
    if a.phase=='prepare': common.prepare(work)
    elif a.phase=='inputs': inputs(work,disks)
    elif a.phase=='build': private_build(work)
    elif a.phase=='run': execute(work,disks,a.profiles,a.libcs,a.variants,a.suite,a.timeout,a.label,a.ordinal or 1)
    else: return analyze(work)


if __name__=='__main__':
    raise SystemExit(main())
