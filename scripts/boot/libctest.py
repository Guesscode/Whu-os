#!/usr/bin/env python3
"""Run selected invocations or the complete original libctest script.

The fixed runner returns 1 even after Pass!. Keep that protocol, setup errors,
body judgement and host transport status separate. Default mode selects five
invocations; --full runs static107/dynamic110. This is not an official scorer.
The default optional launcher prepares dynamic resources;
--baseline retains basic_prep's original empty environment. A common runner
blocker leaves the other cases not-run.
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
ALIASES = {'riscv-qemu': '/lib/ld-musl-riscv64-sf.so.1',
           'loongarch-qemu': '/lib64/ld-musl-loongarch-lp64d.so.1'}


def launch_environment(libc, mode):
    return 'LD_LIBRARY_PATH=/glibc/lib' if (libc, mode) == ('glibc', 'dynamic') else 'empty'


def launcher_protocol(records, profile, libc, mode, case, starts, ends, parents):
    """Validate the complete identity-bound launcher lifecycle, without editing raw output."""
    identity = re.escape(f'{libc} {mode} {case}')
    prefix = r'linux-libctest: '
    patterns = {
        'begin': re.compile(prefix + 'begin ' + identity + r' env=(\S+) alias=(\S+)'),
        'prepare': re.compile(prefix + 'prepare ' + identity +
            r' status=(ok|failed) dir=(new|borrowed|none) dir_dev=(\d+) dir_ino=(\d+) dir_type=(\d+)'
            r' link=(new|borrowed|none) link_dev=(\d+) link_ino=(\d+) link_type=(\d+) target=(\S+)'
            r' tmp=(new|borrowed|none) tmp_dev=(\d+) tmp_ino=(\d+) tmp_type=(\d+)'),
        'lifetime': re.compile(prefix + 'lifetime ' + identity + r' writer=(-?\d+) cloexec=(-?\d+)'),
        'runner': re.compile(prefix + 'runner ' + identity + r' raw=(-?\d+) exit=(\d+)'),
        'cleanup': re.compile(prefix + 'cleanup ' + identity + r' status=(ok|failed|deferred)'
                              r' children=(closed|not-started|deferred)'),
        'end': re.compile(prefix + 'end ' + identity + r' status=([01])'),
        'error': re.compile(prefix + 'error ' + identity + r' stage=([a-z-]+) rc=(-?\d+)'),
    }
    stages, protocol, setup = {}, [], []
    for record in records:
        for stage, pattern in patterns.items():
            match = pattern.fullmatch(record['text'])
            if match:
                stages.setdefault(stage, []).append((record['line'], match.groups()))
                if not record['complete']:
                    protocol.append(f'line {record["line"]}: incomplete launcher record')
                if stage == 'error':
                    setup.append(record)
                    protocol.append(f'line {record["line"]}: launcher error reported')
                break
        else:
            protocol.append(f'line {record["line"]}: foreign or malformed launcher record')
    required = ('begin', 'prepare', 'lifetime', 'runner', 'cleanup', 'end')
    for stage in required:
        if len(stages.get(stage, [])) != 1:
            protocol.append(f'expected one launcher {stage}, got {len(stages.get(stage, []))}')
    single = {name: rows[0] for name, rows in stages.items() if len(rows) == 1}
    alias = ALIASES[profile] if (libc, mode) == ('musl', 'dynamic') else 'none'
    if 'begin' in single and single['begin'][1] != (launch_environment(libc, mode), alias):
        protocol.append('launcher environment or interpreter alias differs from selected contract')
    if 'prepare' in single:
        values = single['prepare'][1]
        status, directory, dev, ino, kind, link, ldev, lino, lkind, target, temporary, tdev, tino, tkind = values
        if status != 'ok':
            protocol.append('launcher preparation failed')
        if alias == 'none':
            if values[:10] != ('ok', 'none', '0', '0', '0', 'none', '0', '0', '0', 'none'):
                protocol.append('unexpected objects in alias-free launch')
        elif (directory not in ('new', 'borrowed') or link not in ('new', 'borrowed') or
              int(ino) <= 0 or int(lino) <= 0 or kind != '16384' or lkind != '40960' or
              target != '/musl/lib/libc.so' or (directory == 'new' and link == 'borrowed')):
            protocol.append('invalid launcher object ownership, identity, type or target')
        if temporary not in ('new', 'borrowed') or int(tino) <= 0 or tkind != '16384':
            protocol.append('temporary directory ownership, identity or type invalid')
    if 'lifetime' in single:
        writer, cloexec = map(int, single['lifetime'][1])
        if not 3 <= writer <= 0x7fffffff or cloexec != 0:
            protocol.append('inherited lifetime writer fd or non-CLOEXEC state invalid')
    runner_exit = raw_status = None
    if 'runner' in single:
        raw_status, runner_exit = map(int, single['runner'][1])
        decoded = (255 if raw_status < 0 else 128 + (raw_status & 127) if raw_status & 127
                   else (raw_status >> 8) & 255)
        if raw_status < -1 or raw_status > 65535 or runner_exit != decoded:
            protocol.append('launcher runner raw status and decoded exit contradict')
        if (raw_status, runner_exit) != (256, 1):
            protocol.append('fixed original runner must have raw=256 exit=1')
    if 'cleanup' in single and single['cleanup'][1] != ('ok', 'closed'):
        protocol.append('launcher cleanup or inherited lifetime-pipe EOF not established')
    if 'end' in single and single['end'][1] != ('0',):
        protocol.append('launcher reported failure')
    if all(name in single for name in required) and len(starts) == len(ends) == len(parents) == 1:
        order = [single['begin'][0], single['prepare'][0], single['lifetime'][0], starts[0], ends[0],
                 single['runner'][0], single['cleanup'][0], single['end'][0], parents[0]['line']]
        if order != sorted(set(order)):
            protocol.append('launcher/original runner/native parent records are out of order')
    return dict(protocol=protocol, setup=setup, runner_exit=runner_exit, raw_status=raw_status)


def digest(path):
    value = hashlib.sha256()
    with Path(path).open('rb') as stream:
        for block in iter(lambda: stream.read(8 * 1024 * 1024), b''):
            value.update(block)
    return value.hexdigest()


def manifest_rows(data, mode, *, full=False):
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
        if full or name in CASES:
            rows.append(dict(ordinal=ordinal, case=name, raw_command=line,
                             entry=f'entry-{mode}.exe'))
    if not full and tuple(row['case'] for row in rows) != CASES:
        raise ValueError('missing, repeated or reordered selected original invocation')
    if len(set(names)) != len(names):
        raise ValueError('duplicate original case identity')
    return rows


def extract_inputs(profile, disk, out, libcs, *, full=False):
    inputs = {}
    for libc in libcs:
        target = out / libc
        target.mkdir(parents=True, exist_ok=True)
        files, contents = {}, {}
        names = ('libctest_testcode.sh', 'run-static.sh', 'run-dynamic.sh',
                 'runtest.exe', 'entry-static.exe', 'entry-dynamic.exe') + (('busybox',) if full else ())
        for name in names:
            path = f'/{libc}/{name}'
            data = image_cat(disk, path, target / (name + '.debugfs.log'))
            (target / name).write_bytes(data)
            row = dict(path=path, sha256=hashlib.sha256(data).hexdigest(), size=len(data))
            if name.endswith('.exe') or name == 'busybox':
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
        commands = {mode: manifest_rows(contents[f'run-{mode}.sh'], mode, full=full) for mode in MODES}
        if full:
            if {mode: len(rows) for mode, rows in commands.items()} != {'static': 107, 'dynamic': 110}:
                raise ValueError('full original libctest inventory is not static107/dynamic110')
            expected_script = (f'\n./busybox echo "#### OS COMP TEST GROUP START libctest-{libc} ####"\n'
                               './run-static.sh\n./run-dynamic.sh\n'
                               f'./busybox echo "#### OS COMP TEST GROUP END libctest-{libc} ####"\n\n').encode()
            if contents['libctest_testcode.sh'] != expected_script:
                raise ValueError('original libctest group script differs from verified protocol')
        inputs[libc] = dict(files=files, commands=commands)
        write_json(target / 'manifest.json', inputs[libc])
    write_json(out / 'manifest.json', inputs)
    return inputs


def parse_transcript(data, profile, libc, mode, row, *, launcher=False, parent_required=True):
    """Require a unique complete original START/END and native exit record.

    Do not strip arbitrary prefixes, whitespace, isolated CR, foreign records or
    malformed marker lines. QEMU's CRLF is accepted; raw text remains available.
    """
    case, entry = row['case'], f'entry-{mode}.exe'
    start = f'========== START {entry} {case} =========='
    end = f'========== END {entry} {case} =========='
    parent_path = '/linux_libctest' if launcher else '/basic_prep'
    parent_pattern = re.compile(r'linux-run: ' + re.escape(parent_path) + r' exit=(-?\d+)')
    failure_pattern = re.compile(r'FAIL ' + re.escape(case) + r' \[(.+)\]')
    state, starts, ends = 'before', [], []
    passes, failures, parents, protocol, setup, body_errors, faults, calls = [], [], [], [], [], [], [], []
    fragments, launch_records = [], []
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
        if 'linux-libctest' in line:
            launch_records.append(dict(line=number, text=line, rawline=raw, complete=complete))
            if not launcher:
                protocol.append(f'line {number}: unexpected optional launcher record in baseline')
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
    if not parent_required and parents:
        protocol.append('unexpected per-case native parent inside original suite script')
    elif parent_required and len(parents) != 1:
        protocol.append(f'expected one native exit, got {len(parents)}')
    elif parent_required and parents[0]['code'] != (0 if launcher else 1):
        protocol.append(f'native parent expected exit={0 if launcher else 1}, got {parents[0]["code"]}')
    runner_exit = parents[0]['code'] if len(parents) == 1 and not launcher else None
    raw_status = None
    if launcher:
        launch = launcher_protocol(launch_records, profile, libc, mode, case, starts, ends, parents)
        protocol.extend(launch['protocol'])
        setup.extend(launch['setup'])
        runner_exit, raw_status = launch['runner_exit'], launch['raw_status']
    elif parent_required and len(parents) == 1 and parents[0]['code'] != 1:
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
                runner_exit=runner_exit, runner_raw_status=raw_status,
                launcher_exit=parents[0]['code'] if launcher and len(parents) == 1 else None,
                launch_mode='launcher' if launcher else 'baseline', launcher_records=launch_records,
                body_raw_exit=None, body_raw_exit_status='not-directly-collected',
                unimplemented_syscalls=sorted(set(calls)), common_blocker=blocker,
                reference_scoring='not-run')


def parse_suite_transcript(data, profile, libc, manifest, *, require_native=False):
    """Judge every original script invocation without inventing per-case exits.

    The shell returns zero even when individual original runtest invocations
    return one or print FAIL. Preserve those layers and every partial case.
    """
    expected = [(mode, row['case']) for mode in MODES for row in manifest['commands'][mode]]
    if len(set(expected)) != len(expected):
        raise ValueError('duplicate full-suite manifest identity')
    errors, seen, completed, records, groups, native = [], [], {}, {}, [], []
    active = None
    offset = 0
    group_start = f'#### OS COMP TEST GROUP START libctest-{libc} ####'
    group_end = f'#### OS COMP TEST GROUP END libctest-{libc} ####'
    phase = 'before'
    for number, raw in enumerate(data.splitlines(keepends=True), 1):
        complete = raw.endswith(b'\n')
        physical = raw[:-1] if complete else raw
        if complete and physical.endswith(b'\r'):
            physical = physical[:-1]
        line = physical.decode('utf-8', errors='replace')
        if any(token in line for token in ('\r', '\0', '\ufffd')):
            # Programs can emit arbitrary bytes in their error diagnostics
            # (socket.c prints an unfilled zero byte with %c). Preserve them
            # and reject that case under the strict body parser. Only actual
            # protocol/control corruption or bytes outside a case invalidate
            # the enclosing harness; no byte is stripped or repaired.
            control = ('#### OS COMP TEST GROUP', '========== START', '========== END',
                       'linux-libctest', 'linux-run:', 'Pass!', 'FAIL',
                       'START entry-', 'END entry-')
            if active is None or any(token in line for token in control):
                errors.append(f'line {number}: invalid control or undecodable byte')
        start = re.fullmatch(r'========== START entry-(static|dynamic)\.exe ([a-zA-Z0-9_]+) ==========', line)
        end = re.fullmatch(r'========== END entry-(static|dynamic)\.exe ([a-zA-Z0-9_]+) ==========', line)
        if line == group_start:
            groups.append(('START', number))
            if phase != 'before' or active or not complete:
                errors.append(f'line {number}: misplaced group START')
            phase = 'inside'
        elif line == group_end:
            groups.append(('END', number))
            if phase != 'inside' or active or not complete:
                errors.append(f'line {number}: misplaced group END')
            phase = 'after'
        elif '#### OS COMP TEST GROUP' in line:
            errors.append(f'line {number}: malformed, duplicate or foreign group marker')
        if start:
            key = start.groups()
            seen.append(key)
            if phase != 'inside' or active or key not in expected or key in completed or not complete:
                errors.append(f'line {number}: misplaced, duplicate or foreign case START')
            if active is None:
                active = (key, offset, number)
        elif end:
            key = end.groups()
            if active is None or active[0] != key or not complete:
                errors.append(f'line {number}: unmatched case END')
            else:
                if key in completed:
                    errors.append(f'line {number}: duplicate complete case')
                else:
                    completed[key] = (active[1], offset + len(raw))
                active = None
        elif ('========== START' in line or '========== END' in line or
              re.search(r'\b(?:START|END) entry-(?:static|dynamic)\.exe', line)):
            errors.append(f'line {number}: malformed or prefixed case marker')
        if ('Pass!' in line or 'FAIL' in line) and active is None:
            errors.append(f'line {number}: judgement outside an active case')
        if 'linux-libctest' in line:
            if active or phase == 'inside' or not complete:
                errors.append(f'line {number}: misplaced launcher record')
            match = re.fullmatch(r'linux-libctest: ([a-z-]+) ' + re.escape(libc) + r' suite all (.+)', line)
            if not match:
                errors.append(f'line {number}: malformed or foreign launcher record')
            else:
                records.setdefault(match[1], []).append((number, match[2]))
        if 'linux-run:' in line:
            match = re.fullmatch(r'linux-run: /linux_libctest exit=(-?\d+)', line)
            if match is None or phase != 'after' or active or not complete:
                errors.append(f'line {number}: malformed, foreign or misplaced native exit')
            else:
                native.append((number, int(match[1])))
        if active is None and (SOURCE_HINT.search(line) or SETUP_DIAGNOSTIC.search(line) or FAULT.search(line)):
            errors.append(f'line {number}: diagnostic outside an original case: {line}')
        offset += len(raw)
    if groups and [edge for edge, _ in groups] != ['START', 'END']:
        errors.append('group markers are not unique and ordered')
    if len(groups) != 2:
        errors.append('missing complete original group markers')
    if seen != expected:
        errors.append('original case coverage/order differs from complete manifest')
    if active:
        errors.append('last original case has no END')
    required = ('suite-begin', 'prepare', 'suite-interpreter', 'suite-shell',
                'suite-lifecycle', 'suite-cleanup', 'suite-end')
    if set(records) != set(required):
        errors.append('missing or unexpected full-suite launcher stages')
    single = {}
    for stage in required:
        values = records.get(stage, [])
        if len(values) != 1:
            errors.append(f'expected one {stage} launcher record')
        else:
            single[stage] = values[0]
    expected_begin = (f'script=libctest_testcode.sh path=/{libc}/bin:/{libc} '
                      f'library_path=/{libc}/lib alias={ALIASES[profile] if libc == "musl" else "none"} '
                      f'dispatcher=/{libc}/busybox applet=ash')
    required_payload = {'suite-begin': expected_begin, 'suite-shell': 'raw=0 exit=0',
                        'suite-lifecycle': 'status=closed', 'suite-cleanup': 'status=ok',
                        'suite-end': 'status=0'}
    for stage, payload in required_payload.items():
        if stage in single and single[stage][1] != payload:
            errors.append(f'{stage}: original shell/lifecycle/resources did not complete successfully')
    if 'prepare' in single:
        prepare = re.fullmatch(
            r'status=ok dir=(new|borrowed|none) dir_dev=(\d+) dir_ino=(\d+) dir_type=(\d+)'
            r' link=(new|borrowed|none) link_dev=(\d+) link_ino=(\d+) link_type=(\d+) target=(\S+)'
            r' tmp=(new|borrowed) tmp_dev=(\d+) tmp_ino=(\d+) tmp_type=(\d+)', single['prepare'][1])
        if prepare is None:
            errors.append('invalid full-suite preparation identity')
        else:
            values = prepare.groups()
            if (int(values[12]) != 0o40000 or not int(values[11]) or
                    (values[0] == 'new' and values[4] != 'new') or
                    (libc == 'musl' and (values[0] == 'none' or values[4] == 'none' or
                     int(values[3]) != 0o40000 or int(values[7]) != 0o120000 or
                     not int(values[2]) or not int(values[6]) or values[8] != '/musl/lib/libc.so')) or
                    (libc == 'glibc' and values[:9] != ('none', '0', '0', '0', 'none', '0', '0', '0', 'none'))):
                errors.append('incorrect prepared object type/identity/target')
    if 'suite-interpreter' in single:
        interpreter = re.fullmatch(
            r'status=ok path=/bin/sh target=/' + re.escape(libc) + r'/busybox'
            r' dir=(new|borrowed) dir_dev=(\d+) dir_ino=(\d+) dir_type=16384'
            r' link=(new|borrowed) link_dev=(\d+) link_ino=(\d+) link_type=40960',
            single['suite-interpreter'][1])
        if (interpreter is None or not int(interpreter[3]) or not int(interpreter[6]) or
                (interpreter[1] == 'new' and interpreter[4] != 'new')):
            errors.append('full-suite shell interpreter identity/target not established')
    if all(stage in single for stage in required) and len(groups) == 2:
        order = [single['suite-begin'][0], single['prepare'][0], single['suite-interpreter'][0],
                 groups[0][1], groups[1][1],
                 single['suite-shell'][0], single['suite-lifecycle'][0],
                 single['suite-cleanup'][0], single['suite-end'][0]]
        if order != sorted(set(order)):
            errors.append('suite launcher/group records are out of order')
    if require_native:
        if len(native) != 1 or native[0][1] != 0:
            errors.append('full-suite native parent exit missing, duplicate or nonzero')
        elif 'suite-end' in single and native[0][0] <= single['suite-end'][0]:
            errors.append('native parent exit precedes suite-end')
    elif native:
        errors.append('unexpected native diagnostic in platform suite body')
    rows = []
    for mode in MODES:
        for row in manifest['commands'][mode]:
            key = (mode, row['case'])
            if key in completed:
                left, right = completed[key]
                result = parse_transcript(data[left:right], profile, libc, mode, row, parent_required=False)
                result.update(raw_span=[left, right], native_exit_collection='not-collected-in-original-script',
                              launch_mode='full-original-script')
            elif active and active[0] == key:
                result = parse_transcript(data[active[1]:], profile, libc, mode, row, parent_required=False)
                result.update(status='incomplete', raw_span=[active[1], len(data)])
            else:
                result = not_run(profile, libc, mode, row, 'missing original invocation body')
            rows.append(result)
    return dict(profile=profile, libc=libc, rows=rows, errors=errors,
                status='passed' if not errors and all(row['status'] == 'passed' for row in rows) else 'not-passed',
                harness_status='passed' if not errors else 'failed',
                functional_status='passed' if all(row['status'] == 'passed' for row in rows) else 'not-passed',
                case_status_counts={status: sum(row['status'] == status for row in rows)
                                    for status in sorted({row['status'] for row in rows})},
                shell_exit=0 if single.get('suite-shell', (None, None))[1] == 'raw=0 exit=0' else None,
                launcher_exit=native[0][1] if len(native) == 1 else None,
                source='complete original libctest_testcode.sh, static then dynamic',
                reference_scoring='not-run')


def not_run(profile, libc, mode, row, reason):
    return dict(profile=profile, libc=libc, mode=mode, **row, status='not-run',
                body_status='not-run', setup_status='not-run', runner_exit=None, launcher_exit=None,
                body_raw_exit=None, reason=reason)


def run_group(profile, disk, out, libc, mode, manifest, timeout, *, baseline=False):
    out.mkdir(parents=True, exist_ok=True)
    qemu = command(profile, 1, disk=str(disk))
    config = dict(line.split('=', 1) for line in
                  (ROOT / 'build' / profile / 'run.conf').read_text().splitlines())
    native = ROOT / config['FS_IMAGE']
    before = digest(native)
    write_json(out / 'command.json', dict(qemu=qemu, cwd=f'/{libc}',
               launch_mode='baseline' if baseline else 'launcher',
               environment='empty' if baseline else launch_environment(libc, mode),
               interpreter_alias=ALIASES[profile] if not baseline and (libc, mode) == ('musl', 'dynamic') else None,
               inherited_lifetime_writer=not baseline,
               temporary_directory=None if baseline else '/tmp (identity/ownership checked)',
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
            invocation = (f'linux_run /basic_prep /{libc}/runtest.exe -w {row["entry"]} {row["case"]}'
                          if baseline else f'linux_run /linux_libctest {libc} {mode} {row["case"]}')
            offset, started, error = len(guest.data), time.monotonic(), None
            try:
                guest.send(invocation)
                guest.expect(b'linux-run: /basic_prep exit=' if baseline else
                             b'linux-run: /linux_libctest exit=', timeout)
                guest.expect(b'\n', 5)
                guest.expect(b'$ ', 10)
            except Exception as failure:
                error = str(failure)[-2000:]
            raw = bytes(guest.data[offset:])
            (out / (row['case'] + '.log')).write_bytes(raw)
            result = parse_transcript(raw, profile, libc, mode, row, launcher=not baseline)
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
                  f'runner={result["runner_exit"]}; launcher={result["launcher_exit"]}', flush=True)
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


def run_full_suite(profile, disk, out, libc, manifest, timeout):
    """One original complete script in one disposable VM per libc."""
    out.mkdir(parents=True, exist_ok=True)
    qemu = command(profile, 1, disk=str(disk))
    config = dict(line.split('=', 1) for line in
                  (ROOT / 'build' / profile / 'run.conf').read_text().splitlines())
    native = ROOT / config['FS_IMAGE']
    before = digest(native)
    invocation = f'linux_run /linux_libctest {libc} suite'
    write_json(out / 'command.json', dict(qemu=qemu, invocation=invocation,
               cwd=f'/{libc}', original_script='libctest_testcode.sh',
               host_timeout_seconds=timeout, original_case_timeout_seconds=5,
               lifecycle='private single-workload VM; before/after proc snapshot; no inherited-fd assumption'))
    guest, problem, raw = None, None, b''
    started = time.monotonic()
    try:
        guest = Guest(qemu, out / 'guest.log')
        guest.expect(b'$ ', 45)
        offset = len(guest.data)
        guest.send(invocation)
        try:
            guest.expect(b'linux-run: /linux_libctest exit=', timeout)
            guest.expect(b'\n', 5)
            guest.expect(b'$ ', 10)
        except Exception as failure:
            problem = str(failure)[-2000:]
        raw = bytes(guest.data[offset:])
    except Exception as failure:
        problem = str(failure)[-2000:]
    finally:
        if guest is not None:
            try:
                guest.close()
            except Exception as failure:
                problem = (problem or '') + '\ncleanup: ' + str(failure)
    (out / 'suite.raw.log').write_bytes(raw)
    result = parse_suite_transcript(raw, profile, libc, manifest, require_native=True)
    for row in result['rows']:
        row['input_sha256'] = {name: info['sha256'] for name, info in manifest['files'].items()}
        if 'raw_span' in row:
            left, right = row['raw_span']
            case_out = out / row['mode']
            case_out.mkdir(exist_ok=True)
            path = case_out / (row['case'] + '.log')
            path.write_bytes(raw[left:right])
            row.update(log=str(path.relative_to(out)), log_sha256=digest(path))
    unchanged = digest(native) == before
    result.update(transport_error=problem, elapsed_seconds=time.monotonic()-started,
                  native_source_sha256=before, native_source_unchanged=unchanged,
                  isolation='fresh VM and native snapshot per libc; entire VM terminated',
                  raw_log='suite.raw.log', raw_sha256=hashlib.sha256(raw).hexdigest())
    if problem or not unchanged:
        result['status'] = 'not-passed'
        result['harness_status'] = 'failed'
    write_json(out / 'results.json', result)
    print(f'{profile} {libc} full: ' + ', '.join(
        f'{status}={sum(row["status"] == status for row in result["rows"])}'
        for status in ('passed', 'failed', 'setup-blocked', 'incomplete', 'not-run')) +
        f'; lifecycle/protocol-errors={len(result["errors"])}', flush=True)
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
    parser.add_argument('--baseline', action='store_true',
                        help='use original basic_prep empty-env invocation; default uses linux_libctest')
    parser.add_argument('--full', action='store_true',
                        help='run the complete unchanged original script in a fresh VM per libc')
    parser.add_argument('--suite-timeout', default=1800, type=float,
                        help='full-script host limit; original per-case runner limit remains five seconds')
    args = parser.parse_args()
    if not 5 < args.timeout <= 300:
        parser.error('host timeout must be >5 and <=300 seconds; original runner timeout remains 5')
    if args.full and (args.baseline or args.mode != 'both'):
        parser.error('--full runs the original script and requires both modes and the suite launcher')
    if not 5 < args.suite_timeout <= 3600:
        parser.error('suite host limit must be >5 and <=3600 seconds; original case limit remains five')
    args.logs = args.logs.resolve()
    args.logs.mkdir(parents=True, exist_ok=True)
    libcs = LIBCS if args.libc == 'both' else (args.libc,)
    modes = MODES if args.mode == 'both' else (args.mode,)
    os.chdir(ROOT)
    try:
        args.disk = args.disk.resolve(strict=True)
        inputs = extract_inputs(args.profile, args.disk, args.logs / 'inputs', libcs, full=args.full)
    except (OSError, ValueError, UnicodeError, subprocess.SubprocessError) as error:
        write_json(args.logs / 'summary.json', dict(status='environment-error', error=str(error), groups_run=0))
        print(str(error), flush=True)
        return 2
    if args.extract_only:
        write_json(args.logs / 'summary.json', dict(status='inputs-extracted', groups_run=0))
        return 0
    groups = []
    if args.full:
        for libc in libcs:
            groups.append(run_full_suite(args.profile, args.disk, args.logs / libc / 'full',
                                         libc, inputs[libc], args.suite_timeout))
            write_json(args.logs / 'results.json', groups)
    else:
        for mode in modes:
            for libc in libcs:
                groups.append(run_group(args.profile, args.disk, args.logs / libc / mode,
                                        libc, mode, inputs[libc], args.timeout, baseline=args.baseline))
                write_json(args.logs / 'results.json', groups)
    rows = [row for group in groups for row in group['rows']]
    passed = all(group['status'] == 'passed' for group in groups)
    write_json(args.logs / 'summary.json', dict(status='passed' if passed else 'not-passed',
               groups_run=len(groups), selected=len(rows), executed=sum(row['status'] != 'not-run' for row in rows),
               passed=sum(row['status'] == 'passed' for row in rows),
               body_passed=sum(row['body_status'] == 'passed' for row in rows),
               not_run=sum(row['status'] == 'not-run' for row in rows), cpus=1, jobs=1,
               modes=list(modes), libcs=list(libcs), reference_scoring='not-run',
               launch_mode='baseline' if args.baseline else 'launcher',
               scope=('complete original static/dynamic script' if args.full else
                      'five original invocations per combination; not full static107/dynamic110')))
    return int(not passed)


if __name__ == '__main__':
    raise SystemExit(main())
