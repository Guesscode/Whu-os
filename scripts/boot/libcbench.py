#!/usr/bin/env python3
"""Diagnose the unchanged official libcbench in private source/disk snapshots.

prepare runs in the worktree; build/run run in an existing compatible container.
No command starts/removes containers or changes product kernel/user sources.
"""
import argparse
import collections
import csv
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tarfile
import time

ROOT = Path(__file__).resolve().parents[2]
PROFILES = ('riscv-qemu', 'loongarch-qemu')
LIBCS = ('musl', 'glibc')
DISK_SHA = {
    'riscv-qemu': '95973543db6b84a9a5e70f30da466ce292867aff5b689fb14c88dc9406e378b8',
    'loongarch-qemu': '1aa79d03cf41e2a80ae4ed43771101c1e67ec8db41c3c20b77792fe6b1b85b50',
}
LAUNCHER = r'''
#include "syscall_arch.h"
typedef unsigned long word;
#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0,$sp\n b entry\n");
#else
__asm__(".global _start\n_start:\n .option push\n .option norelax\n lla gp,__global_pointer$\n .option pop\n mv a0,sp\n tail entry\n");
#endif
static long call(word n,word x,word y,word z,word w) {
 register word a0 asm(UREG("a0"))=x,a1 asm(UREG("a1"))=y;
 register word a2 asm(UREG("a2"))=z,a3 asm(UREG("a3"))=w;
 register word a4 asm(UREG("a4"))=0,a5 asm(UREG("a5"))=0;
 register word a7 asm(UREG("a7"))=n;
 asm volatile(USER_SYSCALL : "+r"(a0):"r"(a1),"r"(a2),"r"(a3),"r"(a4),"r"(a5),"r"(a7):"memory");return a0;
}
static int equal(char *a,char *b){while(*a && *a==*b){a++;b++;}return *a==*b;}
static void end(int n){call(94,n,0,0,0);for(;;){}}
void entry(word *s) {
 if(s[0]!=2)end(2);
 int musl=equal((char *)s[2],"musl");
 if(!musl && !equal((char *)s[2],"glibc"))end(2);
 long rc=call(34,-100,(word)"/tmp",0755,0);
 if(rc && rc!=-17)end(125);
 if(call(40,(word)"/dev/vda3",(word)"/tmp",(word)"ext4",0))end(124);
 long child=call(220,17,0,0,0);if(child<0)end(123);
 if(child) {
   int status=-1;
   long waited=call(260,child,(word)&status,0,0);
   long unmounted=call(39,(word)"/tmp",0,0,0);
   end(waited!=child || status || unmounted?122:0);
 }
 char *dir=musl?"/musl":"/glibc";
 if(call(49,(word)dir,0,0,0))end(126);
 char *program=musl?"/musl/busybox":"/glibc/busybox";
 char *argv[]={"busybox","ash","./libcbench_testcode.sh",0};
 char *env[]={musl?"PATH=/musl":"PATH=/glibc","LC_ALL=C",0};
 call(221,(word)program,(word)argv,(word)env,0);end(127);
}
'''
HEADER = '''struct proc;
void p4_enter(struct proc *, unsigned long, unsigned long *);
void p4_leave(struct proc *, unsigned long, unsigned long *, unsigned long);
void p4_exit(struct proc *, int);
void p4_fault(struct proc *, int, int, unsigned long);
'''
DIAGNOSTIC = r'''
#include "types.h"
#include "param.h"
#include "arch.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "page.h"
#include "p4_diagnostic.h"
extern struct proc proc[NPROC];
struct error { int nr,count; long result; uint64 a,b,c,d,e,f; };
struct record {
 uint64 cookie,calls,read,write,shortio,eof,clones,threads,clone_fail;
 uint64 maps,mapfail,maplen,brks,brkrefuse,brkpeak,vmpeak,rsspeak,vmas,used,minfree,last;
 int nerr,overflow;struct error err[16];
};
static struct record records[NPROC];
static struct record *get(struct proc *p) {
 struct record *r=&records[p-proc];
 if(r->cookie!=p->task_cookie){memset(r,0,sizeof(*r));r->cookie=p->task_cookie;r->minfree=~0UL;}
 return r;
}
static void resources(struct proc *p,struct record *r) {
 struct page_stats pages;page_get_stats(&pages);
 if(pages.free_pages<r->minfree)r->minfree=pages.free_pages;
 mm_pt_lock(p->mm);
 if(p->mm->published_vm_bytes>r->vmpeak)r->vmpeak=p->mm->published_vm_bytes;
 if(p->mm->published_resident_pages>r->rsspeak)r->rsspeak=p->mm->published_resident_pages;
 if(p->mm->linux_brk>r->brkpeak)r->brkpeak=p->mm->linux_brk;
 uint v=0;for(int i=0;i<p->mm->vma.count;i++)if(linux_vma_at(&p->mm->vma,i)->end)v++;
 if(v>r->vmas)r->vmas=v;
 mm_pt_unlock(p->mm);
 uint used=0;for(struct proc *q=proc;q<proc+NPROC;q++){
  acquire(&q->lock);if(q->state!=UNUSED)used++;release(&q->lock);
 }
 if(used>r->used)r->used=used;
}
void p4_enter(struct proc *p,uint64 nr,uint64 *args) {
 (void)args;struct record *r=get(p);r->last=nr;r->calls++;
}
void p4_leave(struct proc *p,uint64 nr,uint64 *a,uint64 value) {
 struct record *r=get(p);long result=(long)value;
 if(nr==56 || nr==221) {
  char path[128];if(copyinstr(p->mm->root,p->mm->sz,path,a[nr==56?1:0],sizeof(path)))safestrcpy(path,"<unreadable>",sizeof(path));
  printk("P4-PATH tid=%d nr=%lu path=%s flags=%lx result=%ld\n",proc_tid(p),nr,path,nr==56?a[2]:0,result);
 }
 if(nr==220){r->clones++;if(a[0]&0x10000)r->threads++;
  if(result<0) {
   if(!r->clone_fail && result==-11) {
    uint states[8]={0};uint running=0,sleeping=0;
    for(struct proc *q=proc;q<proc+NPROC;q++) {
     acquire(&q->lock);states[q->state]++;
     if(q->state!=UNUSED && q->group==p->group) {
      struct record *other=&records[q-proc];
      if(q->state==SLEEPING && other->last==98)sleeping++;
      if(q->state==RUNNABLE)running++;
     }
     release(&q->lock);
    }
    printk("P4-FIRST-CLONE-PRESSURE tid=%d unused=%u used=%u sleeping=%u runnable=%u running=%u zombie=%u group_runnable=%u group_futex_sleep=%u\n",proc_tid(p),states[0],states[1],states[2],states[3],states[4],states[5],running,sleeping);
   }
   r->clone_fail++;
  }
  if(!(a[0]&0x10000))printk("P4-CLONE tid=%d tgid=%d child=%ld flags=%lx\n",proc_tid(p),proc_tgid(p),result,a[0]);
 }
 if(nr==260 && result>0){int status=-1;
  if(!a[1] || copyin(p->mm->root,p->mm->sz,(char *)&status,a[1],4))status=-1;
  printk("P4-WAIT tid=%d child=%ld status=%d\n",proc_tid(p),result,status);
 }
 if((nr==63 || nr==64 || nr==65 || nr==66) && a[0]>2 && result>=0){
  uint64 wanted=a[2];int reading=nr==63 || nr==65;
  if(nr==65 || nr==66){
   wanted=0;
   for(uint64 i=0;i<a[2] && i<1024;i++){
    uint64 v[2];if(copyin(p->mm->root,p->mm->sz,(char *)v,a[1]+i*16,16)){wanted=~0UL;break;}
    if(v[1]>~0UL-wanted){wanted=~0UL;break;}wanted+=v[1];
   }
  }
  if(reading)r->read+=result;else r->write+=result;
  if((uint64)result<wanted)r->shortio++;
  if(reading && !result)r->eof++;
 }
 if(nr==222){r->maps++;if(result<0)r->mapfail++;if(a[1]>r->maplen)r->maplen=a[1];}
 if(nr==214){r->brks++;if(a[0] && value!=a[0])r->brkrefuse++;}
 if(result<0){int i;for(i=0;i<r->nerr;i++)if(r->err[i].nr==(int)nr && r->err[i].result==result)break;
  if(i<16){if(i==r->nerr){r->nerr++;
    if(nr==222)printk("P4-FIRST-MAP-ERROR tid=%d result=%ld a0=%lx a1=%lx a2=%lx a3=%lx a4=%lx a5=%lx\n",proc_tid(p),result,a[0],a[1],a[2],a[3],a[4],a[5]);
   }r->err[i].nr=nr;r->err[i].count++;r->err[i].result=result;
   r->err[i].a=a[0];r->err[i].b=a[1];r->err[i].c=a[2];r->err[i].d=a[3];r->err[i].e=a[4];r->err[i].f=a[5];}else r->overflow++;
 }
 if(nr==220 || nr==222 || nr==214 || nr==215 || nr==221)resources(p,r);
}
void p4_exit(struct proc *p,int status) {
 struct record *r=get(p);resources(p,r);
 // Worker task exit is not a separate benchmark result. Its parent records
 // clone failures; unexpected worker errors are still emitted below.
 if(proc_tid(p)==proc_tgid(p)) {
  printk("P4-EXIT tid=%d tgid=%d cookie=%lu status=%d fatal=%d last=%lu calls=%lu read=%lu write=%lu short=%lu eof=%lu clones=%lu threads=%lu clone_fail=%lu maps=%lu mapfail=%lu maplen=%lu brks=%lu brkrefuse=%lu brkpeak=%lx vmpeak=%lu rsspeak=%lu vmas=%lu used=%lu minfree=%lu overflow=%d\n",
   proc_tid(p),proc_tgid(p),r->cookie,status,p->group->fatal_signum,r->last,r->calls,r->read,r->write,r->shortio,r->eof,r->clones,r->threads,r->clone_fail,r->maps,r->mapfail,r->maplen,r->brks,r->brkrefuse,r->brkpeak,r->vmpeak,r->rsspeak,r->vmas,r->used,r->minfree,r->overflow);
 }
 if(proc_tid(p)!=proc_tgid(p) && !status && !p->group->fatal_signum)return;
 for(int i=0;i<r->nerr;i++){struct error *e=&r->err[i];
  printk("P4-ERROR tid=%d nr=%d result=%ld count=%d a0=%lx a1=%lx a2=%lx a3=%lx a4=%lx a5=%lx\n",proc_tid(p),e->nr,e->result,e->count,e->a,e->b,e->c,e->d,e->e,e->f);
 }
}
void p4_fault(struct proc *p,int sig,int code,uint64 address) {
 printk("P4-FAULT tid=%d sig=%d code=%d address=%lx pc=%lx sp=%lx stack_lo=%lx stack_hi=%lx\n",proc_tid(p),sig,code,address,p->trapframe->epc,p->trapframe->sp,p->mm->linux_brk_min-LINUX_USERSTACK*PGSIZE,p->mm->linux_brk_min);
}
'''


