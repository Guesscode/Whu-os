#!/usr/bin/env python3
"""Exercise exported submission artifacts without injecting guest commands."""
import argparse
import collections
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'scripts'))
from basic_validate import validate


def digest(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def execve_output_error(output):
    # pre-2025 8b58dd16: test_runner.py skips empty lines between START/END;
    # execve_test.py requires these exact first two lines (including spaces).
    # Keep this scoring check separate from the basic semantic validator.
    lines = output.decode('utf-8', errors='replace').replace('\r\n', '\n').replace('\r', '\n')
    body = []
    started = False
    for line in lines.split('\n'):
        if not line:
            continue
        if not started:
            if '========== START ' in line:
                name = line.replace('=', '').replace(' ', '').replace('START', '')
                if name != 'test_execve':
                    return 'wrong start marker'
                started = True
        elif '========== END ' in line:
            if len(body) < 2:
                return 'fewer than two output lines'
            if body[:2] != ['  I am test_echo.', 'execve success.']:
                return 'first two output lines differ from official assertions'
            return ''
        else:
            body.append(line)
    return 'missing start or end marker'


def busybox_scope_errors(data, spans):
    """Every BusyBox record token must belong to one complete launcher body.

    Per-body parsing still checks identity, order, group markers and trailers.
    This whole-transcript check keeps records outside those bodies visible;
    it never strips prefixes or filters extra records before validation.
    """
    errors = []
    valid = []
    for number, (start, end) in enumerate(spans, 1):
        if not 0 <= start <= end <= len(data):
            errors.append(f'BusyBox scope: invalid body span {number}')
            continue
        for previous, left, right in valid:
            if max(start, left) < min(end, right):
                errors.append(f'BusyBox scope: overlapping bodies {previous} and {number}')
        valid.append((number, start, end))
    for token in re.finditer(rb'testcase |linux-suite: ', data):
        owners = sum(start <= token.start() and token.end() <= end
                     for _, start, end in valid)
        if owners != 1:
            line = data.count(b'\n', 0, token.start()) + 1
            errors.append(f'BusyBox scope: line {line} token belongs to {owners} bodies')
    return errors


def run(profile, disk, out, timeout):
    out.mkdir(parents=True, exist_ok=True)
    rv = profile == 'riscv-qemu'
    suffix = 'rv' if rv else 'la'
    machine = 'riscv64' if rv else 'loongarch64'
    kernel = Path('kernel-' + suffix)
    native = Path('disk.img' if rv else 'disk-la.img')
    config = dict(line.split('=', 1) for line in
                  Path(f'build/submission/{profile}/run.conf').read_text().splitlines())
    header = kernel.read_bytes()[:64]
    if (header[:6] != b'\x7fELF\x02\x01' or
            int.from_bytes(header[18:20], 'little') != (243 if rv else 258)):
        raise RuntimeError(f'{kernel}: wrong ELF architecture')
    for exported, internal in ((kernel, config['KERNEL']), (native, config['FS_IMAGE'])):
        if digest(exported) != digest(internal):
            raise RuntimeError(f'{exported}: stale submission artifact')
    from mkaux import inspect as inspect_aux
    layout=inspect_aux(native)
    (out/'aux-layout.json').write_text(json.dumps(layout,indent=2)+'\n')
    sys.path.insert(0,str(ROOT/'scripts/boot'))
    from busybox import extract_inputs, parse_transcript
    busybox_inputs=extract_inputs(profile,disk,out/'busybox-inputs',('musl','glibc'))
    before = {str(p): digest(p) for p in (disk, native)}
    (out / 'images.before.json').write_text(json.dumps(before, indent=2) + '\n')
    expected_sha = os.environ.get('RV_SHA' if rv else 'LA_SHA')
    if expected_sha and before[str(disk)] != expected_sha:
        raise RuntimeError('container disk differs from host input')
    manifest = subprocess.check_output(['bash', 'scripts/basic-image-inventory.sh', str(disk)])
    (out / 'manifest.tsv').write_bytes(manifest)
    rows = [line.split('\t') for line in manifest.decode().splitlines()[1:]]
    # snapshot keeps source disks unchanged while exposing the platform's writable
    # VirtIO device features (readonly=on would hide that compatibility problem).
    qemu = os.environ.get('QEMU_RISCV' if rv else 'QEMU_LOONGARCH',
                          'qemu-system-' + machine)
    cmd = [qemu]
    if rv:
        cmd += ['-machine', 'virt']
    cmd += ['-kernel', str(kernel), '-m', '1G', '-nographic', '-smp', '1']
    if rv:
        cmd += ['-bios', 'default']
    cmd += ['-drive', f'file={disk},if=none,format=raw,id=x0', '-device',
            'virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0' if rv else 'virtio-blk-pci,drive=x0',
            '-drive', f'file={native},if=none,format=raw,id=x1', '-device',
            'virtio-blk-device,drive=x1,bus=virtio-mmio-bus.1' if rv else 'virtio-blk-pci,drive=x1',
            '-no-reboot', '-device',
            'virtio-net-device,netdev=net' if rv else 'virtio-net-pci,netdev=net0',
            '-netdev', 'user,id=net' if rv else 'user,id=net0', '-rtc', 'base=utc', '-snapshot']
    (out / 'command.json').write_text(json.dumps(cmd, indent=2) + '\n')
    (out / 'qemu-version.txt').write_bytes(subprocess.check_output([qemu, '--version']))
    problem = ''
    with (out / 'guest.log').open('wb') as log:
        try:
            result = subprocess.run(cmd, stdin=subprocess.DEVNULL, stdout=log,
                                    stderr=subprocess.STDOUT, timeout=timeout)
            if result.returncode:
                problem = f'QEMU exited {result.returncode}'
        except subprocess.TimeoutExpired:
            problem = 'QEMU did not shut down before timeout'
    after = {str(p): digest(p) for p in (disk, native)}
    (out / 'images.after.json').write_text(json.dumps(after, indent=2) + '\n')
    if before != after:
        raise RuntimeError('source disk changed')
    data = (out / 'guest.log').read_bytes().replace(b'\r\n', b'\n')
    errors = [problem] if problem else []
    if b'panic:' in data or b'BOOT-FAIL:' in data:
        errors.append('kernel boot/panic failure')
    expected_groups = [f'#### OS COMP TEST GROUP {edge} {suite}-{libc} ####'.encode()
                       for suite in ('basic','busybox') for libc in ('musl', 'glibc')
                       for edge in ('START', 'END')]
    groups = re.findall(rb'^#### OS COMP TEST GROUP .*? ####$', data, re.M)
    if groups != expected_groups:
        errors.append('missing/out-of-order basic/BusyBox group markers')
    if b'contest: complete' not in data:
        errors.append('runner did not complete')
    expected = [row[3] for row in rows]+[f'/{libc}/busybox_testcode.sh' for libc in ('musl','glibc')]
    starts = [p.decode() for p in re.findall(rb'^contest: start (\S+)$', data, re.M)]
    ends = [p.decode() for p in re.findall(rb'^contest: end (\S+) exit=-?\d+$', data, re.M)]
    if starts != expected or ends != expected:
        errors.append('runner order/coverage differs from official manifest')
    cases = []
    for libc, ordinal, name, path, sha, interpreter in rows:
        pattern = (rb'^contest: start ' + re.escape(path.encode()) + rb'\n(.*?)'
                   rb'^contest: end ' + re.escape(path.encode()) + rb' exit=(-?\d+)\n')
        match = re.search(pattern, data, re.M | re.S)
        code, reason = None, ''
        if not match:
            status, reason = 'not-run', 'missing case boundary'
        else:
            body, code = match[1], int(match[2])
            (out / f'{libc}-{ordinal}-{name}.log').write_bytes(body)
            if name == 'execve':
                output_error = execve_output_error(body)
                if output_error:
                    errors.append(f'{path}: official execve output: {output_error}')
            if code == 127:
                status = 'exec-failed'
            elif code:
                status = 'nonzero-exit'
            else:
                status, reason = validate(name, body, machine)
        cases.append(dict(libc=libc, case=name, path=path, status=status,
                          exit=code, reason=reason))
        if status != 'passed':
            errors.append(f'{path}: {status}: {reason}')
    (out / 'results.json').write_text(json.dumps(cases, indent=2) + '\n')
    regression = subprocess.run([sys.executable, 'scripts/boot/basic-compare.py',
                                 '--profile', profile, '--results', str(out / 'results.json'),
                                 '--sha256', before[str(disk)]])
    if regression.returncode:
        errors.append('basic semantic regression')
    busybox_results=[]
    busybox_spans=[]
    for libc in ('musl','glibc'):
        path=f'/{libc}/busybox_testcode.sh'
        pattern=(rb'^contest: start '+re.escape(path.encode())+rb'\n(.*?)'
                 rb'^contest: end '+re.escape(path.encode())+rb' exit=(-?\d+)\n')
        match=re.search(pattern,data,re.M|re.S)
        body=match[1] if match else b''
        if match:busybox_spans.append(match.span(1))
        result=parse_transcript(body,profile,libc,busybox_inputs[libc],require_semantics=True)
        if not match or int(match[2]) != 0:
            result['errors'].append('launcher missing or nonzero')
            result['status']='failed'
        if result['errors']:errors.append(f'{libc}: BusyBox validation failed')
        (out/f'busybox-{libc}.json').write_text(json.dumps(result,indent=2)+'\n')
        (out/f'busybox-{libc}.log').write_bytes(body)
        busybox_results.append(dict(libc=libc,status=result['status'],records=len(result['observed_records']),
                                    supplemental_semantics=result['supplemental_semantics']))
    errors.extend(busybox_scope_errors(data,busybox_spans))
    summary = dict(profile=profile, status='failed' if errors else 'passed', errors=errors,
                   cases=dict(collections.Counter(case['status'] for case in cases)),busybox=busybox_results)
    (out / 'summary.json').write_text(json.dumps(summary, indent=2) + '\n')
    print(json.dumps(summary), flush=True)
    return bool(errors)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--rv-disk', type=Path, required=True)
    parser.add_argument('--la-disk', type=Path, required=True)
    parser.add_argument('--logs', type=Path, required=True)
    parser.add_argument('--timeout', type=int, default=600)
    args = parser.parse_args()
    os.chdir(ROOT)
    failed = False
    for profile, disk in (('riscv-qemu', args.rv_disk), ('loongarch-qemu', args.la_disk)):
        try:
            failed |= run(profile, disk.resolve(), args.logs / profile, args.timeout)
        except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
            print(f'{profile}: {error}', flush=True)
            failed = True
    return int(failed)


if __name__ == '__main__':
    raise SystemExit(main())
