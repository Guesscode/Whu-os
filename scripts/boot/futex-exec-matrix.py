#!/usr/bin/env python3
"""Futex/exec transition matrix; source-only Docker snapshot and QEMU9.2.1.

The public C modes use an unchanged production kernel. Private modes add only
an exec/futex overlay inside an extracted source copy, record two actual lifecycle
cut points, and simulate one recoverable precommit error. No diagnostic syscall
or source-file change is made in the caller's worktree. Native disks use QEMU
snapshot; this runner neither needs nor mounts the official test image.

Host example:
  python futex-exec-matrix.py --source source.tar --output proof/pr7-run \
    --test-source futex-exec-matrix.c --docker /path/to/docker-client

--prepare-only creates the exact fixture and patch manifests without building
or running a guest. The parent can review these before executing the matrix.
"""
import argparse
import datetime
import difflib
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import traceback
import uuid

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
EXPECTED_IMAGE = 'sha256:85dec949df7cef41fd03d30c6ad69f952204540e18d2c62bced9d2e262fef12d'
QEMU = {'riscv-qemu': '/submission-qemu/bin/qemu-system-riscv64',
        'loongarch-qemu': '/submission-qemu/bin/qemu-system-loongarch64'}
PUBLIC = [('public-wake', 7), ('public-time100', 8), ('public-time200', 9)]
PRIVATE = [('abort-wake', 1), ('abort-time100', 2), ('abort-time200', 3),
           ('commit', 4), ('stop-wake', 5), ('stop-time200', 6),
           ('abort-requeue-wake', 10), ('abort-requeue-time200', 11),
           ('commit-requeue', 12), ('stop-requeue-wake', 13), ('stop-requeue-time200', 14)]