def save(path, value):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2) + '\n')


def sha(path):
    h = hashlib.sha256()
    with Path(path).open('rb') as f:
        for block in iter(lambda: f.read(1048576), b''):
            h.update(block)
    return h.hexdigest()


def run(argv, cwd, log):
    with log.open('wb') as f:
        p = subprocess.run(argv, cwd=cwd, stdout=f, stderr=subprocess.STDOUT)
    save(log.with_suffix('.command.json'), dict(argv=argv, exit=p.returncode))
    if p.returncode:
        raise RuntimeError(f'{log}: exit {p.returncode}')


def prepare(work):
    work.mkdir(parents=True, exist_ok=False)
    paths = subprocess.check_output(['git', 'ls-files', '--cached', '--others', '--exclude-standard', '-z'], cwd=ROOT).decode().split('\0')
    paths += ['scripts/boot/libcbench.py']
    paths = sorted({p for p in paths if p and (p.split('/')[0] in
                    ('kernel', 'user', 'mk', 'mkfs', 'scripts') or p in ('Makefile', 'README'))})
    records = [dict(path=p, sha256=sha(ROOT/p), mode=(ROOT/p).stat().st_mode & 0o777)
               for p in paths]
    with tarfile.open(work/'source.tar', 'w') as tar:
        for p in paths:
            tar.add(ROOT/p, arcname=p, recursive=False)
    save(work/'source.json', dict(head=subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=ROOT).decode().strip(),
                                 files=records, sha256=sha(work/'source.tar'),
                                 product_changes=sorted(set(
                                     subprocess.check_output(['git','diff','--name-only','--','kernel','user','Makefile','mk'],cwd=ROOT).decode().splitlines()+
                                     subprocess.check_output(['git','ls-files','--others','--exclude-standard','--','kernel','user','Makefile','mk'],cwd=ROOT).decode().splitlines()))))


