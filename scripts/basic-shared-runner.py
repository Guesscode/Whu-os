#!/usr/bin/env python3
"""Run the complete basic manifest in order in one QEMU and one disk snapshot."""
import argparse
import json
import os
import re
import selectors
import subprocess
import tempfile
import time
from pathlib import Path
from basic_validate import validate

root = Path(__file__).resolve().parent.parent
parser = argparse.ArgumentParser()
parser.add_argument('image', type=Path)
parser.add_argument('--timeout', type=float, default=15, help='per-case seconds')
args = parser.parse_args()
if args.timeout <= 0 or not args.image.is_file():
    parser.error('a readable image and positive timeout are required')
image = args.image.resolve()
logroot = root / 'logs/run'
logroot.mkdir(parents=True, exist_ok=True)
out = Path(tempfile.mkdtemp(prefix='basic-shared-', dir=logroot))
manifest = subprocess.check_output([str(root / 'scripts/basic-image-inventory.sh'), str(image)])
(out / 'manifest.tsv').write_bytes(manifest)
rows = manifest.decode().splitlines()
if not rows or rows[0] != 'libc\tordinal\tcase\tpath\tsha256\tinterpreter':
    raise SystemExit('invalid manifest')
cases = []
for line in rows[1:]:
    fields = line.split('\t')
    if len(fields) != 6 or fields[0] not in ('musl', 'glibc') or not fields[1].isdigit() or not re.fullmatch(r'[A-Za-z0-9_-]+', fields[2]) or fields[3] != f'/{fields[0]}/basic/{fields[2]}':
        raise SystemExit('invalid manifest row')
    cases.append(fields[:4])
if not cases:
    raise SystemExit('empty manifest')
print('日志:', out, flush=True)
name = 'xv6-basic-shared-' + out.name + '-' + str(os.getpid())
env = os.environ.copy()
env.update(XV6_EXT4_IMAGE=str(image), XV6_CONTAINER_NAME=name,
           XV6_CONTAINER_TIMEOUT=str(int(len(cases) * args.timeout + 120)))
p = subprocess.Popen([str(root / 'scripts/docker-run.sh'), 'riscv-qemu'], cwd=root,
                     stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                     stderr=subprocess.STDOUT, env=env, bufsize=0)
selector = selectors.DefaultSelector()
selector.register(p.stdout, selectors.EVENT_READ)
results = []
transcript = (out / 'session.log').open('wb')

def collect(buf, deadline):
    if time.monotonic() >= deadline:
        return 'timeout'
    for key, _ in selector.select(min(.2, max(0, deadline-time.monotonic()))):
        data = os.read(key.fd, 65536)
        if not data:
            return 'qemu-exited'
        buf.extend(data)
        transcript.write(data)
        transcript.flush()
    if b'panic:' in buf:
        return 'kernel-panic'
    return ''

try:
    boot = bytearray()
    deadline = time.monotonic() + 90
    problem = ''
    while b'init: starting sh' not in boot or b'$ ' not in boot:
        problem = collect(boot, deadline)
        if problem:
            break
    for libc, ordinal, case, path in cases:
        code = None
        reason = ''
        output = bytearray()
        if problem:
            status = 'not-run'
            reason = problem
        else:
            try:
                p.stdin.write(f'basic_run {path}\n'.encode())
                p.stdin.flush()
            except BrokenPipeError:
                problem = 'qemu-exited'
            deadline = time.monotonic() + args.timeout
            pattern = re.compile(rb'basic-run: ' + re.escape(path.encode()) + rb' exit=(-?\d+)\r?\n')
            while not problem:
                problem = collect(output, deadline)
                match = pattern.search(output)
                if match:
                    code = int(match.group(1))
                    break
            if problem:
                status, reason = problem, problem
            elif code:
                status = 'nonzero-exit'
            else:
                status, reason = validate(case, output)
        filename = f'{libc}-{ordinal}-{case}.log'
        (out / filename).write_bytes(output)
        results.append(dict(libc=libc, case=case, path=path, status=status,
                            exit=code, reason=reason, log=filename))
        (out / 'results.json').write_text(json.dumps(results, indent=2) + '\n')
        print(f'{path}: {status}' + (f' ({code})' if code is not None else ''), flush=True)
finally:
    try:
        p.stdin.write(b'\x01x')
        p.stdin.flush()
    except (BrokenPipeError, OSError):
        pass
    try:
        p.wait(timeout=5)
    except subprocess.TimeoutExpired:
        p.kill()
        p.wait()
    selector.close()
    transcript.close()
    # Docker create/start can outlive its client. Remove by our unique name.
    try:
        subprocess.run(['docker', 'rm', '-f', name], stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL, timeout=5, check=False)
    except subprocess.TimeoutExpired:
        print('警告：无法确认容器清理，请检查', name, flush=True)

passed = sum(x['status'] == 'passed' for x in results)
print(f'validated: {passed}/{len(cases)} ({100 * passed / len(cases):.2f}%)')
if len(results) != len(cases) or passed * 100 < len(cases) * 80:
    raise SystemExit(1)