EXEC_MODES = {1, 2, 3, 4, 10, 11, 12}
COMMIT_MODES = {4, 12}
ABORT_MODES = {1, 2, 3, 10, 11}
REQUEUE_MODES = {10, 11, 12, 13, 14}
TIMEOUT_MODES = {2, 3, 6, 8, 9, 11, 14}
PRIVATE_EXEC_HELPER = '// PRIVATE DIAGNOSTIC OVERLAY ONLY. No syscall or production contract added.\n#include "boot/boot.h"\n#define FX8_PRIVATE_MAGIC 0x4655584558454338UL\n#define FX8_WORD_INDEX 22\n#define FX8_TARGET_INDEX 30\nint fx8_private_lookup(struct mm_context *,uint64,uint64[14]);\nvoid fx8_private_snapshot(void *,uint64[14]);\nstatic struct proc *fx8_waiter;\nstatic void *fx8_node;\nstatic uint64 fx8_cookie,fx8_deadline,fx8_key_owner,fx8_key_word;\nstatic uint64\nfx8_private_control(struct proc *p,int *mode)\n{\n  if(p->syscall_abi!=ABI_LINUX)return 0;\n  uint64 address=p->trapframe->a3,header[2];\n  if(!address || (address&(PGSIZE-1)) ||\n     copyin(p->mm->root,p->mm->sz,(char *)header,address,sizeof(header))<0 ||\n     header[0]!=FX8_PRIVATE_MAGIC ||\n     !((header[1]>=1 && header[1]<=4) || (header[1]>=10 && header[1]<=12)))return 0;\n  *mode=header[1];return address;\n}\nstatic uint64\nfx8_read(struct proc *p,uint64 address,int index)\n{\n  uint64 value;\n  if(copyin(p->mm->root,p->mm->sz,(char *)&value,address+index*sizeof(value),sizeof(value))<0)\n    panic("FX8 private read pointer");\n  return value;\n}\nstatic void\nfx8_write(struct proc *p,uint64 address,int index,uint64 value)\n{\n  if(copyout(p->mm->root,p->mm->sz,address+index*sizeof(value),(char *)&value,sizeof(value))<0)\n    panic("FX8 private write pointer");\n}\nstatic void\nfx8_private_before_prepare(struct proc *p)\n{\n  int mode=0;uint64 address=fx8_private_control(p,&mode);\n  if(!address)return;\n  // New image loading is complete before the timed WAIT starts. Do not spend\n  // its original 100/200ms deadline loading an ELF from the native disk.\n  fx8_write(p,address,2,1);\n  uint64 begin=r_time();\n  for(;;){\n    uint64 info[14];\n    if(fx8_read(p,address,3) && fx8_private_lookup(p->mm,address+FX8_WORD_INDEX*sizeof(uint64),info)){\n      struct proc *q=(void *)info[0];\n      if(info[3]!=3 || (long)info[4]!=0x7fffffff || info[5]!=2 || !info[6] || info[7] ||\n         info[10]!=address+FX8_WORD_INDEX*sizeof(uint64) || info[11]!=0 || info[12]!=0 ||\n         info[13]!=0xffffffffU)\n        panic("FX8 private initial queue/key mismatch");\n      uint64 cookie=fx8_read(p,address,25),wanted_tid=fx8_read(p,address,4);\n      // futex_lock has already been released. In production the opposite\n      // order futex_lock -> task lock is used by wakeup; never invert it.\n      proc_signal_lock();acquire(&q->lock);\n      int ready=q!=p && q->group==p->group && q->task_cookie==cookie &&\n                q->pid==(int)wanted_tid && q->state==SLEEPING && q->chan==(void *)info[1] &&\n                q->trapframe->a7==98 && q->wait_restart.active && q->wait_restart.nr==98 &&\n                q->wait_restart.buffer==(void *)info[1];\n      release(&q->lock);proc_signal_unlock();\n      if(ready){\n        fx8_waiter=q;fx8_node=(void *)info[1];fx8_cookie=cookie;fx8_deadline=info[2];\n        fx8_key_owner=info[8];fx8_key_word=info[9];\n        printk("FX8-SLEEP tid=%lu cookie=%lu deadline=%lu\\n",wanted_tid,cookie,fx8_deadline);\n        return;\n      }\n    }\n    if(r_time()-begin>5*clock_frequency())panic("FX8 private initial waiter timeout");\n    yield();\n  }\n}\nstatic void\nfx8_private_parked(struct proc *p)\n{\n  uint64 begin=r_time();\n  for(;;){\n    proc_signal_lock();acquire(&fx8_waiter->lock);\n    int retained=p->group->phase==GROUP_EXEC_PREPARE &&\n                 p->group->exec_owner_cookie==p->task_cookie &&\n                 fx8_waiter->group==p->group && fx8_waiter->task_cookie==fx8_cookie &&\n                 fx8_waiter->exec_parked && fx8_waiter->wait_restart.active &&\n                 fx8_waiter->wait_restart.nr==98 && fx8_waiter->wait_restart.buffer==fx8_node &&\n                 fx8_waiter->wait_restart.wanted==fx8_deadline;\n    int asleep=fx8_waiter->state==SLEEPING && fx8_waiter->chan==&p->group->exec_owner_cookie;\n    release(&fx8_waiter->lock);proc_signal_unlock();\n    if(!retained)panic("FX8 private retained parked waiter mismatch");\n    // prepare may observe exec_parked just before the peer executes sleep().\n    if(asleep)return;\n    if(r_time()-begin>5*clock_frequency())panic("FX8 private parked waiter timeout");\n    yield();\n  }\n}\nstatic void\nfx8_private_barrier(struct proc *p,int stage)\n{\n  int mode=0;uint64 address=fx8_private_control(p,&mode);\n  if(!address || (stage==2 && mode!=4 && mode!=12))return;\n  uint64 info[14];\n  if(stage==1){\n    fx8_private_parked(p);fx8_private_snapshot(fx8_node,info);\n    if(info[2]!=fx8_deadline || info[3]!=3 || (long)info[4]!=0x7fffffff || info[5]!=2 || !info[6] || info[7] ||\n       info[8]!=fx8_key_owner || info[9]!=fx8_key_word ||\n       info[10]!=address+FX8_WORD_INDEX*sizeof(uint64) || info[11]!=0 || info[12]!=0 || info[13]!=0xffffffffU)\n      panic("FX8 private pre-action retained queue mismatch");\n    fx8_write(p,address,29,1);\n    printk("FX8-PARKED tid=%lu nr=98 heap=1 queued=1 key=2 file_pin=1 deadline=%lu\\n",\n           fx8_read(p,address,4),fx8_deadline);\n  }else{\n    proc_signal_lock();\n    int actual=p->group->phase==GROUP_EXEC_COMMIT && p->group->exec_owner_cookie==p->task_cookie &&\n               p->group->live==1;\n    proc_signal_unlock();\n    if(!actual || fx8_private_lookup(p->mm,address+FX8_WORD_INDEX*sizeof(uint64),info))\n      panic("FX8 private COMMIT waiter not retired");\n    printk("FX8-CLEAN queued=0 live=1\\n");\n  }\n  fx8_write(p,address,stage==1?8:10,stage);\n  printk("FX8-CUT phase=%d tgid=%d tid=%d\\n",stage,proc_tgid(p),proc_tid(p));\n  uint64 begin=r_time();\n  while(!fx8_read(p,address,stage==1?9:11)){\n    if(r_time()-begin>5*clock_frequency())panic("FX8 private acknowledge timeout");\n    yield();\n  }\n  if(stage==1){\n    fx8_private_parked(p);fx8_private_snapshot(fx8_node,info);\n    int commit=mode==4 || mode==12;\n    int expected=mode==1 || mode==10?0:commit?0x7fffffff:-110;\n    uint64 flags=commit?3:2;\n    uint64 key_word=fx8_key_word+(mode>=10?(FX8_TARGET_INDEX-FX8_WORD_INDEX)*sizeof(uint64):0);\n    if(info[2]!=fx8_deadline || info[3]!=flags || (long)info[4]!=expected || info[5]!=2 || !info[6] || info[7] ||\n       info[1]!=(uint64)fx8_node || info[8]!=fx8_key_owner || info[9]!=key_word ||\n       info[10]!=address+FX8_WORD_INDEX*sizeof(uint64) || info[11]!=0 || info[12]!=0 || info[13]!=0xffffffffU)\n      panic("FX8 private retained wake/deadline result mismatch");\n    printk("FX8-RESULT result=%d queued=%d deadline=%lu\\n",expected,(int)(info[3]&1),info[2]);\n  }\n}\nstatic int\nfx8_private_force_eio(struct proc *p)\n{\n  int mode=0;uint64 address=fx8_private_control(p,&mode);\n  if(!address || !((mode>=1 && mode<=3) || mode==10 || mode==11))return 0;\n  // Simulated recoverable precommit EIO after normal mmap writeback/preflight.\n  // This proves ABORT, without claiming a physical device failure occurred.\n  fx8_write(p,address,12,1);\n  printk("FX8-EIO precommit tgid=%d tid=%d\\n",proc_tgid(p),proc_tid(p));\n  return 1;\n}\n'
PRIVATE_QUEUE_HELPER = '// PRIVATE DIAGNOSTIC OVERLAY ONLY. Kept inside extracted futex.c. Never\n// acquire a task/relationship lock while futex_lock is held by these readers.\n// Callers separately validate task identity/state after each queue snapshot.\n#define FX8_PRIVATE_MAGIC 0x4655584558454338UL\n#define FX8_WORD_INDEX 22\n#define FX8_TARGET_INDEX 30\nstatic void\nfx8_private_fill(struct futex_waiter *w,uint64 out[14])\n{\n  out[0]=(uint64)w->proc;out[1]=(uint64)w;out[2]=w->deadline;\n  out[3]=(uint64)w->queued | ((uint64)w->enrolled<<1);\n  out[4]=(uint64)(long)w->result;out[5]=w->key.kind;\n  out[6]=w->file_pin!=0;out[7]=w->mm_pin!=0;\n  out[8]=(uint64)w->key.owner;out[9]=w->key.word;\n  out[10]=w->address;out[11]=w->operation;out[12]=w->expected;out[13]=w->bitset;\n}\nint\nfx8_private_lookup(struct mm_context *mm,uint64 address,uint64 out[14])\n{\n  int found=0;\n  acquire(&futex_lock);\n  for(struct futex_waiter *w=waiters;w;w=w->next)\n    if(w->proc->mm==mm && w->address==address){fx8_private_fill(w,out);found=1;break;}\n  release(&futex_lock);\n  return found;\n}\nvoid\nfx8_private_snapshot(void *node,uint64 out[14])\n{\n  // Only legal after the exec owner has confirmed this node\'s task is parked\n  // and retains this exact wait_restart.buffer. No peer can reset it there.\n  acquire(&futex_lock);fx8_private_fill(node,out);release(&futex_lock);\n}\nstatic void\nfx8_private_enrolled(struct proc *p,struct futex_waiter *w)\n{\n  uint64 base=PGROUNDDOWN(w->address),header[2],mark=1,info[14];\n  if(w->address!=base+FX8_WORD_INDEX*sizeof(uint64) ||\n     copyin(p->mm->root,p->mm->sz,(char *)header,base,sizeof(header))<0 ||\n     header[0]!=FX8_PRIVATE_MAGIC ||\n     !((header[1]>=1 && header[1]<=6) || (header[1]>=10 && header[1]<=14)))return;\n  acquire(&futex_lock);fx8_private_fill(w,info);release(&futex_lock);\n  if(info[3]!=3 || (long)info[4]!=FUTEX_WAIT_PENDING || info[5]!=FUTEX_SHARED_INODE ||\n     !info[6] || info[7])panic("FX8 private expected pinned inode waiter");\n  uint64 cookie=p->task_cookie;\n  if(copyout(p->mm->root,p->mm->sz,base+24*sizeof(uint64),(char *)&info[2],sizeof(uint64))<0 ||\n     copyout(p->mm->root,p->mm->sz,base+25*sizeof(uint64),(char *)&cookie,sizeof(cookie))<0 ||\n     copyout(p->mm->root,p->mm->sz,base+31*sizeof(uint64),(char *)&info[1],sizeof(uint64))<0 ||\n     copyout(p->mm->root,p->mm->sz,base+3*sizeof(uint64),(char *)&mark,sizeof(mark))<0)\n    panic("FX8 private enrollment witness pointer");\n  printk("FX8-QUEUED tgid=%d tid=%d key=%lu file_pin=%lu timed=%d deadline=%lu\\n",\n         proc_tgid(p),proc_tid(p),info[5],info[6],w->timed,info[2]);\n  printk("FX8-NODE tid=%d node=%lu address=%lu operation=%lu expected=%lu bitset=%lu deadline=%lu\\n",\n         proc_tid(p),info[1],info[10],info[11],info[12],info[13],info[2]);\n}\n\n// Observation only, after production REQUEUE has returned and dropped its locks.\n// The user observer keeps the actual group STOP/exec PREPARE cut closed here.\nstatic int\nfx8_private_requeued(struct proc *p,uint64 source,uint64 target,int result)\n{\n  uint64 base=PGROUNDDOWN(source),control[32];\n  if(p->syscall_abi!=ABI_LINUX || source!=base+FX8_WORD_INDEX*sizeof(uint64) ||\n     target!=base+FX8_TARGET_INDEX*sizeof(uint64) ||\n     copyin(p->mm->root,p->mm->sz,(char *)control,base,sizeof(control))<0 ||\n     control[0]!=FX8_PRIVATE_MAGIC || control[1]<10 || control[1]>14)return result;\n  if(result!=1)panic("FX8 private requeue did not move one waiter");\n  struct proc *q=0;uint64 info[14]={0};struct futex_key source_key,target_key;\n  struct file *file;uint32 *word;\n  acquire(&futex_lock);mm_pt_lock(p->mm);\n  if(key_locked(p->mm,source,0,0,&source_key,&file,&word) ||\n     key_locked(p->mm,target,0,0,&target_key,&file,&word) || same_key(source_key,target_key))\n    panic("FX8 private requeue target key mismatch");\n  for(struct futex_waiter *w=waiters;w;w=w->next)\n    if(w->address==source && w->proc->pid==(int)control[4] && w->proc->task_cookie==control[25]){\n      if(q || !same_key(w->key,target_key))panic("FX8 private requeue actual key mismatch");\n      q=w->proc;fx8_private_fill(w,info);\n    }\n  mm_pt_unlock(p->mm);release(&futex_lock);\n  if(!q || info[1]!=control[31] || info[2]!=control[24] || info[3]!=3 ||\n     (long)info[4]!=FUTEX_WAIT_PENDING || info[5]!=FUTEX_SHARED_INODE || !info[6] || info[7] ||\n     info[10]!=source || info[11]!=0 || info[12]!=0 || info[13]!=FUTEX_BITSET_MATCH_ANY)\n    panic("FX8 private requeue changed original waiter identity");\n  proc_signal_lock();acquire(&q->lock);\n  int retained=q->task_cookie==control[25] && q->pid==(int)control[4] &&\n               q->group->tgid==(int)control[6] && q->mm!=p->mm &&\n               q->wait_restart.active && q->wait_restart.nr==98 &&\n               q->wait_restart.buffer==(void *)info[1] && q->wait_restart.wanted==info[2];\n  int paused=control[1]<=12 ? q->exec_parked && q->state==SLEEPING &&\n                   q->group->phase==GROUP_EXEC_PREPARE && q->chan==&q->group->exec_owner_cookie :\n                   q->group_stopped && q->state==STOPPED && q->group->stopped==q->group->live;\n  release(&q->lock);proc_signal_unlock();\n  if(!retained || !paused)panic("FX8 private requeue task not retained at actual pause cut");\n  printk("FX8-MOVED tid=%d node=%lu deadline=%lu source_key_word=%lu target_key_word=%lu key=2 file_pin=1 same_node=1 original=1 paused=1\\n",\n         (int)control[4],info[1],info[2],source_key.word,target_key.word);\n  return result;\n}\n'

