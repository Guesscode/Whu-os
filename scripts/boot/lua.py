#!/usr/bin/env python3
"""Run unchanged official Lua scripts and validate separate semantic evidence.

Wrapper records do not expose Lua exit codes or prove their top-level return
values. Keep those facts separate from the launcher's independent checks.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess

from busybox import image_cat, write_json, MACHINES
from smoke import Guest, command, ROOT

LIBCS = ('musl', 'glibc')
SCRIPTS = tuple(name + '.lua' for name in
                ('date', 'file_io', 'max_min', 'random', 'remove',
                 'round_num', 'sin30', 'sort', 'strings'))
SEMANTICS = 'date file maxmin random round sin sort strings exit'
FAULT = re.compile(r'panic:|BOOT-FAIL:|usertrap(?:\(\))?:')


def manifest_rows(data, libc):
    text = data.decode('utf-8')
    if not text.endswith('\n') or '\r' in text or '\0' in text:
        raise ValueError('Lua manifest must contain complete LF text lines')
    for edge in ('START', 'END'):
        marker = f'#### OS COMP TEST GROUP {edge} lua-{libc} ####'
        if text.count(marker) != 1:
            raise ValueError('missing or duplicate Lua script group marker')
    rows = []
    for line in text.splitlines():
        if line.startswith('./test.sh'):
            match = re.fullmatch(r'\./test\.sh ([a-z0-9_]+\.lua)', line)
            if not match:
                raise ValueError('unexpected Lua script invocation: ' + line)
            rows.append(dict(ordinal=len(rows) + 1, script=match[1], raw_command=line))
    if tuple(row['script'] for row in rows) != SCRIPTS:
        raise ValueError('Lua manifest differs from the fixed nine-script order')
    return rows


def extract_inputs(profile, disk, out, libcs):
    inputs = {}
    for libc in libcs:
        target = out / libc
        target.mkdir(parents=True, exist_ok=True)
        files, content = {}, {}
        for name in ('lua_testcode.sh', 'test.sh', 'lua', 'busybox') + SCRIPTS:
            path = f'/{libc}/{name}'
            data = image_cat(disk, path, target / (name + '.debugfs.log'))
            files[name] = dict(path=path, sha256=hashlib.sha256(data).hexdigest(),
                               size=len(data))
            if name in ('lua', 'busybox'):
                if len(data) < 64 or data[:6] != b'\x7fELF\x02\x01':
                    raise ValueError(f'{path}: expected ELF64 little-endian')
                machine = struct.unpack_from('<H', data, 18)[0]
                if machine != MACHINES[profile]:
                    raise ValueError(f'{path}: wrong ELF machine {machine}')
                files[name].update(elf_machine=machine,
                                   elf_type=struct.unpack_from('<H', data, 16)[0])
            else:
                (target / name).write_bytes(data)
                content[name] = data
        rows = manifest_rows(content['lua_testcode.sh'], libc)
        for row in rows:
            row['script_sha256'] = files[row['script']]['sha256']
        inputs[libc] = dict(files=files, commands=rows)
        write_json(target / 'manifest.json', inputs[libc])
    write_json(out / 'manifest.json', inputs)
    return inputs


def parse_transcript(data, profile, libc, manifest, require_semantics=False,
                     require_parent_exit=False):
    """Preserve positional records, rejecting partial, duplicate or stray tokens."""
    start = f'#### OS COMP TEST GROUP START lua-{libc} ####'
    end = f'#### OS COMP TEST GROUP END lua-{libc} ####'
    semantic = f'linux-lua: {libc} semantics PASS {SEMANTICS}'
    trailer = re.compile(r'linux-lua: ' + libc + r' exit=(-?\d+)')
    parent = re.compile(r'linux-run: /linux_lua exit=(-?\d+)')
    lines = data.decode('utf-8', errors='replace').split('\n')
    state, starts, ends, end_line = 'before', 0, 0, None
    records, semantic_lines, exits, parent_exits, errors = [], [], [], [], []
    semantic_failed = False
    for number, rawline in enumerate(lines, 1):
        line = rawline[:-1] if rawline.endswith('\r') else rawline
        terminated = number < len(lines)
        if line == start:
            starts += 1
            if state != 'before' or not terminated:
                errors.append(f'line {number}: misplaced or incomplete group start')
            state = 'inside'
        elif line == end:
            ends += 1
            if state != 'inside' or not terminated:
                errors.append(f'line {number}: misplaced or incomplete group end')
            state, end_line = 'after', number
        elif '#### OS COMP TEST GROUP ' in line:
            errors.append(f'line {number}: unexpected group marker')
        tokens = list(re.finditer(r'testcase ', line))
        for index, token in enumerate(tokens):
            last = index == len(tokens) - 1
            boundary = len(line) if last else tokens[index + 1].start()
            raw_record = line[token.start():boundary]
            match = re.fullmatch(r'testcase lua ([a-z0-9_]+\.lua) (success|fail)', raw_record)
            well_formed = bool(match) and last and terminated
            records.append(dict(script=match[1] if match else None,
                                wrapper_status=match[2] if match else None,
                                line=number, column=token.start() + 1,
                                prefix=line[:token.start()], rawline=rawline,
                                raw_record=raw_record, well_formed=well_formed,
                                inside_group=state == 'inside'))
            if not well_formed:
                errors.append(f'line {number}: malformed or multiple testcase records')
            if state != 'inside':
                errors.append(f'line {number}: testcase outside Lua group')
        exit_match, parent_match = trailer.fullmatch(line), parent.fullmatch(line)
        if line == semantic:
            semantic_lines.append(number)
            if state != 'after' or not terminated:
                errors.append(f'line {number}: misplaced or incomplete semantic record')
        elif exit_match:
            exits.append(dict(code=int(exit_match[1]), line=number))
            if not terminated:
                errors.append('incomplete launcher trailer')
        elif 'linux-lua: ' in line:
            semantic_failed |= 'semantics FAIL' in line
            errors.append(f'line {number}: launcher failure or unexpected record: {line}')
        if parent_match:
            parent_exits.append(dict(code=int(parent_match[1]), line=number))
            if not terminated:
                errors.append('incomplete native-parent exit record')
        elif 'linux-run: /linux_lua' in line:
            errors.append(f'line {number}: unexpected native-parent record')
        if FAULT.search(line):
            errors.append(f'line {number}: guest fault: {line}')

    if starts != 1 or ends != 1:
        errors.append(f'expected one complete Lua group, got start={starts}, end={ends}')
    if len(exits) != 1:
        errors.append(f'expected one launcher trailer, got {len(exits)}')
    elif end_line is None or exits[0]['line'] <= end_line:
        errors.append('launcher trailer precedes complete group')
    elif exits[0]['code'] != 0:
        errors.append(f'original Lua shell exited {exits[0]["code"]}')
    if len(semantic_lines) > 1 or (require_semantics and len(semantic_lines) != 1):
        errors.append(f'expected one supplemental PASS, got {len(semantic_lines)}')
    semantic_pass = (len(semantic_lines) == 1 and end_line is not None and
                     len(exits) == 1 and end_line < semantic_lines[0] < exits[0]['line'])
    if semantic_lines and not semantic_pass:
        errors.append('supplemental PASS must follow group END and precede launcher trailer')
    if len(parent_exits) > 1 or (require_parent_exit and len(parent_exits) != 1):
        errors.append(f'expected one native-parent exit, got {len(parent_exits)}')
    if parent_exits and (len(exits) != 1 or parent_exits[0]['line'] <= exits[0]['line']):
        errors.append('native-parent exit precedes launcher completion')
    if parent_exits and parent_exits[0]['code'] != 0:
        errors.append(f'Lua launcher exited {parent_exits[0]["code"]}')
    expected = manifest['commands']
    if len(records) != len(expected):
        errors.append(f'expected {len(expected)} testcase records, got {len(records)}')
    commands = []
    for index, row in enumerate(expected):
        observed = records[index] if index < len(records) else None
        result = dict(**row, manifest_sha256=manifest['files']['lua_testcode.sh']['sha256'],
                      raw_exit=None, raw_exit_status='unknown', semantic_status='not-checked',
                      observed=observed, wrapper_status=None, status='missing')
        if observed:
            if not observed['well_formed']:
                result['status'] = 'malformed'
            elif observed['script'] != row['script'] or not observed['inside_group']:
                result['status'] = 'identity-mismatch'
                errors.append(f'ordinal {row["ordinal"]}: wrong script identity or location')
            else:
                result['wrapper_status'] = observed['wrapper_status']
                result['status'] = 'wrapper-' + observed['wrapper_status']
        if result['status'] != 'wrapper-success':
            errors.append(f'ordinal {row["ordinal"]}: {result["status"]}')
        commands.append(result)
    return dict(profile=profile, libc=libc, status='failed' if errors else 'wrapper-passed',
                errors=errors, commands=commands, observed_records=records,
                shell_exit=exits[0]['code'] if len(exits) == 1 else None,
                launcher_exit=parent_exits[0]['code'] if len(parent_exits) == 1 else None,
                supplemental_semantics=('failed' if semantic_failed else
                                        'passed' if semantic_pass else 'not-run'),
                reference_scoring='not-run')


def scope_errors(data, spans):
    """Check every Lua token against complete launcher bodies in platform logs."""
    errors = []
    for index, (start, end) in enumerate(spans):
        if not 0 <= start <= end <= len(data):
            errors.append('Lua scope: invalid body span')
        if any(max(start, a) < min(end, b) for a, b in spans[:index]):
            errors.append('Lua scope: overlapping bodies')
    for token in re.finditer(rb'testcase lua |linux-lua: ', data):
        owners = sum(start <= token.start() and token.end() <= end for start, end in spans)
        if owners != 1:
            errors.append(f'Lua scope: token at byte {token.start()} belongs to {owners} bodies')
    return errors


def run_group(profile, disk, out, libc, manifest, timeout):
    out.mkdir(parents=True, exist_ok=True)
    qemu = command(profile, 1, disk=str(disk))
    invocation = f'linux_run /linux_lua {libc}'
    write_json(out / 'command.json', dict(qemu=qemu, guest=invocation, cwd=f'/{libc}'))
    config = dict(line.split('=', 1) for line in
                  (ROOT / 'build' / profile / 'run.conf').read_text().splitlines())
    native = ROOT / config['FS_IMAGE']
    before = hashlib.sha256(native.read_bytes()).hexdigest()
    guest, offset, problem, output = None, 0, None, b''
    try:
        guest = Guest(qemu, out / 'guest.log')
        guest.expect(b'$ ')
        offset = len(guest.data)
        guest.send(invocation)
        guest.expect(b'linux-run: /linux_lua exit=', timeout)
        guest.expect(b'\n', 5)
        guest.expect(b'$ ', 10)
    except Exception as error:
        problem = str(error)[-2000:]
    finally:
        if guest is not None:
            output = bytes(guest.data[offset:])
            try:
                guest.close()
            except Exception as error:
                problem = (problem or '') + '\nguest cleanup: ' + str(error)
    (out / 'suite.log').write_bytes(output)
    result = parse_transcript(output, profile, libc, manifest,
                              require_semantics=True, require_parent_exit=True)
    result['native_source_sha256'] = before
    result['native_source_unchanged'] = hashlib.sha256(native.read_bytes()).hexdigest() == before
    result['guest_cleanup'] = 'entire VM terminated; private writable disk snapshot'
    if problem or not result['native_source_unchanged']:
        result['status'] = 'failed'
        result['runner_error'] = problem
        result['errors'].append(problem or 'native source image changed')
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
              f'{len(result["observed_records"])}/9 records; shell={result["shell_exit"]}; '
              f'launcher={result["launcher_exit"]}', flush=True)
    failed = any(group['status'] != 'wrapper-passed' for group in groups)
    write_json(args.logs / 'summary.json', dict(
        status='failed' if failed else 'wrapper-passed', groups_run=len(groups),
        libcs=list(libcs), cpus=1, jobs=1, reference_scoring='not-run',
        isolation='fresh VM and native disk snapshot per libc; no native write-full tests',
        supplemental_semantics=('passed' if all(g['supplemental_semantics'] == 'passed'
                                                  for g in groups) else 'not-passed')))
    return int(failed)


if __name__ == '__main__':
    raise SystemExit(main())
