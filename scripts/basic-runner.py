#!/usr/bin/env python3
"""Run one QEMU per basic case; called inside an isolated build directory.

A zero exit alone is insufficient: apply case-specific output checks as well.
Cases without a validator are reported as unverified.
"""
import argparse
import json
import os
import re
import selectors
import subprocess
import time
from pathlib import Path
from basic_validate import validate

parser = argparse.ArgumentParser()
parser.add_argument('--disk', required=True)
parser.add_argument('--manifest', required=True)
parser.add_argument('--logs', required=True)
parser.add_argument('--timeout', type=float, default=15)
parser.add_argument('--filter', default='')
args = parser.parse_args()

if args.timeout <= 0:
    parser.error('timeout must be positive')
Path(args.logs).mkdir(parents=True, exist_ok=True)
rows = Path(args.manifest).read_text().splitlines()
if not rows or rows[0] != 'libc\tordinal\tcase\tpath\tsha256\tinterpreter':
    raise SystemExit('invalid basic manifest')
results = []
for row in rows[1:]:
    fields = row.split('\t')
    if len(fields) != 6 or fields[0] not in ('musl', 'glibc') or not fields[1].isdigit() or not re.fullmatch(r'[A-Za-z0-9_-]+', fields[2]) or fields[3] != f'/{fields[0]}/basic/{fields[2]}':
        raise SystemExit('invalid basic manifest row')
    libc, ordinal, name, path, _, _ = fields
    if args.filter and not re.search(args.filter, path):
        continue
    command = ['qemu-system-riscv64', '-machine', 'virt', '-bios', 'none',
        '-kernel', 'kernel/kernel', '-m', '128M', '-smp', '1', '-nographic',
        '-snapshot', '-global', 'virtio-mmio.force-legacy=false',
        '-drive', 'file=fs-abi-v1.img,if=none,format=raw,id=x0',
        '-device', 'virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0',
        '-drive', f'file={args.disk},if=none,format=raw,readonly=on,id=x1',
        '-device', 'virtio-blk-device,drive=x1,bus=virtio-mmio-bus.1']
    p = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, bufsize=0)
    sel = selectors.DefaultSelector()
    sel.register(p.stdout, selectors.EVENT_READ)
    deadline = time.monotonic() + args.timeout
    output = bytearray()
    sent = False
    result = 'timeout'
    code = None
    reason = ''
    pattern = re.compile(rb'basic-run: ' + re.escape(path.encode()) + rb' exit=(-?\d+)\r?\n')
    try:
        while time.monotonic() < deadline:
            events = sel.select(min(0.2, max(0, deadline-time.monotonic())))
            if not events and p.poll() is not None:
                result = 'qemu-exited'
                break
            for key, _ in events:
                data = os.read(key.fd, 65536)
                if not data:
                    result = 'qemu-exited'
                    break
                output.extend(data)
            if b'panic:' in output:
                result = 'kernel-panic'
                break
            if not sent and b'init: starting sh' in output and b'$ ' in output:
                p.stdin.write(f'basic_run {path}\n'.encode())
                p.stdin.flush()
                sent = True
            match = pattern.search(output)
            if match:
                code = int(match.group(1))
                if b'basic-run: exec failed ' in output:
                    result = 'exec-failed'
                elif code:
                    result = 'nonzero-exit'
                else:
                    result, reason = validate(name, output)
                break
    finally:
        p.terminate()
        try:
            p.wait(timeout=2)
        except subprocess.TimeoutExpired:
            p.kill()
            p.wait()
        sel.close()
    filename = f'{libc}-{ordinal}-{name}.log'
    (Path(args.logs) / filename).write_bytes(output)
    results.append({'libc': libc, 'case': name, 'path': path, 'status': result,
                    'exit': code, 'reason': reason, 'log': filename})
    print(f'{path}: {result}' + (f' ({code})' if code is not None else ''), flush=True)
    (Path(args.logs) / 'results.json').write_text(json.dumps(results, indent=2) + '\n')

if not results:
    raise SystemExit('no matching test cases')
passed = sum(r['status'] == 'passed' for r in results)
print(f'validated: {passed}/{len(results)} ({100 * passed / len(results):.2f}%)', flush=True)
# Failed, timed-out and unverified cases all remain in the denominator.
if passed * 100 < len(results) * 80:
    raise SystemExit(1)