def replace(path, old, new):
    text = path.read_text()
    if text.count(old) != 1:
        raise RuntimeError(f'{path}: expected exactly one patch context {old[:60]!r}')
    path.write_text(text.replace(old, new))


def generate(reference, diagnostic):
    for dest in (reference, diagnostic):
        (dest/'user/p4_entry.c').write_text(LAUNCHER)
        replace(dest/'Makefile', 'UPROGS := $(addprefix $(B)/user/_,$(NAMES))',
                'NAMES += p4_entry\nUPROGS := $(addprefix $(B)/user/_,$(NAMES))')
        with (dest/'Makefile').open('a') as f:
            f.write('''
$(B)/user/_p4_entry: user/p4_entry.c $(B)/user-config.stamp
\t@mkdir -p $(@D)
\t$(CC) $(UFLAGS) -g0 -nostdlib -static -no-pie -Wl,--strip-all,-Ttext-segment=0x10000,-z,max-page-size=4096 -o $@ $<
''')
    (diagnostic/'kernel/p4_diagnostic.h').write_text(HEADER)
    (diagnostic/'kernel/p4_diagnostic.c').write_text(DIAGNOSTIC)
    p = diagnostic/'kernel/syscall.c'
    replace(p, '#include "futex.h"', '#include "futex.h"\n#include "p4_diagnostic.h"')
    replace(p, '    linux_signal_syscall_enter(p);', '''    uint64 p4_args[6];for(int i=0;i<6;i++)p4_args[i]=argraw(i);
    p4_enter(p,num,p4_args);
    linux_signal_syscall_enter(p);''')
    replace(p, '    return;\n  }\n  if (num > 0',
            '    p4_leave(p,num,p4_args,p->trapframe->a0);\n    return;\n  }\n  if (num > 0')
    p = diagnostic/'kernel/proc.c'
    p.write_text('#include "p4_diagnostic.h"\n'+p.read_text())
    replace(p, '  linux_wait_reset(p);\n  acquire(&wait_lock);acquire(&p->lock);',
            '  if(p->syscall_abi==ABI_LINUX)p4_exit(p,status);\n  linux_wait_reset(p);\n  acquire(&wait_lock);acquire(&p->lock);')
    p = diagnostic/'kernel/linux_signal.c'
    p.write_text('#include "p4_diagnostic.h"\n'+p.read_text())
    replace(p, 'linux_signal_force(struct proc *p, int sig, int code, uint64 address)\n{',
            'linux_signal_force(struct proc *p, int sig, int code, uint64 address)\n{\n  p4_fault(p,sig,code,address);')


