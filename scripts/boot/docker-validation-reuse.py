#!/usr/bin/env python3
"""Run existing entry/submission validation in an idle service container.

Selected by DOCKER_REUSE_CONTAINER in the corresponding shell wrapper.
Keeps a fresh source/build/venv/log directory; never starts or removes containers.
"""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def sha(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def main():
    kind, *disks = sys.argv[1:]
    if kind not in ('entry', 'submission') or len(disks) != (2 if kind == 'submission' else 0):
        raise SystemExit('expected entry, or submission <RV disk> <LA disk>')
    docker = os.environ.get('DOCKER_BIN', 'docker')
    container = os.environ['DOCKER_REUSE_CONTAINER']
    image = os.environ.get('F7LY_DEV_IMAGE', 'zhouzhouyi/os-contest:20260510')
    def capture(*args):
        return subprocess.check_output([docker, *args], text=True).strip()
    inspected = json.loads(capture('inspect', container))[0]
    expected = capture('image', 'inspect', image, '--format', '{{.Id}}')
    if not inspected['State']['Running'] or inspected['Image'] != expected:
        raise SystemExit('reuse requires a running container with the requested image ID')
    if inspected['Config']['Cmd'] != ['sleep', 'infinity']:
        raise SystemExit('reuse requires the known idle sleep-infinity service entry')
    processes = capture('exec', container, 'ps', '-eo', 'comm,args')
    if any(line.split()[0].startswith(('qemu-system', 'make'))
           for line in processes.splitlines()[1:] if line.split()):
        raise SystemExit('container has an active QEMU/build; serialize validation first')
    env = {name: os.environ.get(name, fallback) for name, fallback in (
        ('QEMU_RISCV', 'qemu-system-riscv64'),
        ('QEMU_LOONGARCH', 'qemu-system-loongarch64'))}
    for program in env.values():
        version = capture('exec', container, program, '--version')
        if 'version 9.2.1' not in version:
            raise SystemExit('this validation requires QEMU 9.2.1: ' + version.splitlines()[0])
    prefix = 'submission-docker-' if kind == 'submission' else 'firmware-validation-'
    (ROOT/'logs/run').mkdir(parents=True, exist_ok=True)
    out = Path(tempfile.mkdtemp(prefix=prefix, dir=ROOT/'logs/run'))
    work = capture('exec', container, 'mktemp', '-d', '/tmp/whu-validation-XXXXXXXX')
    if not work.startswith('/tmp/whu-validation-') or '\n' in work:
        raise RuntimeError('unexpected private directory')
    host_disks = [Path(p).resolve(strict=True) for p in disks]
    if any(not p.is_file() or "," in str(p) for p in host_disks):
        raise SystemExit("official inputs must be regular files with comma-free paths")
    before = {str(p): sha(p) for p in host_disks}
    if kind == 'submission':
        env['WHU_SUBMISSION_JOBS'] = os.environ.get('WHU_SUBMISSION_JOBS', '1')
        env['WHU_SUBMISSION_LMBENCH'] = os.environ.get('WHU_SUBMISSION_LMBENCH', '1')
        # Existing container resources are explicit; compare them to the host
        # inputs in submission.py. Reuse does not invent missing bind mounts.
        for name, disk, host in zip(('RV', 'LA'),
                                   ('DOCKER_REUSE_RV_DISK', 'DOCKER_REUSE_LA_DISK'), host_disks):
            if not os.environ.get(disk):
                raise SystemExit('reuse needs ' + disk + ' as the existing container resource path')
            guest = os.environ[disk]
            if not guest.startswith('/') or any(c in guest for c in (',', '\n', '\r')):
                raise SystemExit('invalid container image path: ' + disk)
            env[name+'_DISK'] = guest
            env[name+'_SHA'] = before[str(host)]
    records = []
    archive = out/'source.tar'
    def excluded(info):
        parts = Path(info.name).parts
        if any(p.startswith('.') or p == '__pycache__' for p in parts): return None
        path = Path(info.name)
        if path.suffix in ('.o', '.d', '.asm', '.sym', '.pyc'): return None
        if info.name in ('kernel/kernel', 'mkfs/mkfs', 'user/usys.S'): return None
        if len(parts) == 2 and parts[0] == 'user' and parts[1].startswith('_'): return None
        if info.isfile(): records.append(dict(path=info.name, sha256=sha(ROOT/info.name)))
        return info
    with tarfile.open(archive, 'w') as tar:
        for name in ('Makefile', 'README', 'kernel', 'user', 'mkfs', 'scripts', 'mk'):
            tar.add(ROOT/name, arcname=name, filter=excluded)
    receipt = dict(kind=kind, container=container, image_id=expected, work=work,
                   source_archive_sha256=sha(archive), source=records, environment=env,
                   host_images_before=before)
    (out/'reuse.json').write_text(json.dumps(receipt, indent=2)+'\n')
    (out/'docker-image-id.txt').write_text(expected+'\n')
    with archive.open('rb') as source:
        subprocess.run([docker, 'exec', '-i', '-w', work, container, 'tar', '-xf', '-'],
                       stdin=source, check=True)
    entry = '''
test ! -e .git
find kernel user mk mkfs scripts -type f -print0 | sort -z | xargs -0 sha256sum > logs/run/source.sha256
sha256sum Makefile README >> logs/run/source.sha256
python3 -m venv --without-pip validation-venv
. validation-venv/bin/activate
python scripts/firmware-entry-test.py
'''
    submission = '''
test ! -e .git
find kernel user mk mkfs scripts -type f -print0 | sort -z | xargs -0 sha256sum > logs/run/submission/source.sha256
sha256sum Makefile README >> logs/run/submission/source.sha256
for artifact in kernel-rv kernel-la disk.img disk-la.img; do printf 'stale artifact\n' > "$artifact"; done
make -j4 all > logs/run/submission/build.log 2>&1
sha256sum kernel-rv kernel-la disk.img disk-la.img > logs/run/submission/artifacts.before.sha256
make -j4 all > logs/run/submission/incremental-build.log 2>&1
sha256sum kernel-rv kernel-la disk.img disk-la.img > logs/run/submission/artifacts.after.sha256
cmp logs/run/submission/artifacts.before.sha256 logs/run/submission/artifacts.after.sha256
python3 -m venv --without-pip validation-venv
. validation-venv/bin/activate
python scripts/boot/submission.py --rv-disk "$RV_DISK" --la-disk "$LA_DISK" --logs logs/run/submission
'''
    command = [docker, 'exec', '-w', work]
    for key, value in env.items(): command += ['-e', key+'='+value]
    log_dir = 'logs/run/submission' if kind == 'submission' else 'logs/run'
    command += [container, 'sh', '-eu', '-c',
                'mkdir -p "$1"; exec flock -n -E 75 /tmp/whu-validation.lock sh -eu -c "$2"',
                'validation', log_dir, submission if kind == 'submission' else entry]
    with (out/'runner.log').open('wb') as log:
        result = subprocess.run(command, stdout=log, stderr=subprocess.STDOUT)
    location = work+'/'+log_dir+'/.'
    export = subprocess.Popen([docker, 'cp', container+':'+location, '-'], stdout=subprocess.PIPE)
    with tarfile.open(fileobj=export.stdout, mode='r|') as tar:
        tar.extractall(out, filter='data')
    export.stdout.close()
    export_code = export.wait()
    receipt.update(returncode=result.returncode, export_returncode=export_code,
                   host_images_after={str(p): sha(p) for p in host_disks})
    (out/'reuse.json').write_text(json.dumps(receipt, indent=2)+'\n')
    if result.returncode == 75:
        print('复用容器正在执行另一批验证', file=sys.stderr)
    print((out/'runner.log').read_text(errors='replace')[-2500:])
    print('复用容器验证记录:', out)
    return result.returncode or export_code or int(before != receipt['host_images_after'])


if __name__ == '__main__':
    raise SystemExit(main())
