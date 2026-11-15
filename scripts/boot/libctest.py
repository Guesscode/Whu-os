#!/usr/bin/env python3
"""Run five original libctest invocations through the image's runtest/entry.

The fixed runner returns 1 even after Pass!. Keep that protocol, setup errors,
body judgement and host transport status separate. This is not a full suite or
an official scorer. A common runner blocker leaves the other cases not-run.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import time

from busybox import image_cat, write_json, MACHINES
from smoke import Guest, command, ROOT

LIBCS = ('musl', 'glibc')
MODES = ('static', 'dynamic')
CASES = ('argv', 'clock_gettime', 'env', 'fdopen', 'string')
FAULT = re.compile(r'panic:|BOOT-FAIL:|usertrap(?:\(\))?:')
SOURCE_ERROR = re.compile(r'(?:^|\s)src/[^\s:]+:\d+:|\b(?:runtest|setrlim)\.c:\d+:')
SOURCE_HINT = re.compile(r'src(?:/|$)|(?:common|functional|regression)/|'
                         r'\b(?:runtest|setrlim)\.c\b')
SETUP_DIAGNOSTIC = re.compile(r'\b(?:getrlimit|setrlimit)\b|'
                              r'\b(?:exec|fork|waitpid|kill|sigtimedwait)\s+failed\b|'
                              r'error while loading shared libraries:')


def digest(path):
    value = hashlib.sha256()
    with Path(path).open('rb') as stream:
        for block in iter(lambda: stream.read(8 * 1024 * 1024), b''):
            value.update(block)
    return value.hexdigest()


def manifest_rows(data, mode):
    if mode not in MODES:
        raise ValueError('unsupported entry mode')
    text = data.decode('utf-8')
    if not text.endswith('\n') or '\r' in text or '\0' in text:
        raise ValueError('manifest must contain complete LF text lines')
    pattern = re.compile(r'\./runtest\.exe -w entry-' + mode + r'\.exe ([a-zA-Z0-9_]+)')
    rows, names = [], []
    for ordinal, line in enumerate(text[:-1].split('\n'), 1):
        match = pattern.fullmatch(line)
        if not match:
            raise ValueError(f'unexpected original invocation at line {ordinal}: {line}')
        name = match[1]
        names.append(name)
        if name in CASES:
            rows.append(dict(ordinal=ordinal, case=name, raw_command=line,
                             entry=f'entry-{mode}.exe'))
    if tuple(row['case'] for row in rows) != CASES:
        raise ValueError('missing, repeated or reordered selected original invocation')
    if len(set(names)) != len(names):
        raise ValueError('duplicate original case identity')
    return rows


def extract_inputs(profile, disk, out, libcs):
    inputs = {}
    for libc in libcs:
        target = out / libc
        target.mkdir(parents=True, exist_ok=True)
        files, contents = {}, {}
        for name in ('libctest_testcode.sh', 'run-static.sh', 'run-dynamic.sh',
                     'runtest.exe', 'entry-static.exe', 'entry-dynamic.exe'):
            path = f'/{libc}/{name}'
            data = image_cat(disk, path, target / (name + '.debugfs.log'))
            (target / name).write_bytes(data)
            row = dict(path=path, sha256=hashlib.sha256(data).hexdigest(), size=len(data))
            if name.endswith('.exe'):
                if len(data) < 64 or data[:6] != b'\x7fELF\x02\x01':
                    raise ValueError(f'{path}: expected ELF64 little-endian')
                machine = struct.unpack_from('<H', data, 18)[0]
                if machine != MACHINES[profile]:
                    raise ValueError(f'{path}: wrong ELF machine {machine}')
                row.update(elf_machine=machine, elf_type=struct.unpack_from('<H', data, 16)[0],
                           elf_flags=struct.unpack_from('<I', data, 48)[0])
            else:
                contents[name] = data
            files[name] = row
        commands = {mode: manifest_rows(contents[f'run-{mode}.sh'], mode) for mode in MODES}
        inputs[libc] = dict(files=files, commands=commands)
        write_json(target / 'manifest.json', inputs[libc])
    write_json(out / 'manifest.json', inputs)
    return inputs


def parse_transcript(data, profile, libc, mode, row):
    """Require a unique complete original START/END and native exit record.

    Do not strip arbitrary prefixes, whitespace, isolated CR, foreign records or
    malformed marker lines. QEMU's CRLF is accepted; raw text remains available.
    """
    case, entry = row['case'], f'entry-{mode}.exe'
    start = f'========== START {entry} {case} =========='
    end = f'========== END {entry} {case} =========='
    parent_pattern = re.compile(r'linux-run: /basic_prep exit=(-?\d+)')
    failure_pattern = re.compile(r'FAIL ' + re.escape(case) + r' \[(.+)\]')
    state, starts, ends = 'before', [], []
    passes, failures, parents, protocol, setup, body_errors, faults, calls = [], [], [], [], [], [], [], []
    fragments = []
    lines = data.decode('utf-8', errors='replace').split('\n')
    for number, raw in enumerate(lines, 1):
        complete = number < len(lines)
        line = raw[:-1] if complete and raw.endswith('\r') else raw
        if '\r' in line or '\0' in line or '\ufffd' in line:
            protocol.append(f'line {number}: invalid control or undecodable byte')
        if line == start:
            starts.append(number)
            if state != 'before' or not complete:
                protocol.append(f'line {number}: misplaced or incomplete START')
            state = 'inside'
        elif line == end:
            ends.append(number)
            if state != 'inside' or not complete:
                protocol.append(f'line {number}: misplaced or incomplete END')
            state = 'after'
        elif ('========== START' in line or '========== END' in line or
              re.search(r'\b(?:START|END) entry-(?:static|dynamic)\.exe', line)):
            protocol.append(f'line {number}: foreign or malformed runner marker')
        if 'Pass!' in line:
            passes.append(dict(line=number, text=line))
            if line != 'Pass!' or state != 'inside' or not complete:
                protocol.append(f'line {number}: misplaced or malformed Pass!')
        if 'FAIL' in line:
            failure = failure_pattern.fullmatch(line)
            failures.append(dict(line=number, text=line, reason=failure[1] if failure else None))
            if failure is None or state != 'inside' or not complete:
                protocol.append(f'line {number}: misplaced or malformed FAIL')
        parent = parent_pattern.fullmatch(line)
        if parent:
            parents.append(dict(line=number, code=int(parent[1])))
            if state != 'after' or not complete:
                protocol.append(f'line {number}: misplaced or incomplete native exit')
        elif 'linux-run:' in line:
            protocol.append(f'line {number}: unexpected native launcher record')
        source_error = SOURCE_ERROR.search(line)
        kernel_tokens = list(re.finditer(r'linux syscall ', line))
        fragment = None
        if kernel_tokens and (kernel_tokens[0].start() != 0 or len(kernel_tokens) != 1):
            fragment = 'kernel diagnostic interleaves other output'
        elif SOURCE_HINT.search(line) and not source_error:
            fragment = 'incomplete or malformed source diagnostic'
        if fragment:
            # User writes may be interrupted even inside a filename/line number.
            # Preserve each physical line; never splice around kernel output to
            # reconstruct a diagnostic or, worse, manufacture a valid Pass!.
            record = dict(line=number, text=line, rawline=raw, fragment=fragment)
            setup.append(record)
            fragments.append(record)
            protocol.append(f'line {number}: ambiguous diagnostic fragment: {fragment}')
        elif source_error:
            record = dict(line=number, text=line)
            if 'src/common/' in line or re.search(r'\b(?:runtest|setrlim)\.c:\d+:', line):
                setup.append(record)
            else:
                body_errors.append(record)
        elif SETUP_DIAGNOSTIC.search(line):
            setup.append(dict(line=number, text=line))
        if FAULT.search(line):
            faults.append(dict(line=number, text=line))
        calls.extend(int(value) for value in re.findall(r'linux syscall (\d+) not implemented', line))
    if len(starts) != 1 or len(ends) != 1:
        protocol.append(f'expected unique START/END, got {len(starts)}/{len(ends)}')
    if len(parents) != 1:
        protocol.append(f'expected one native exit, got {len(parents)}')
    elif parents[0]['code'] != 1:
        protocol.append(f'fixed original runner must return 1, got {parents[0]["code"]}')
    if len(passes) > 1 or (passes and failures):
        protocol.append('duplicate Pass! or contradictory Pass!/FAIL')
    if not passes and not failures:
        protocol.append('missing original body judgement')
    if faults:
        protocol.append('guest fault reported')
    body_pass = len(passes) == 1 and not failures and not body_errors and not protocol
    setup_text = '\n'.join(item['text'] for item in setup)
    blocker = None
    if 'sigtimedwait failed:' in setup_text:
        blocker = 'runner-signal-wait'
    elif 'setrlim.c:' in setup_text or re.search(r'\b(?:getrlimit|setrlimit)\b', setup_text):
        blocker = 'runner-setup-rlimit'
    elif re.search(r'\b(?:exec|fork|waitpid|kill) failed:', setup_text):
        blocker = 'runner-lifecycle'
    elif mode == 'dynamic' and any(item['reason'] == 'status 127' for item in failures):
        blocker = 'dynamic-entry-startup-127-unresolved'
    elif protocol:
        blocker = 'runner-protocol-or-transport'
    elif setup:
        blocker = 'runner-setup-diagnostic'
    judgement = 'passed' if len(passes) == 1 and not failures else 'failed' if failures else 'missing'
    body_status = ('passed' if body_pass else 'not-established' if setup or protocol or
                   blocker == 'dynamic-entry-startup-127-unresolved' else
                   'failed' if failures or body_errors else 'not-established')
    status = 'passed' if body_pass and not setup else 'setup-blocked' if body_pass and setup else 'failed'
    return dict(profile=profile, libc=libc, mode=mode, **row, status=status,
                body_status=body_status, runner_judgement=judgement,
                setup_status='diagnostic-present' if setup else 'no-diagnostic-observed',
                setup_diagnostics=setup, body_diagnostics=body_errors, protocol_errors=protocol,
                diagnostic_fragments=fragments,
                pass_records=passes, failure_records=failures, guest_faults=faults,
                runner_exit=parents[0]['code'] if len(parents) == 1 else None,
                body_raw_exit=None, body_raw_exit_status='not-directly-collected',
                unimplemented_syscalls=sorted(set(calls)), common_blocker=blocker,
                reference_scoring='not-run')


def not_run(profile, libc, mode, row, reason):
    return dict(profile=profile, libc=libc, mode=mode, **row, status='not-run',
                body_status='not-run', setup_status='not-run', runner_exit=None,
                body_raw_exit=None, reason=reason)


def run_group(profile, disk, out, libc, mode, manifest, timeout):
    out.mkdir(parents=True, exist_ok=True)
    qemu = command(profile, 1, disk=str(disk))
    config = dict(line.split('=', 1) for line in
                  (ROOT / 'build' / profile / 'run.conf').read_text().splitlines())
    native = ROOT / config['FS_IMAGE']
    before = digest(native)
    write_json(out / 'command.json', dict(qemu=qemu, cwd=f'/{libc}',
               environment='basic_prep passes envp=NULL; unchanged baseline invocation',
               io='QEMU console combines guest stdout/stderr; raw bytes preserved'))
    rows, guest, problem, blocker = [], None, None, None
    selected = manifest['commands'][mode]
    try:
        guest = Guest(qemu, out / 'guest.log')
        guest.expect(b'$ ', 45)
        for row in selected:
            if blocker:
                rows.append(not_run(profile, libc, mode, row, blocker))
                continue
            invocation = f'linux_run /basic_prep /{libc}/runtest.exe -w {row["entry"]} {row["case"]}'
            offset, started, error = len(guest.data), time.monotonic(), None
            try:
                guest.send(invocation)
                guest.expect(b'linux-run: /basic_prep exit=', timeout)
                guest.expect(b'\n', 5)
                guest.expect(b'$ ', 10)
            except Exception as failure:
                error = str(failure)[-2000:]
            raw = bytes(guest.data[offset:])
            (out / (row['case'] + '.log')).write_bytes(raw)
            result = parse_transcript(raw, profile, libc, mode, row)
            result.update(command=invocation, elapsed_seconds=time.monotonic() - started,
                          log=row['case'] + '.log', log_sha256=hashlib.sha256(raw).hexdigest(),
                          input_sha256={name: info['sha256'] for name, info in manifest['files'].items()})
            if error:
                result.update(status='timeout' if error.startswith('timeout ') else 'transport-error',
                              transport_error=error, common_blocker='guest-transport-failure')
            rows.append(result)
            blocker = result['common_blocker']
            print(f'{profile} {libc} {mode} {row["case"]}: {result["status"]}; '
                  f'body={result["body_status"]}; setup={result["setup_status"]}; '
                  f'runner={result["runner_exit"]}', flush=True)
    except Exception as failure:
        problem = str(failure)[-2000:]
    finally:
        if guest is not None:
            try:
                guest.close()
            except Exception as failure:
                problem = (problem or '') + '\ncleanup: ' + str(failure)
    for row in selected[len(rows):]:
        rows.append(not_run(profile, libc, mode, row, problem or 'earlier transport failure'))
    unchanged = digest(native) == before
    result = dict(profile=profile, libc=libc, mode=mode, rows=rows,
                  status='passed' if all(row['status'] == 'passed' for row in rows) and not problem and unchanged else 'not-passed',
                  transport_error=problem, native_source_sha256=before, native_source_unchanged=unchanged,
                  isolation='fresh VM and writable native snapshot per libc/mode; entire VM terminated')
    write_json(out / 'results.json', result)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--profile', required=True, choices=tuple(MACHINES))
    parser.add_argument('--disk', required=True, type=Path)
    parser.add_argument('--logs', required=True, type=Path)
    parser.add_argument('--libc', default='both', choices=('both',) + LIBCS)
    parser.add_argument('--mode', default='both', choices=('both',) + MODES)
    parser.add_argument('--timeout', default=35, type=float)
    parser.add_argument('--extract-only', action='store_true')
    args = parser.parse_args()
    if not 5 < args.timeout <= 300:
        parser.error('host timeout must be >5 and <=300 seconds; original runner timeout remains 5')
    args.logs = args.logs.resolve()
    args.logs.mkdir(parents=True, exist_ok=True)
    libcs = LIBCS if args.libc == 'both' else (args.libc,)
    modes = MODES if args.mode == 'both' else (args.mode,)
    os.chdir(ROOT)
    try:
        args.disk = args.disk.resolve(strict=True)
        inputs = extract_inputs(args.profile, args.disk, args.logs / 'inputs', libcs)
    except (OSError, ValueError, UnicodeError, subprocess.SubprocessError) as error:
        write_json(args.logs / 'summary.json', dict(status='environment-error', error=str(error), groups_run=0))
        print(str(error), flush=True)
        return 2
    if args.extract_only:
        write_json(args.logs / 'summary.json', dict(status='inputs-extracted', groups_run=0))
        return 0
    groups = []
    for mode in modes:
        for libc in libcs:
            groups.append(run_group(args.profile, args.disk, args.logs / libc / mode,
                                    libc, mode, inputs[libc], args.timeout))
            write_json(args.logs / 'results.json', groups)
    rows = [row for group in groups for row in group['rows']]
    passed = all(group['status'] == 'passed' for group in groups)
    write_json(args.logs / 'summary.json', dict(status='passed' if passed else 'not-passed',
               groups_run=len(groups), selected=len(rows), executed=sum(row['status'] != 'not-run' for row in rows),
               passed=sum(row['status'] == 'passed' for row in rows),
               body_passed=sum(row['body_status'] == 'passed' for row in rows),
               not_run=sum(row['status'] == 'not-run' for row in rows), cpus=1, jobs=1,
               modes=list(modes), libcs=list(libcs), reference_scoring='not-run',
               scope='five original invocations per combination; not full static107/dynamic110'))
    return int(not passed)


if __name__ == '__main__':
    raise SystemExit(main())