def build(work, test_programs):
    if (ROOT/'.git').exists() or ROOT != work/'source':
        raise RuntimeError('build requires <work>/source, a private source-only snapshot')
    reference, diagnostic = work/'reference', work/'diagnostic'
    for dest in (reference, diagnostic):
        shutil.copytree(ROOT, dest)
    generate(reference, diagnostic)
    for variant, dest in (('reference', reference), ('diagnostic', diagnostic)):
        for profile in PROFILES:
            run(['make', '-j4', 'build', f'PROFILE={profile}', 'TEST_PROGRAMS='+ ' '.join(test_programs)], dest,
                work/f'build-{variant}-{profile}.log')
    save(work/'build.json', {variant: {profile: {
        'root': str(dest), 'kernel_sha256': sha(dest/f'build/{profile}/kernel.elf'),
        'runconf': (dest/f'build/{profile}/run.conf').read_text()}
        for profile in PROFILES} for variant, dest in (('reference', reference), ('diagnostic', diagnostic))})
    patched = []
    for dest in (reference, diagnostic):
        for p in dest.rglob('*'):
            rel = p.relative_to(dest)
            if not p.is_file() or rel.parts[0] not in ('kernel', 'user') and rel != Path('Makefile'):
                continue
            original = ROOT/rel
            if not original.exists() or sha(p) != sha(original):
                patched.append(dict(path=str(p.relative_to(work)), sha256=sha(p)))
    save(work/'private-patch.json', patched)


