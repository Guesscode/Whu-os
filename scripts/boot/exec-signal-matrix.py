#!/usr/bin/env python3
"""PR7 exec/signal matrix; source-only Docker snapshot and QEMU9.2.1.

The public C modes use an unchanged production kernel. Private modes add only
an exec.c overlay inside an extracted source copy, record two actual lifecycle
cut points, and simulate one recoverable precommit error. No diagnostic syscall
or source-file change is made in the caller's worktree. Native disks use QEMU
snapshot; this runner neither needs nor mounts the official test image.

Host example:
  python pr7-exec-matrix.py --source source.tar --output proof/pr7-run \
    --test-source pr7-exec-matrix.c --docker /path/to/docker-client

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
PUBLIC = [('public-usr1', 6), ('public-term', 7), ('public-stop-cont', 8)]
PRIVATE = [('stop-cont', 1), ('usr1', 2), ('term', 3), ('rollback', 4), ('commit-kill', 5)]
PRIVATE_KERNEL_HELPER = '// PRIVATE DIAGNOSTIC OVERLAY ONLY. No declarations or ABI enter production.\n#include "boot/boot.h"\n#define PR7_PRIVATE_MAGIC 0x5758554558454355UL\nstatic uint64\npr7_private_control(struct proc *p,int *scenario)\n{\n  if(p->syscall_abi!=ABI_LINUX)return 0;\n  uint64 address=p->trapframe->a3,header[2];\n  if(!address || copyin(p->mm->root,p->mm->sz,(char *)header,address,sizeof(header))<0 ||\n     header[0]!=PR7_PRIVATE_MAGIC || header[1]<1 || header[1]>5)return 0;\n  *scenario=header[1];return address;\n}\nstatic void\npr7_private_barrier(struct proc *p,int stage)\n{\n  int scenario=0;uint64 address=pr7_private_control(p,&scenario);\n  if(!address || (stage==2 && scenario!=5))return;\n  proc_signal_lock();\n  int actual=p->group->phase==(stage==1?GROUP_EXEC_PREPARE:GROUP_EXEC_COMMIT) &&\n             p->group->exec_owner_cookie==p->task_cookie;\n  proc_signal_unlock();\n  if(!actual)panic("PR7 private phase mismatch");\n  uint64 ready=stage,offset=(stage==1?7:9)*sizeof(uint64),ack=0;\n  if(copyout(p->mm->root,p->mm->sz,address+offset,(char *)&ready,sizeof(ready))<0)\n    panic("PR7 private reached pointer");\n  printk("PR7-CUT phase=%d tgid=%d tid=%d\\n",stage,proc_tgid(p),proc_tid(p));\n  uint64 begin=r_time();\n  for(;;){\n    if(copyin(p->mm->root,p->mm->sz,(char *)&ack,address+offset+sizeof(uint64),sizeof(ack))<0)\n      panic("PR7 private acknowledge pointer");\n    if(ack)return;\n    if(r_time()-begin>5*clock_frequency())panic("PR7 private acknowledge timeout");\n    yield();\n  }\n}\nstatic int\npr7_private_force_eio(struct proc *p)\n{\n  int scenario=0;uint64 address=pr7_private_control(p,&scenario),hit=1;\n  if(!address || scenario!=4)return 0;\n  // Simulated pre-commit writeback error only. The normal writeback/preflight\n  // has actually run; this does not impersonate a physical-device failure.\n  if(copyout(p->mm->root,p->mm->sz,address+11*sizeof(uint64),(char *)&hit,sizeof(hit))<0)\n    panic("PR7 private EIO witness pointer");\n  printk("PR7-EIO precommit tgid=%d tid=%d\\n",proc_tgid(p),proc_tid(p));\n  return 1;\n}\n'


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
    (root/'user/linux_execmat.c').write_bytes(Path(source).read_bytes())
    path = root/'Makefile'; text = path.read_text(); lines = text.splitlines(True)
    if 'linux_execmat' not in text:
        counts = {'allow': 0, 'error': 0, 'raw': 0}
        for i, line in enumerate(lines):
            if line.startswith('ifneq ($(filter-out ') and ',$(TEST_PROGRAMS)),)' in line:
                lines[i] = line.replace(',$(TEST_PROGRAMS)),)', ' linux_execmat,$(TEST_PROGRAMS)),)')
                counts['allow'] += 1
            elif line.startswith('$(error TEST_PROGRAMS '):
                lines[i] = line.rstrip('\n')[:-1]+' linux_execmat)\n'; counts['error'] += 1
            elif '$(B)/user/_linux_threadtest' in line and ': $(B)/user/_%:' in line:
                lines[i] = line.replace(': $(B)/user/_%:', ' $(B)/user/_linux_execmat: $(B)/user/_%:', 1)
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
            raise RuntimeError(f'current P2 {name} anchor mismatch; re-review lifecycle before adapting')
    text = text.replace(anchors['include'], anchors['include']+'\n'+PRIVATE_KERNEL_HELPER+'\n', 1)
    text = text.replace(anchors['prepare'], anchors['prepare']+'  pr7_private_barrier(p, 1);\n', 1)
    text = text.replace(anchors['commit'], anchors['commit']+'  pr7_private_barrier(p, 2);\n', 1)
    text = text.replace(anchors['writeback'],
                        '  if (linux_mmap_exec_prepare(p) < 0 || pr7_private_force_eio(p)) { error = -5; goto bad; }\n', 1)
    path.write_text(text)
    (out/'private-exec.patch').write_text(''.join(difflib.unified_diff(
        original.splitlines(True), text.splitlines(True), fromfile='product/kernel/exec.c',
        tofile='private/kernel/exec.c')))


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
    if list(delta) != ['kernel/exec.c']:
        raise RuntimeError('private matrix unexpectedly changes production mechanism: '+str(list(delta)))
    save(out/'private-from-public.json', delta)
    return trees


def load_smoke(root, label):
    spec = importlib.util.spec_from_file_location('pr7_private_smoke_'+label,
                                                root/'scripts/boot/smoke.py')
    module = importlib.util.module_from_spec(spec); spec.loader.exec_module(module)
    module.ROOT = root
    return module


def build(root, profile, out, jobs):
    out.mkdir(parents=True)
    command = ['make', '-j'+str(jobs), 'build', 'PROFILE='+profile, 'TEST_PROGRAMS=linux_execmat']
    save(out/'command.json', command)
    with (out/'build.log').open('wb') as stream:
        result = subprocess.run(command, cwd=root, stdout=stream, stderr=subprocess.STDOUT)
    save(out/'result.json', {'exit': result.returncode})
    if result.returncode: raise RuntimeError(f'{profile} {root.name}: build failed')
    config = dict(line.split('=', 1) for line in (root/'build'/profile/'run.conf').read_text().splitlines())
    record = {'kernel_sha256': digest(root/config['KERNEL']),
              'test_elf_sha256': digest(root/'build'/profile/'user/_linux_execmat'),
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
                guest.send('linux_run /linux_execmat '+name)
                guest.expect(b'linux-run: /linux_execmat exit=', timeout=35)
                guest.expect(b'\n', timeout=5)
                guest.expect(b'$ ', timeout=5)
                body = bytes(guest.data[started:]).replace(b'\r\n', b'\n')
                match = re.search(rb'linux-run: /linux_execmat exit=(-?\d+)', body)
                if not match or int(match[1]) != 0: raise RuntimeError('raw test child did not exit 0')
                if (f'linux_execmat: PASS scenario={number}\n'.encode() not in body or
                    re.search(rb'linux_execmat: FAIL|usertrap(?:\(\))?:|panic:|BOOT-FAIL:', body)):
                    raise RuntimeError('missing assertion completion or guest fault')
                cuts = [(int(a), int(b), int(c)) for a,b,c in re.findall(
                    rb'PR7-CUT phase=(\d+) tgid=(\d+) tid=(\d+)', body)]
                if label == 'private':
                    expected = [1, 2] if number == 5 else [1]
                    if [v[0] for v in cuts] != expected: raise RuntimeError('actual lifecycle cut witness mismatch')
                    if cuts[0][1] == cuts[0][2]: raise RuntimeError('exec caller was not a nonleader before commit')
                    if number == 5 and cuts[1][1] != cuts[1][2]:
                        raise RuntimeError('de_thread identity not transferred at commit')
                    eio = len(re.findall(rb'PR7-EIO precommit tgid=', body))
                    if eio != int(number == 4): raise RuntimeError('private precommit error witness mismatch')
                    entry['actual_lifecycle_cuts'] = cuts; entry['simulated_precommit_error_hits'] = eio
                elif cuts: raise RuntimeError('unchanged public kernel unexpectedly contains private instrumentation')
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
              'QEMU9 only; sequential guests; no official disk; native snapshot; explicit private exec.c overlay',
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
    name = 'whu-pr7-matrix-'+uuid.uuid4().hex[:12]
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
    default_c = HERE/'pr7-exec-matrix.c'
    if not default_c.exists(): default_c = HERE.parent.parent/'user/linux_execmat.c'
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
