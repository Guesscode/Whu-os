#!/usr/bin/env python3
"""Run the image's unchanged BusyBox script; validate ordered wrapper evidence.

This is not the platform scorer or a substitute for semantic checks. The official
wrapper does not expose individual exit codes, including the special false case.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess

from smoke import Guest, command, ROOT

LIBCS = ('musl', 'glibc')
MACHINES = {'riscv-qemu': 243, 'loongarch-qemu': 258}
CASE_TOKEN = re.compile(r'testcase ')
CASE = re.compile(r'testcase busybox (.*) (success|fail)')
FAULT = re.compile(r'panic:|BOOT-FAIL:|usertrap(?:\(\))?:')


def write_json(path, value):
    Path(path).write_text(json.dumps(value, indent=2, ensure_ascii=False) + '\n')


def read_value(line):
    """Default-IFS read without -r, for one physical line of this manifest.

    Preserve escaped whitespace when trimming IFS. Continuations are rejected:
    the fixed official input has none, so silently inventing their identities
    would hide an input-version change.
    """
    value = []
    index = 0
    while index < len(line):
        char = line[index]
        escaped = char == '\\'
        if escaped:
            index += 1
            if index == len(line):
                raise ValueError('manifest continuation requires explicit support')
            char = line[index]
        value.append((char, escaped))
        index += 1
    while value and value[0][0] in ' \t' and not value[0][1]:
        value.pop(0)
    while value and value[-1][0] in ' \t' and not value[-1][1]:
        value.pop()
    return ''.join(char for char, _ in value)


def manifest_rows(data, expected_count=55):
    text = data.decode('utf-8')
    if not text.endswith('\n') or '\r' in text or '\0' in text:
        raise ValueError('manifest must contain complete LF text lines')
    lines = text[:-1].split('\n')
    if len(lines) != expected_count:
        raise ValueError(f'expected {expected_count} manifest lines, got {len(lines)}')
    rows = []
    for ordinal, raw in enumerate(lines, 1):
        value = read_value(raw)
        if not value:
            raise ValueError(f'empty command at manifest line {ordinal}')
        rows.append(dict(ordinal=ordinal, raw_command=raw, expected_echo=value))
    return rows


def image_cat(disk, path, diagnostics):
    # debugfs is read-only unless -w is supplied. A missing file can still exit
    # zero; callers must validate its actual content instead of trusting rc.
    result = subprocess.run(['debugfs', '-R', 'cat ' + path, str(disk)],
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                            timeout=30, check=False)
    Path(diagnostics).write_bytes(result.stderr)
    if result.returncode or not result.stdout:
        raise ValueError(f'cannot read image file {path}: '
                         f'{result.stderr.decode(errors="replace").strip()}')
    return result.stdout


def extract_inputs(profile, disk, out, libcs):
    inputs = {}
    for libc in libcs:
        target = out / libc
        target.mkdir(parents=True, exist_ok=True)
        files = {}
        content = {}
        for name in ('busybox_testcode.sh', 'busybox_cmd.txt', 'busybox'):
            path = f'/{libc}/{name}'
            data = image_cat(disk, path, target / (name + '.debugfs.log'))
            files[name] = dict(path=path, sha256=hashlib.sha256(data).hexdigest(),
                               size=len(data))
            if name != 'busybox':
                (target / name).write_bytes(data)
                content[name] = data
            else:
                if len(data) < 64 or data[:6] != b'\x7fELF\x02\x01':
                    raise ValueError(f'{path} is not ELF64 little-endian')
                machine = struct.unpack_from('<H', data, 18)[0]
                if machine != MACHINES[profile]:
                    raise ValueError(f'{path}: ELF machine {machine}, expected '
                                     f'{MACHINES[profile]}')
                files[name]['elf_machine'] = machine
        script = content['busybox_testcode.sh'].decode('utf-8')
        for edge in ('START', 'END'):
            marker = f'#### OS COMP TEST GROUP {edge} busybox-{libc} ####'
            if script.count(marker) != 1:
                raise ValueError(f'{libc}: missing or duplicate {edge} script marker')
        rows = manifest_rows(content['busybox_cmd.txt'])
        inputs[libc] = dict(files=files, commands=rows)
        write_json(target / 'manifest.json', inputs[libc])
    write_json(out / 'manifest.json', inputs)
    return inputs


def parse_transcript(data, profile, libc, manifest, require_semantics=False):
    """Strict positional matching: never repair missing/reordered observations.

    Commands such as clear and printf need not finish their stdout with LF, so
    the wrapper's report token can follow an arbitrary prefix. Preserve that
    prefix and each token's position; only the wrapper's final LF is a record
    boundary. Never strip terminal escapes or merge multiple report tokens.
    Malformed, duplicate and out-of-group observations remain in their original
    positions. An identity mismatch is not assigned to another ordinal.
    """
    text = data.decode('utf-8', errors='replace')
    start = f'#### OS COMP TEST GROUP START busybox-{libc} ####'
    end = f'#### OS COMP TEST GROUP END busybox-{libc} ####'
    trailer = re.compile(r'^linux-suite: ' + libc + r' exit=(-?\d+)$')
    state = 'before'
    starts = ends = 0
    semantics = []
    semantic_marker = f'linux-suite: {libc} semantics false=1 append=pass background=pass reap=pass'
    records, exits, errors = [], [], []
    end_line = None
    for number, rawline in enumerate(text.split('\n'), 1):
        # Accept serial CRLF while retaining the original physical line.
        line = rawline[:-1] if rawline.endswith('\r') else rawline
        if line == start:
            starts += 1
            if state != 'before':
                errors.append(f'line {number}: duplicate or misplaced group start')
            state = 'inside'
        elif line == end:
            ends += 1
            if state != 'inside':
                errors.append(f'line {number}: misplaced group end')
            state = 'after'
            end_line = number
        elif '#### OS COMP TEST GROUP ' in line:
            errors.append(f'line {number}: unexpected or malformed group marker')
        tokens = list(CASE_TOKEN.finditer(line))
        for index, token in enumerate(tokens):
            last = index == len(tokens) - 1
            boundary = len(line) if last else tokens[index + 1].start()
            raw_record = line[token.start():boundary]
            match = CASE.fullmatch(raw_record)
            records.append(dict(command=match[1] if match else None,
                                wrapper_status=match[2] if match else None,
                                line=number, column=token.start() + 1,
                                prefix=line[:token.start()], rawline=rawline,
                                raw_record=raw_record,
                                well_formed=bool(match) and last,
                                inside_group=state == 'inside'))
            location = f'line {number}, column {token.start() + 1}'
            if not match:
                errors.append(f'{location}: malformed testcase record')
            if not last:
                errors.append(f'{location}: another testcase token before record line end')
            if state != 'inside':
                errors.append(f'{location}: testcase outside group')
        match = trailer.fullmatch(line)
        if line == semantic_marker:
            semantics.append(number)
            if state != 'after': errors.append(f'line {number}: semantics before complete group')
        elif match:
            exits.append(dict(code=int(match[1]), line=number))
        elif 'linux-suite: ' in line:
            errors.append(f'line {number}: launcher failure or unexpected trailer: {line}')
        if FAULT.search(line):
            errors.append(f'line {number}: guest fault: {line}')
    if len(semantics) > 1 or (require_semantics and len(semantics) != 1):
        errors.append(f'expected one supplemental semantics record, got {len(semantics)}')
    if starts != 1 or ends != 1:
        errors.append(f'expected one complete group, got start={starts}, end={ends}')
    if len(exits) != 1:
        errors.append(f'expected one launcher exit record, got {len(exits)}')
    elif end_line is None or exits[0]['line'] <= end_line:
        errors.append('launcher exited before the complete group ended')
    if len(exits) == 1 and exits[0]['code'] != 0:
        errors.append(f'launcher reported shell exit {exits[0]["code"]}')
    semantic_pass = (len(semantics) == 1 and end_line is not None and
                     len(exits) == 1 and end_line < semantics[0] < exits[0]['line'])
    if semantics and not semantic_pass:
        errors.append('supplemental semantics must be between group end and shell exit')

    expected = manifest['commands']
    if len(records) != len(expected):
        errors.append(f'expected {len(expected)} testcase records, got {len(records)}')
    results = []
    for index, row in enumerate(expected):
        result = dict(profile=profile, libc=libc,
                      manifest_sha256=manifest['files']['busybox_cmd.txt']['sha256'],
                      **row, raw_exit=None, raw_exit_status='unknown',
                      semantic_status='not-checked', wrapper_status=None,
                      observed=None, status='missing')
        if index < len(records):
            observed = records[index]
            result['observed'] = observed
            if not observed['well_formed']:
                result['status'] = 'malformed'
            elif observed['command'] != row['expected_echo'] or not observed['inside_group']:
                result['status'] = 'identity-mismatch'
                errors.append(f'ordinal {row["ordinal"]}: unexpected testcase identity/location')
            else:
                result['wrapper_status'] = observed['wrapper_status']
                result['status'] = 'wrapper-' + observed['wrapper_status']
                if observed['wrapper_status'] != 'success':
                    errors.append(f'ordinal {row["ordinal"]}: wrapper reported fail')
        results.append(result)
    return dict(profile=profile, libc=libc, status='failed' if errors else 'wrapper-passed',
                validation_scope='ordered-script-records-and-wrapper-status',
                shell_exit=exits[0]['code'] if len(exits) == 1 else None,
                supplemental_semantics='passed' if semantic_pass else 'not-run',
                reference_scoring='not-run',
                errors=errors, commands=results, observed_records=records,
                unimplemented_syscalls=sorted(set(int(n) for n in re.findall(
                    r'linux syscall (\d+) not implemented', text))))


def run_group(profile, disk, out, libc, manifest, timeout):
    out.mkdir(parents=True, exist_ok=True)
    invocation = 'linux_suite ' + libc
    qemu = command(profile, 1, disk=str(disk))
    write_json(out / 'command.json', dict(qemu=qemu, invocation=invocation,
                                         timeout_seconds=timeout))
    guest = None
    offset = 0
    problem = None
    output = b''
    try:
        guest = Guest(qemu, out / 'guest.log')
        guest.expect(b'$ ')
        offset = len(guest.data)
        guest.send(invocation)
        guest.expect(f'linux-suite: {libc} exit='.encode(), timeout)
        guest.expect(b'\n', 5)
        guest.expect(b'$ ', 10)
    except Exception as error:
        problem = str(error)[-2000:]
    finally:
        if guest is not None:
            output = bytes(guest.data[offset:])
            try:
                guest.close()  # Discard the VM, including all guest descendants.
            except Exception as error:
                problem = (problem or '') + '\nguest cleanup: ' + str(error)
    (out / 'suite.log').write_bytes(output)
    result = parse_transcript(output, profile, libc, manifest, require_semantics=True)
    result['guest_cleanup'] = ('entire VM termination attempted; private disk snapshot'
                               if guest is not None else 'VM was not started')
    if problem:
        result['status'] = 'failed'
        result['runner_error'] = problem
        result['errors'].append('guest transport/timeout failure: ' + problem)
    write_json(out / 'results.json', result)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--profile', choices=tuple(MACHINES), required=True)
    parser.add_argument('--disk', type=Path, required=True)
    parser.add_argument('--logs', type=Path, required=True)
    parser.add_argument('--timeout', type=float, default=180)
    parser.add_argument('--libc', choices=('both',) + LIBCS, default='both')
    parser.add_argument('--extract-only', action='store_true')
    args = parser.parse_args()
    if not 0 < args.timeout <= 3600:
        parser.error('timeout must be positive and at most 3600 seconds')
    args.logs = args.logs.resolve()
    args.logs.mkdir(parents=True, exist_ok=True)
    os.chdir(ROOT)
    libcs = LIBCS if args.libc == 'both' else (args.libc,)
    try:
        args.disk = args.disk.resolve(strict=True)
        inputs = extract_inputs(args.profile, args.disk, args.logs / 'inputs', libcs)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        result = dict(status='environment-error', error=str(error), groups_run=0)
        write_json(args.logs / 'summary.json', result)
        print(json.dumps(result), flush=True)
        return 2
    if args.extract_only:
        write_json(args.logs / 'summary.json', dict(status='inputs-extracted', groups_run=0))
        return 0
    groups = []
    for libc in libcs:
        result = run_group(args.profile, args.disk, args.logs / libc,
                           libc, inputs[libc], args.timeout)
        groups.append(result)
        write_json(args.logs / 'results.json', groups)
        print(f'{args.profile} {libc}: {result["status"]}; '
              f'{len(result["observed_records"])}/{len(result["commands"])} records; '
              f'shell exit={result["shell_exit"]}', flush=True)
    failed = any(group['status'] != 'wrapper-passed' for group in groups)
    summary = dict(status='failed' if failed else 'wrapper-passed',
                   groups_run=len(groups), libcs=list(libcs), cpus=1, jobs=1,
                   isolation='fresh VM and writable disk snapshot per libc',
                   supplemental_semantics=('passed' if all(g['supplemental_semantics']=='passed' for g in groups)
                                                  else 'not-run'), reference_scoring='not-run')
    write_json(args.logs / 'summary.json', summary)
    return int(failed)


if __name__ == '__main__':
    raise SystemExit(main())