def digest(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def stamp():
    return datetime.datetime.now(datetime.timezone.utc).isoformat()


def save(path, value):
    Path(path).write_text(json.dumps(value, ensure_ascii=False, indent=2)+'\n')


def manifest(root):
    return {str(p.relative_to(root)): {'sha256': digest(p), 'mode': p.stat().st_mode & 0o777}
            for p in sorted(root.rglob('*')) if p.is_file() and
            p.relative_to(root).parts[0] not in ('build', 'logs')}


def source_delta(before, after):
    return {name: {'before': before.get(name), 'after': after.get(name)}
            for name in sorted(set(before)|set(after)) if before.get(name) != after.get(name)}


def register_test(root, source):
    # Already registered product tests are unchanged. Otherwise the fixture's
    # optional allowlist/raw-ELF rule changes are recorded explicitly below.
    (root/'user/linux_futexex.c').write_bytes(Path(source).read_bytes())
    path = root/'Makefile'; text = path.read_text(); lines = text.splitlines(True)
    if 'linux_futexex' not in text:
        counts = {'allow': 0, 'error': 0, 'raw': 0}
        for i, line in enumerate(lines):
            if line.startswith('ifneq ($(filter-out ') and ',$(TEST_PROGRAMS)),)' in line:
                lines[i] = line.replace(',$(TEST_PROGRAMS)),)', ' linux_futexex,$(TEST_PROGRAMS)),)')
                counts['allow'] += 1
            elif line.startswith('$(error TEST_PROGRAMS '):
                lines[i] = line.rstrip('\n')[:-1]+' linux_futexex)\n'; counts['error'] += 1
            elif '$(B)/user/_linux_threadtest' in line and ': $(B)/user/_%:' in line:
                lines[i] = line.replace(': $(B)/user/_%:', ' $(B)/user/_linux_futexex: $(B)/user/_%:', 1)
                counts['raw'] += 1
        if counts != {'allow': 1, 'error': 1, 'raw': 1}:
            raise RuntimeError('cannot identify optional raw test registration: '+str(counts))
        path.write_text(''.join(lines))


def add_private_overlay(root, out):
    path = root/'kernel/exec.c'; original = path.read_text(); text = original
    anchors = {
        'include': '#include "linux_system.h"\n',
        'prepare': '  error = proc_group_exec_prepare(p);\n  if (error) goto bad;\n',
        'commit': '  error = proc_group_exec_commit(p);\n  if (error) goto bad;\n',
        'writeback': '  if (linux_mmap_exec_prepare(p) < 0) { error = -5; goto bad; }\n'}
    for name, anchor in anchors.items():
        if text.count(anchor) != 1:
            raise RuntimeError(f'P2 {name} anchor mismatch; re-review lifecycle before adapting')
    text = text.replace(anchors['include'], anchors['include']+'\n'+PRIVATE_EXEC_HELPER+'\n', 1)
    text = text.replace(anchors['prepare'], '  fx8_private_before_prepare(p);\n'+anchors['prepare']+
                        '  fx8_private_barrier(p, 1);\n', 1)
    text = text.replace(anchors['commit'], anchors['commit']+'  fx8_private_barrier(p, 2);\n', 1)
    text = text.replace(anchors['writeback'],
                        '  if (linux_mmap_exec_prepare(p) < 0 || fx8_private_force_eio(p)) { error = -5; goto bad; }\n', 1)
    path.write_text(text)
    (out/'private-exec.patch').write_text(''.join(difflib.unified_diff(
        original.splitlines(True), text.splitlines(True), fromfile='product/kernel/exec.c',
        tofile='private/kernel/exec.c')))
    path = root/'kernel/futex.c'
    if not path.exists(): raise RuntimeError('production futex implementation is required; draft never auto-installed')
    original = path.read_text(); text = original
    enroll = 'static int enroll(struct proc *p, struct futex_waiter *waiter)\n'
    end = '  mm_vm_unlock(mm);\n  return error;\n}\n\nstatic int wait_for_result'
    if text.count(enroll) != 1 or text.count(end) != 1:
        raise RuntimeError('heap futex enroll/resume anchor mismatch; re-review before adapting')
    text = text.replace(enroll, 'static void fx8_private_enrolled(struct proc *,struct futex_waiter *);\n'+enroll, 1)
    text = text.replace(end, '  mm_vm_unlock(mm);\n  if (!error) fx8_private_enrolled(p, waiter);\n'
                        '  return error;\n}\n\nstatic int wait_for_result', 1)
    dispatch = ('  if (command == FUTEX_REQUEUE)\n'
                '    return futex_requeue(p->mm, address, address2, (int)(uint)value,\n'
                '                         (int)(uint)timeout, private);\n')
    if text.count(dispatch) != 1:
        raise RuntimeError('REQUEUE dispatch anchor mismatch; re-review observation before adapting')
    text = text.replace(dispatch,
        '  if (command == FUTEX_REQUEUE)\n'
        '    return fx8_private_requeued(p, address, address2,\n'
        '      futex_requeue(p->mm, address, address2, (int)(uint)value, (int)(uint)timeout, private));\n', 1)
    declaration = 'uint64 sys_linux_futex(void)\n'
    if text.count(declaration) != 1:
        raise RuntimeError('futex syscall declaration anchor mismatch')
    text = text.replace(declaration,
        'static int fx8_private_requeued(struct proc *,uint64,uint64,int);\n'+declaration, 1)
    text += '\n'+PRIVATE_QUEUE_HELPER
    path.write_text(text)
    (out/'private-futex.patch').write_text(''.join(difflib.unified_diff(
        original.splitlines(True), text.splitlines(True), fromfile='product/kernel/futex.c',
        tofile='private/kernel/futex.c')))


def prepare(archive, raw_source, out, tree_parent=None):
    trees = {}
    tree_parent = tree_parent or out
    for label in ('public', 'private'):
        root = tree_parent/(label+'-source'); root.mkdir()
        with tarfile.open(archive) as stream:
            stream.extractall(root, filter='data')
        before = manifest(root)
        register_test(root, raw_source)
        if label == 'private': add_private_overlay(root, out)
        after = manifest(root)
        save(out/(label+'-source-manifest.json'), after)
        save(out/(label+'-source-delta.json'), source_delta(before, after))
        trees[label] = root
    public = manifest(trees['public']); private = manifest(trees['private'])
    delta = source_delta(public, private)
    if list(delta) != ['kernel/exec.c', 'kernel/futex.c']:
        raise RuntimeError('private matrix unexpectedly changes production mechanism: '+str(list(delta)))
    save(out/'private-from-public.json', delta)
    return trees


def load_smoke(root, label):
    spec = importlib.util.spec_from_file_location('fx8_private_smoke_'+label,
                                                root/'scripts/boot/smoke.py')
    module = importlib.util.module_from_spec(spec); spec.loader.exec_module(module)
    module.ROOT = root
    return module


def build(root, profile, out, jobs):
    out.mkdir(parents=True)
    command = ['make', '-j'+str(jobs), 'build', 'PROFILE='+profile, 'TEST_PROGRAMS=linux_futexex']
    save(out/'command.json', command)
    with (out/'build.log').open('wb') as stream:
        result = subprocess.run(command, cwd=root, stdout=stream, stderr=subprocess.STDOUT)
    save(out/'result.json', {'exit': result.returncode})
    if result.returncode: raise RuntimeError(f'{profile} {root.name}: build failed')
    config = dict(line.split('=', 1) for line in (root/'build'/profile/'run.conf').read_text().splitlines())
    record = {'kernel_sha256': digest(root/config['KERNEL']),
              'test_elf_sha256': digest(root/'build'/profile/'user/_linux_futexex'),
              'aux_disk_sha256': digest(root/config['FS_IMAGE']), 'config': config}
    save(out/'artifacts.json', record)
    return config, record


def run_modes(root, label, profile, cpus, args, out, config):
    out.mkdir(parents=True)
    smoke = load_smoke(root, label+'_'+profile+'_'+str(cpus)); os.chdir(root)
    command = smoke.command(profile, cpus, args='boot.selftest=services', memory=args.memory)
    if '-snapshot' not in command: raise RuntimeError('private auxiliary disk must use QEMU snapshot')
    save(out/'command.json', command)
    disk = root/config['FS_IMAGE']; before = digest(disk)
    guest = smoke.Guest(command, out/'guest.log'); cases = []
    try:
        guest.expect(b'$ ', timeout=60)
        online = re.search(rb'BOOT: online=0x([0-9a-f]+)', guest.data)
        if not online or int(online[1], 16) != (1 << cpus)-1:
            raise RuntimeError('CPU online witness mismatch')
        if b'BOOT-SELFTEST: resources/DTB/IPI/fence PASS' not in guest.data:
            raise RuntimeError('service startup witness absent')
        modes = PUBLIC if label == 'public' else PRIVATE
        for name, number in modes:
            started = len(guest.data)
            entry = {'profile': profile, 'variant': label, 'cpus': cpus,
                     'mode': name, 'scenario': number, 'status': 'failed'}
            try:
                guest.send('linux_run /linux_futexex '+name)
                guest.expect(b'linux-run: /linux_futexex exit=', timeout=35)
                guest.expect(b'\n', timeout=5)
                guest.expect(b'$ ', timeout=5)
                body = bytes(guest.data[started:]).replace(b'\r\n', b'\n')
                match = re.search(rb'linux-run: /linux_futexex exit=(-?\d+)', body)
                if not match or int(match[1]) != 0: raise RuntimeError('raw test child did not exit 0')
                if (f'linux_futexex: PASS scenario={number}\n'.encode() not in body or
                    re.search(rb'linux_futexex: FAIL|usertrap(?:\(\))?:|panic:|BOOT-FAIL:', body)):
                    raise RuntimeError('missing assertion completion or guest fault')
                cuts = [(int(a), int(b), int(c)) for a,b,c in re.findall(
                    rb'FX8-CUT phase=(\d+) tgid=(\d+) tid=(\d+)', body)]
                queued = re.findall(rb'FX8-QUEUED tgid=(\d+) tid=(\d+) key=2 file_pin=1 timed=(\d+) deadline=(\d+)', body)
                sleeps = re.findall(rb'FX8-SLEEP tid=(\d+) cookie=(\d+) deadline=(\d+)', body)
                parked = re.findall(rb'FX8-PARKED tid=(\d+) nr=98 heap=1 queued=1 key=2 file_pin=1 deadline=(\d+)', body)
                retained = re.findall(rb'FX8-RESULT result=(-?\d+) queued=(\d+) deadline=(\d+)', body)
                nodes = re.findall(rb'FX8-NODE tid=(\d+) node=(\d+) address=(\d+) operation=(\d+) expected=(\d+) bitset=(\d+) deadline=(\d+)', body)
                moved = re.findall(rb'FX8-MOVED tid=(\d+) node=(\d+) deadline=(\d+) source_key_word=(\d+) target_key_word=(\d+) key=2 file_pin=1 same_node=1 original=1 paused=1', body)
                requeued = len(re.findall(rb'FX8-REQUEUE moved=1 source_wake=0 target_unchanged=1', body))
                eio = len(re.findall(rb'FX8-EIO precommit tgid=', body))
                clean = len(re.findall(rb'FX8-CLEAN queued=0 live=1', body))
                if label == 'private':
                    if len(queued) != 1: raise RuntimeError('actual pinned shared-inode queue enrollment absent')
                    if int(queued[0][2]) != int(number not in COMMIT_MODES):
                        raise RuntimeError('timed/untimed enrollment mismatch')
                    if len(nodes) != 1:
                        raise RuntimeError('missing unique original heap node/WAIT argument witness')
                    node = [int(x) for x in nodes[0]]
                    if (node[0] != int(queued[0][1]) or node[3:6] != [0, 0, 0xffffffff] or
                        node[6] != int(queued[0][3])):
                        raise RuntimeError('original node identity/arguments/deadline mismatch')
                    if number in REQUEUE_MODES:
                        if len(moved) != 1 or requeued != 1:
                            raise RuntimeError('missing actual requeue target-key and source-WAKE-zero witnesses')
                        migration = [int(x) for x in moved[0]]
                        if (migration[:3] != [node[0], node[1], node[6]] or
                            migration[4]-migration[3] != (30-22)*8):
                            raise RuntimeError('REQUEUE changed heap node/original deadline or selected wrong target key')
                    elif moved or requeued:
                        raise RuntimeError('original non-REQUEUE scenario unexpectedly migrated')
                    expected_cuts = [1, 2] if number in COMMIT_MODES else [1] if number in ABORT_MODES else []
                    if [v[0] for v in cuts] != expected_cuts: raise RuntimeError('actual lifecycle cut witness mismatch')
                    if number in EXEC_MODES:
                        if len(sleeps) != 1 or len(parked) != 1 or len(retained) != 1:
                            raise RuntimeError('missing real futex sleep/park/retained-result witness')
                        tid, deadline = int(queued[0][1]), int(queued[0][3])
                        if (int(sleeps[0][0]) != tid or int(parked[0][0]) != tid or
                            int(sleeps[0][2]) != deadline or int(parked[0][1]) != deadline or
                            int(retained[0][2]) != deadline):
                            raise RuntimeError('original node deadline or waiter identity changed across QUIESCE')
                        expected_result = (0x7fffffff if number in COMMIT_MODES else
                                           -110 if number in TIMEOUT_MODES else 0)
                        if (int(retained[0][0]) != expected_result or int(retained[0][1]) != int(number in COMMIT_MODES)):
                            raise RuntimeError('wake/timeout not retained while parked')
                        if cuts[0][1] == cuts[0][2]: raise RuntimeError('exec owner must be a nonleader')
                        if number in COMMIT_MODES and cuts[1][1] != cuts[1][2]:
                            raise RuntimeError('de_thread identity absent at COMMIT')
                    elif sleeps or parked or retained:
                        raise RuntimeError('STOP fixture unexpectedly entered exec lifecycle')
                    if eio != int(number in ABORT_MODES) or clean != int(number in COMMIT_MODES):
                        raise RuntimeError('ABORT/COMMIT witness mismatch')
                    entry['queue_enrollment'] = [[int(x) for x in item] for item in queued]
                    entry['actual_lifecycle_cuts'] = cuts
                    entry['retained_results'] = [[int(x) for x in item] for item in retained]
                    entry['simulated_precommit_error_hits'] = eio
                    entry['original_heap_node_arguments'] = node
                    entry['requeue_target_key_witnesses'] = [[int(x) for x in item] for item in moved]
                    entry['source_wake_zero_after_requeue'] = bool(requeued)
                elif cuts or queued or sleeps or parked or retained or nodes or moved or requeued or eio or clean:
                    raise RuntimeError('public kernel unexpectedly contains private instrumentation')
                user = re.findall(rb'FX8-USER mode=(\d+) result=(-?\d+) elapsed_ns=(\d+) resume_ns=(\d+)', body)
                if len(user) != 1 or int(user[0][0]) != number: raise RuntimeError('missing user result/time evidence')
                expected_result = -110 if number in TIMEOUT_MODES else 0
                if int(user[0][1]) != expected_result: raise RuntimeError('WAIT result differs from fixture contract')
                resource = re.findall(rb'FX8-RES free=(\d+)/(\d+) cache=(\d+)/(\d+) slots=(\d+)/(\d+) bfree=(\d+)/(\d+) ifree=(\d+)/(\d+)', body)
                if len(resource) != 1: raise RuntimeError('resource restoration witness absent')
                counts = [int(x) for x in resource[0]]
                if any(counts[i] != counts[i+1] for i in range(0, 10, 2)) or not counts[4]:
                    raise RuntimeError('memory/cache/task-capacity/disk counts did not return to baseline')
                entry['wait_result_elapsed_resume_ns'] = [int(x) for x in user[0][1:]]
                entry['restored_resources'] = dict(zip(('MemFree_kB', 'Cached_kB', 'task_slots', 'free_blocks', 'free_inodes'), counts[::2]))
                entry['status'] = 'passed'; entry['raw_parent_exit'] = 0
            except Exception as error:
                entry['error'] = str(error); raise
            finally:
                cases.append(entry); save(out/'results.json', cases)
    finally:
        guest.close()
        after = digest(disk)
        save(out/'disk-isolation.json', {'before': before, 'after': after, 'unchanged': before == after})
        if before != after: raise RuntimeError('source auxiliary image changed despite snapshot')
    return cases


def container_main(args):
    out = Path(args.output).resolve(); out.mkdir(parents=True)
    result = {'started_utc': stamp(), 'source_sha256': digest(args.source),
              'test_source_sha256': digest(args.test_source), 'policy':
              'QEMU9 only; sequential guests; no official disk; native snapshot; explicit private exec/futex observation overlay',
              'cases': [], 'status': 'failed'}
    try:
        os.environ['QEMU_RISCV'] = QEMU['riscv-qemu']; os.environ['QEMU_LOONGARCH'] = QEMU['loongarch-qemu']
        result['qemu'] = {}
        for profile in args.profiles:
            version = subprocess.check_output([QEMU[profile], '--version'], text=True)
            if not re.search(r'QEMU emulator version 9\.2\.1(?:\s|\()', version):
                raise RuntimeError('expected QEMU9.2.1: '+version)
            result['qemu'][profile] = {'version': version.splitlines()[0], 'sha256': digest(QEMU[profile])}
        # The build/source trees stay outside the exported evidence directory;
        # only manifests, patches, exact commands, hashes and raw logs are kept.
        trees = prepare(args.source, args.test_source, out, tree_parent=out.parent)
        for profile in args.profiles:
            previous_elf = None
            for label, root in trees.items():
                config, artifacts = build(root, profile, out/(profile+'-'+label+'-build'), args.jobs)
                if previous_elf is not None and artifacts['test_elf_sha256'] != previous_elf:
                    raise RuntimeError('public/private user test ELF differs')
                previous_elf = artifacts['test_elf_sha256']
                for cpus in args.cpus:
                    result['cases'] += run_modes(root, label, profile, cpus, args,
                                                 out/(profile+'-'+label+'-'+str(cpus)+'cpu'), config)
                save(out/'progress.json', result)
        result['status'] = 'passed'
    except Exception as error:
        result['error'] = str(error); result['traceback'] = traceback.format_exc()
    result['ended_utc'] = stamp(); save(out/'verification.json', result)
    print(json.dumps(result, ensure_ascii=False), flush=True)
    return int(result['status'] != 'passed')


def host_main(args):
    out = Path(args.output).resolve(); out.mkdir(parents=True)
    if args.prepare_only:
        trees = prepare(args.source, args.test_source, out)
        print(json.dumps({k: str(v) for k,v in trees.items()})); return 0
    image_id = subprocess.check_output([args.docker, 'image', 'inspect', args.image,
                                         '--format', '{{.Id}}'], text=True).strip()
    if image_id != EXPECTED_IMAGE: raise RuntimeError('unexpected Docker image: '+image_id)
    source_sha, test_sha = digest(args.source), digest(args.test_source)
    payload = out/'payload.tar'
    with tarfile.open(payload, 'w') as stream:
        stream.add(Path(__file__).resolve(), arcname='runner.py', recursive=False)
        stream.add(Path(args.source).resolve(), arcname='source.tar', recursive=False)
        stream.add(Path(args.test_source).resolve(), arcname='matrix.c', recursive=False)
    if digest(args.source) != source_sha or digest(args.test_source) != test_sha:
        raise RuntimeError('source changed while freezing the container payload')
    name = 'whu-fx8-matrix-'+uuid.uuid4().hex[:12]
    inner = ['python3', '/tmp/job/runner.py', '--container', '--source', '/tmp/job/source.tar',
             '--test-source', '/tmp/job/matrix.c', '--output', '/tmp/job/results',
             '--profiles', *args.profiles, '--cpus', *map(str, args.cpus),
             '--memory', args.memory, '--jobs', str(args.jobs)]
    command = [args.docker, 'run', '--name', name, '--network', 'none', '-i',
               '--mount', 'type=volume,src='+args.qemu_volume+',dst=/submission-qemu,readonly',
               image_id, 'sh', '-eu', '-c',
               'mkdir /tmp/job; tar -C /tmp/job -xf -; exec "$@"', 'sh', *inner]
    receipt = {'started_utc': stamp(), 'image_id': image_id, 'container': name, 'argv': command,
               'source_sha256': source_sha, 'test_source_sha256': test_sha,
               'runner_sha256': digest(__file__), 'payload_sha256': digest(payload),
               'official_disks_mounted': False, 'worktree_mounted': False,
               'overall_timeout_sec': args.timeout, 'case_observation_budget_sec': 35,
               'lifecycle_ack_budget_sec': 5}
    save(out/'receipt.json', receipt); print('OUTPUT='+str(out), flush=True)
    try:
        with payload.open('rb') as source, (out/'runner.log').open('wb') as log:
            try:
                p = subprocess.run(command, stdin=source, stdout=log, stderr=subprocess.STDOUT, timeout=args.timeout)
                receipt['exit'] = p.returncode
            except subprocess.TimeoutExpired:
                receipt['exit'] = 124; receipt['error'] = 'owned matrix container exceeded bounded budget'
                subprocess.run([args.docker, 'stop', '-t', '2', name], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        with (out/'results.tar').open('wb') as stream:
            subprocess.run([args.docker, 'cp', name+':/tmp/job/results/.', '-'], stdout=stream, check=True)
        with tarfile.open(out/'results.tar') as stream:
            stream.extractall(out, filter='data')
        receipt['results_tar_sha256'] = digest(out/'results.tar')
        verification = json.loads((out/'verification.json').read_text())
        if (verification['source_sha256'] != source_sha or
            verification['test_source_sha256'] != test_sha):
            raise RuntimeError('container source identities differ from the frozen host payload')
        if receipt.get('exit') == 0:
            expected_cases = len(args.profiles)*len(args.cpus)*(len(PUBLIC)+len(PRIVATE))
            if verification['status'] != 'passed' or len(verification['cases']) != expected_cases:
                raise RuntimeError('successful runner did not cover the complete requested matrix')
    except Exception as error:
        receipt['exit'] = 1; receipt['error'] = str(error)
        receipt['traceback'] = traceback.format_exc()
        raise
    finally:
        subprocess.run([args.docker, 'rm', '-f', name], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        receipt['ended_utc'] = stamp(); save(out/'receipt.json', receipt)
    return receipt.get('exit', 1)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--container', action='store_true', help=argparse.SUPPRESS)
    p.add_argument('--prepare-only', action='store_true')
    p.add_argument('--source', required=True, type=Path)
    default_c = HERE/'futex-exec-matrix.c'
    if not default_c.exists(): default_c = HERE.parent.parent/'user/linux_futexex.c'
    p.add_argument('--test-source', type=Path, default=default_c)
    p.add_argument('--output', required=True, type=Path)
    p.add_argument('--docker', default=os.environ.get('DOCKER_BIN', 'docker'))
    p.add_argument('--image', default='zhouzhouyi/os-contest:20260510')
    p.add_argument('--qemu-volume', default='whu-qemu-9-2-1')
    p.add_argument('--profiles', nargs='+', choices=list(QEMU), default=list(QEMU))
    p.add_argument('--cpus', type=int, nargs='+', default=[4])
    p.add_argument('--memory', default='256M')
    p.add_argument('--jobs', type=int, default=4)
    p.add_argument('--timeout', type=int, default=1200)
    args = p.parse_args()
    if any(n < 1 for n in args.cpus) or args.jobs < 1: p.error('positive CPU/job counts required')
    if not args.source.is_file() or not args.test_source.is_file(): p.error('source archive and raw C must exist')
    return container_main(args) if args.container else host_main(args)


if __name__ == '__main__':
    raise SystemExit(main())