def inputs(work, disks):
    from busybox import image_cat
    result = {}
    for profile, disk in disks.items():
        before = sha(disk)
        if before != DISK_SHA[profile]:
            raise RuntimeError(f'{profile}: unexpected official disk SHA')
        groups = {}
        for libc in LIBCS:
            directory = work/'inputs'/profile/libc
            directory.mkdir(parents=True, exist_ok=True)
            files = {}
            for name in ('libcbench_testcode.sh', 'libc-bench', 'busybox'):
                data = image_cat(disk, f'/{libc}/{name}', directory/(name+'.debugfs.log'))
                (directory/name).write_bytes(data)
                files[name] = dict(bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
                if name == 'libc-bench':
                    h = struct.unpack_from('<16sHHIQQQIHHHHHH', data)
                    if h[2] != (243 if profile == 'riscv-qemu' else 258):
                        raise RuntimeError('wrong ELF machine')
                    ph = [struct.unpack_from('<IIQQQQQQ', data, h[5]+i*h[9]) for i in range(h[10])]
                    files[name].update(elf_type=h[1], machine=h[2], static=not any(p[0] in (2, 3) for p in ph))
                    if not files[name]['static']:
                        raise RuntimeError('new dynamic input requires explicit loader audit')
            script = (directory/'libcbench_testcode.sh').read_text()
            if script.count('./libc-bench') != 1 or f'START libcbench-{libc}' not in script:
                raise RuntimeError('unexpected official script')
            instructions = work/'instruction'
            instructions.mkdir(exist_ok=True)
            run(['llvm-objdump', '-d', '--no-show-raw-insn', str(directory/'libc-bench')],
                ROOT, instructions/f'{profile}-{libc}.txt')
            groups[libc] = files
        result[profile] = dict(before_sha256=before, libc=groups)
    save(work/'inputs.json', result)


def execute(work, disks, timeout, variants, profiles=PROFILES, libcs=LIBCS):
    from smoke import Guest
    if (work/'results').exists() or (work/'results.json').exists():
        raise RuntimeError('results already exist; use a new evidence directory instead of overwriting')
    info = json.loads((work/'build.json').read_text())
    results = []
    for profile in profiles:
        for libc in libcs:
            for variant in variants:
                root = Path(info[variant][profile]['root'])
                config = dict(line.split('=', 1) for line in (root/f'build/{profile}/run.conf').read_text().splitlines())
                rv = profile == 'riscv-qemu'
                cmd = [f'/qemu-9.2.1/bin/qemu-system-{"riscv64" if rv else "loongarch64"}', '-machine', 'virt',
                       '-kernel', str(root/config['KERNEL']), '-m', '1G', '-smp', '1', '-nographic', '-net', 'none',
                       '-snapshot', '-drive', f"file={root/config['FS_IMAGE']},if=none,format=raw,id=x0"]
                if rv:
                    cmd += ['-bios', 'default', '-cpu', 'rv64', '-global', 'virtio-mmio.force-legacy=false']
                cmd += ['-device', 'virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0' if rv else 'virtio-blk-pci,drive=x0,romfile=',
                        '-drive', f'file={disks[profile]},if=none,format=raw,readonly=on,id=x1', '-device',
                        'virtio-blk-device,drive=x1,bus=virtio-mmio-bus.1' if rv else 'virtio-blk-pci,drive=x1,romfile=']
                directory = work/'results'/profile/libc/variant
                directory.mkdir(parents=True, exist_ok=True)
                save(directory/'command.json', dict(argv=cmd, guest='linux_run /p4_entry '+libc,
                     cpus=1, memory='1G', outer_diagnostic_watchdog_seconds=timeout,
                     original_per_case_timeout='none in official script', cwd='/'+libc,
                     env=['PATH=/'+libc, 'LC_ALL=C'], official_disk_sha256=DISK_SHA[profile],
                     fs_before=sha(root/config['FS_IMAGE'])))
                g = Guest(cmd, directory/'guest.log')
                error = None
                started = time.monotonic()
                try:
                    g.expect(b'$ ', 60)
                    g.send('linux_run /p4_entry '+libc)
                    g.expect(b'linux-run: /p4_entry exit=', timeout)
                    g.expect(b'$ ', 60)
                except RuntimeError as exc:
                    error = str(exc)
                finally:
                    g.close()
                raw = bytes(g.data)
                row = dict(profile=profile, libc=libc, variant=variant, transport_error=error,
                           wall_seconds=time.monotonic()-started, log=str(directory/'guest.log'),
                           fs_after=sha(root/config['FS_IMAGE']))
                match = re.search(rb'linux-run: /p4_entry exit=(-?\d+)', raw)
                row['shell_exit'] = int(match[1]) if match else None
                row['labels'] = [m.decode() for m in re.findall(rb'(?m)^b_[^\r\n]+', raw)]
                row['timing_rows'] = len(re.findall(rb'  time: [^\r\n]+', raw))
                row['group_start'] = f'START libcbench-{libc}'.encode() in raw
                row['group_end'] = f'END libcbench-{libc}'.encode() in raw
                row['fault_lines'] = [m.decode(errors='replace') for m in re.findall(rb'(?m)^(?:usertrap|P4-FAULT)[^\r\n]*', raw)]
                results.append(row)
                save(directory/'verification.json', row)
                save(work/'results.json', results)
                print(json.dumps({k:v for k,v in row.items() if k not in ('fault_lines', 'labels', 'log')}) ,flush=True)
    input_record = json.loads((work/'inputs.json').read_text())
    for profile, disk in disks.items():
        after = sha(disk)
        input_record[profile]['after_sha256'] = after
        if after != DISK_SHA[profile]:
            raise RuntimeError('official disk drift')
    save(work/'inputs.json', input_record)


def audit_instructions(work):
    W=work
    def sext32(x):return x-(1<<32) if x&(1<<31) else x

    def audit(profile,libc):
     data=(W/'inputs'/profile/libc/'libc-bench').read_bytes();h=struct.unpack_from('<16sHHIQQQIHHHHHH',data)
     loads=[struct.unpack_from('<IIQQQQQQ',data,h[5]+i*h[9]) for i in range(h[10])]
     def memory(va,n):
      for p in loads:
       if p[0]==1 and p[3]<=va and va+n<=p[3]+p[5]:return data[p[2]+va-p[3]:p[2]+va-p[3]+n]
      raise ValueError(hex(va))
     labels={}
     for m in re.finditer(rb'b_[a-z0-9_]+ \([^\x00\r\n]*\)\x00',data):
      for p in loads:
       if p[0]==1 and p[2]<=m.start()<p[2]+p[5]:labels[p[3]+m.start()-p[2]]=m.group()[:-1].decode()
     text=(W/'instruction'/f'{profile}-{libc}.txt').read_text()
     instructions=[]
     for line in text.splitlines():
      m=re.match(r'\s*([a-f0-9]+):\s+(\S+)\s*(.*)',line)
      if m:instructions.append((int(m[1],16),m[2],m[3].split(' <')[0].strip(),line))
     def emulate(reg,pc,op,args):
      a=[p.strip().lstrip('$') for p in args.split(',')]
      try:
       if op in ('lui','lu12i.w'):reg[a[0]]=sext32((int(a[1],0)<<12)&0xffffffff)
       elif op=='auipc':reg[a[0]]=pc+(int(a[1],0)<<12)
       elif op=='pcalau12i':reg[a[0]]=(pc&~4095)+(int(a[1],0)<<12)
       elif op in ('li',):reg[a[0]]=int(a[1],0)
       elif op in ('mv','move'):reg[a[0]]=reg.get(a[1])
       elif op in ('addi','addiw','addi.d'):
        reg[a[0]]=None if reg.get(a[1]) is None else reg[a[1]]+int(a[2],0)
       elif op=='ori':reg[a[0]]=None if reg.get(a[1]) is None else reg[a[1]]|int(a[2],0)
       elif op in ('add','add.d','sub','sub.d'):
        reg[a[0]]=None if any(reg.get(r) is None for r in a[1:]) else reg[a[1]]+(-reg[a[2]] if op.startswith('sub') else reg[a[2]])
       elif op=='ld':
        m=re.match(r'(-?(?:0x[0-9a-f]+|[0-9]+))\((\w+)\)',a[1])
        reg[a[0]]=None if not m or reg.get(m[2]) is None else int.from_bytes(memory(reg[m[2]]+int(m[1],0),8),'little')
       elif op=='ld.d':
        reg[a[0]]=None if reg.get(a[1]) is None else int.from_bytes(memory(reg[a[1]]+int(a[2],0),8),'little')
      except (ValueError,IndexError):
       if a:reg[a[0]]=None
     reg={'zero':0};calls=[]
     for pc,op,args,line in instructions:
      emulate(reg,pc,op,args)
      if op in ('jal','bl'):
       label=labels.get(reg.get('a0'))
       try:target=int(args.split(',')[-1],0)+(pc if op=='bl' else 0)
       except ValueError:target=None
       if label and reg.get('a1') is not None:calls.append(dict(pc=pc,target=target,label=label,function=reg['a1']))
       for r in ['a'+str(i) for i in range(8)]+['t'+str(i) for i in range(9)]:reg[r]=None
     target,count=collections.Counter(c['target'] for c in calls).most_common(1)[0]
     chosen=[c for c in calls if c['target']==target]
     assert len(chosen)==27,(profile,libc,len(chosen))
     byaddr={i[0]:k for k,i in enumerate(instructions)}
     for c in chosen:
      reg={'sp':0,'zero':0};idx=byaddr[c['function']];window=[]
      for pc,op,args,line in instructions[idx:idx+45]:
       if op in ('jal','bl','jirl'):break
       emulate(reg,pc,op,args);window.append(line)
      c.update(function_hex=hex(c['function']),prologue_stack_bytes=-reg['sp'] if reg.get('sp') is not None else None,prologue=window)
     return dict(profile=profile,libc=libc,run_bench=hex(target),verified_call_count=len(chosen),calls=chosen)
    rows=[audit(p,l) for p in PROFILES for l in LIBCS]
    save(work/"instruction-audit.json",rows)
    return rows


def analyze(work):
    rows = json.loads((work/'results.json').read_text())
    audit = {(r['profile'], r['libc']):r for r in audit_instructions(work)}
    ledger = []
    for row in rows:
        # Container paths in the execution record remain original evidence.
        local_log = work/'results'/row['profile']/row['libc']/row['variant']/'guest.log'
        raw = local_log.read_text(errors='replace')
        waits = [dict(tid=int(a), child=int(b), status=int(c)) for a,b,c in
                 re.findall(r'P4-WAIT tid=(\d+) child=(-?\d+) status=(-?\d+)', raw)]
        row['waits'] = waits
        row['failed_waits'] = [w for w in waits if w['status'] != 0]
        row['exit_records'] = [dict(re.findall(r'(\w+)=([^ ]+)', line)) for line in
                              re.findall(r'P4-EXIT [^\r\n]+', raw)]
        row['error_records'] = re.findall(r'P4-ERROR [^\r\n]+', raw)
        row['functional_status'] = ('diagnostic-window-exhausted' if row['transport_error'] else
                                    'fail' if row['fault_lines'] or row['failed_waits'] or not row['group_end'] or row['shell_exit'] else
                                    'requires-per-item-semantic-audit')
        if row['variant'] != 'diagnostic':
            continue
        clones = [dict(tid=int(a), child=int(b), flags=int(c,16)) for a,b,c in
                  re.findall(r'P4-CLONE tid=(\d+) tgid=\d+ child=(-?\d+) flags=([0-9a-f]+)',raw)]
        # The original script's shell has at most three direct subprocesses;
        # the audited benchmark parent has up to 27 sequential fork/wait calls.
        counts = collections.Counter(c['tid'] for c in clones)
        parent, attempts = counts.most_common(1)[0] if counts else (None,0)
        if attempts <= 3:
            row['ledger_status'] = 'cannot identify benchmark parent; no inferred identities'
            continue
        row['benchmark_parent'] = parent
        row['ledger_status'] = 'ordered original calls plus diagnostic fork/wait identities'
        children = [c['child'] for c in clones if c['tid']==parent]
        completed = {w['child']:w['status'] for w in waits if w['tid']==parent}
        exits = {int(e['tid']):e for e in row['exit_records']}
        for i, call in enumerate(audit[row['profile'], row['libc']]['calls']):
            child = children[i] if i < len(children) else None
            status = completed.get(child)
            record = exits.get(child,{})
            state = 'not-reached-within-window' if child is None else 'child-not-reaped-within-window'
            if child is not None and child < 0:
                state = 'fork-failed'
            elif status is not None:
                if status & 127: state = 'signal-'+str(status & 127)
                elif status: state = 'exit-'+str(status >> 8)
                elif int(record.get('clone_fail',0)): state = 'ignored-thread-creation-failures'
                elif call['label'].startswith(('b_pthread_createjoin_serial1','b_pthread_create_serial1')) and int(record.get('threads',0)) != (2500 if row['profile']=='riscv-qemu' else 10):
                    state = 'incomplete-original-thread-workload'
                elif call['label'].startswith('b_pthread_createjoin_serial2') and int(record.get('threads',0)) != 2500:
                    state = 'incomplete-original-thread-workload'
                elif call['label'].startswith('b_pthread_uselesslock') and int(record.get('threads',0)) != 1:
                    state = 'incomplete-original-thread-workload'
                elif call['label'].startswith('b_stdio_') and (int(record.get('write',0))!=5000000 or int(record.get('read',0))!=5000000):
                    state = 'incomplete-stdio-workload'
                else: state = 'returned-zero-semantic-audit-required'
            ledger.append(dict(profile=row['profile'],libc=row['libc'],ordinal=i+1,label=call['label'],
                               function=call['function_hex'],child=child,wait_status=status,state=state,
                               output_label_seen=call['label'] in row['labels'],
                               read_bytes=record.get('read'),write_bytes=record.get('write'),
                               clone_failures=record.get('clone_fail'),thread_creations=record.get('threads'),
                               mmap_failures=record.get('mapfail'),brk_refusals=record.get('brkrefuse'),observed_vm_peak=record.get('vmpeak'),
                               observed_vma_peak=record.get('vmas')))
    if ledger:
        with (work/'items.csv').open('w',newline='') as f:
            writer=csv.DictWriter(f,fieldnames=list(ledger[0]));writer.writeheader();writer.writerows(ledger)
    save(work/'items.json',ledger)
    source=json.loads((work/'source.json').read_text())
    save(work/'verification.json', dict(scope='original libcbench diagnostics; product snapshot and changes are bound in source.json',
         head=source['head'],source_archive_sha256=source['sha256'],source_files=len(source['files']),
         source_manifest='source.json',artifact_binding='artifact-binding.json',reader_checks='reader-checks.json',
         source_archive='source.tar',input_manifest='inputs.json',stage='P4 followup' if source.get('product_changes') else 'P4.0',
         stage_status='first diagnostic matrix and classification completed; full P4 acceptance incomplete',
         results=rows, original_libctest='E76 792/868 retained; four original libc defects retained',
         product_kernel_user_changed=bool(source.get('product_changes')), official_pass_credit=0,
         limitations=['resource peaks are sampled at syscall/lifecycle boundaries',
                      'successful exec path text may refer to old user addresses; not used for identity',
                      'diagnostic-window exhaustion is not an official per-case timeout',
                      'zero exit and timing alone do not prove complete work']))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('phase', choices=('prepare', 'build', 'inputs', 'run', 'analyze'))
    p.add_argument('--work', type=Path, required=True)
    p.add_argument('--rv-disk', type=Path)
    p.add_argument('--la-disk', type=Path)
    p.add_argument('--test-programs', nargs='*', default=[])
    p.add_argument('--timeout', type=int, default=120)
    p.add_argument('--profiles', nargs='+', choices=PROFILES, default=list(PROFILES))
    p.add_argument('--libcs', nargs='+', choices=LIBCS, default=list(LIBCS))
    p.add_argument('--variants', nargs='+', choices=('reference', 'diagnostic'), default=['reference', 'diagnostic'])
    a = p.parse_args()
    if a.timeout <= 0:
        p.error('timeout must be positive')
    work = a.work.resolve()
    if a.phase in ('inputs', 'run') and (not a.rv_disk or not a.la_disk):
        p.error('both original disks are required')
    disks = dict(zip(PROFILES, (a.rv_disk, a.la_disk)))
    if a.phase == 'prepare': prepare(work)
    elif a.phase == 'build': build(work,a.test_programs)
    elif a.phase == 'inputs': inputs(work, disks)
    elif a.phase == 'run': execute(work, disks, a.timeout, a.variants, a.profiles, a.libcs)
    else: analyze(work)


if __name__ == '__main__':
    main()
