#!/usr/bin/env python3
"""Exercise exported submission artifacts without injecting guest commands."""
import argparse
import collections
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'scripts'))
sys.path.insert(0, str(ROOT / 'scripts/boot'))
from basic_validate import validate

SCRIPT_SUITES = ('busybox', 'lua', 'libctest', 'libcbench', 'iozone')
NETWORK_SUITES = ('iperf', 'netperf')
LIBCS = ('musl', 'glibc')
LMBENCH_WATCHDOG_TICKS = 36000
CYCLICTEST_WATCHDOG_TICKS = 2250
TICKS_PER_SECOND = 10


def submission_schedule(mode, proc=Path('/proc'), cgroups=Path('/sys/fs/cgroup')):
    """Budget for two 1 GiB guests plus QEMU, input checks and host headroom."""
    schedule = dict(requested=mode, jobs=1)
    if mode == '1':
        return schedule
    try:
        memory = re.search(r'^MemAvailable:\s+(\d+) kB$',
                           (proc / 'meminfo').read_text(), re.M)
        group = next(line[3:] for line in (proc / 'self/cgroup').read_text().splitlines()
                     if line.startswith('0::/'))
        current = cgroups / group.lstrip('/')
        if not memory or not current.is_dir():
            raise ValueError('memory or cgroup data unavailable')
        available = int(memory[1]) * 1024
        cpus = len(os.sched_getaffinity(0))
        for path in (current, *current.parents):
            if (path / 'memory.current').exists():
                usage = int((path / 'memory.current').read_text())
                for name in ('memory.max', 'memory.high'):
                    limit = (path / name).read_text().strip()
                    if limit != 'max':
                        available = min(available, max(0, int(limit) - usage))
            if (path / 'cpu.max').exists():
                quota, period = (path / 'cpu.max').read_text().split()
                if quota != 'max':
                    cpus = min(cpus, int(quota) // int(period))
            if path == cgroups:
                break
    except (OSError, ValueError, StopIteration):
        schedule['reason'] = 'resource information unavailable'
        return schedule
    schedule.update(available_bytes=available, effective_cpus=cpus,
                    minimum_available_bytes=4 * 1024**3)
    if available < schedule['minimum_available_bytes'] or cpus < 2:
        schedule['reason'] = 'insufficient memory or CPU headroom'
    else:
        schedule['jobs'] = 2
    return schedule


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


def suite_scope_errors(data, spans):
    """Require one correctly typed owner for every record in a mixed log.

    Spans are (suite, libc, start, end), covering complete contest bodies.
    Per-suite parsers retain responsibility for record identity and ordering.
    """
    errors, valid = [], []
    for number, (suite, libc, start, end) in enumerate(spans, 1):
        if suite not in (*SCRIPT_SUITES, *NETWORK_SUITES, 'ltp', 'lmbench', 'cyclictest') or libc not in LIBCS:
            errors.append(f'suite scope: unknown body type {number}: {suite}/{libc}')
            continue
        if not 0 <= start <= end <= len(data):
            errors.append(f'suite scope: invalid body span {number}')
            continue
        for previous, _, _, left, right in valid:
            if max(start, left) < min(end, right):
                errors.append(f'suite scope: overlapping bodies {previous} and {number}')
        valid.append((number, suite, libc, start, end))
    for token in re.finditer(rb'testcase |linux-suite: |linux-lua: |linux-libctest: |'
                             rb'linux-libcbench: |b_[a-z0-9_]+ \([^\n]*|  time: [^\n]*|'
                             rb'linux-lmbench: |netbench: |====== (?:iperf|netperf|cyclictest) |'
                             rb'linux-ltp: |linux-cyclictest: |'
                             rb'^====== (?:start|kill) hackbench\b|'
                             rb'linux-iozone: |iozone (?:automatic|throughput|throughtput|test complete\.)|'
                             rb'Command line used: |Children see throughput for|Parent sees throughput for|'
                             rb'Selected test not available on the version\.|'
                             rb'========== (?:START|END) entry-(?:static|dynamic)\.exe |'
                             rb'^Pass!$|^(?:RUN|TIMEOUT|FAIL) LTP CASE [^\n]*|^FAIL ', data, re.M):
        owners = [owner for owner in valid
                  if owner[3] <= token.start() and token.end() <= owner[4]]
        ltp_control = token[0].startswith(b'linux-ltp: ') or b' LTP CASE ' in token[0]
        # LTP case output can contain terms used by other suites.
        if len(owners) == 1 and owners[0][1] == 'ltp' and not ltp_control:
            continue
        line = data.count(b'\n', 0, token.start()) + 1
        tail = data[token.end():]
        libc = None
        if token[0] == b'testcase ':
            identity = re.match(rb'(busybox|lua) ', tail)
            suite = identity[1].decode() if identity else None
        elif token[0] in (b'linux-suite: ', b'linux-lua: '):
            suite = 'busybox' if token[0] == b'linux-suite: ' else 'lua'
            identity = re.match(rb'(musl|glibc) ', tail)
            libc = identity[1].decode() if identity else None
        elif token[0] == b'linux-libcbench: ' or token[0].startswith((b'b_', b'  time: ')):
            suite = 'libcbench'
            identity = True
            if token[0] == b'linux-libcbench: ':
                identity = re.match(rb'[a-z-]+ (musl|glibc) ', tail)
                libc = identity[1].decode() if identity else None
        elif token[0] == b'linux-lmbench: ':
            suite = 'lmbench'
            identity = re.match(rb'(musl|glibc) ', tail)
            libc = identity[1].decode() if identity else None
        elif token[0] == b'netbench: ':
            identity = True
            match = re.match(rb'identity=(iperf|netperf)-submit\b', tail)
            suite = match[1].decode() if match else 'netbench'
        elif token[0].startswith((b'====== start hackbench', b'====== kill hackbench')):
            suite, identity = 'cyclictest', True
        elif token[0] == b'linux-cyclictest: ':
            suite = 'cyclictest'
            identity = re.match(rb'(musl|glibc) ', tail)
            libc = identity[1].decode() if identity else None
        elif ltp_control:
            suite, identity = 'ltp', True
        elif token[0].startswith(b'====== '):
            identity = True
            suite = token[0].split()[1].decode()
        elif (token[0] == b'linux-iozone: ' or token[0].startswith((b'iozone ', b'Command line used:',
              b'Children see throughput for', b'Parent sees throughput for', b'Selected test not available'))):
            suite = 'iozone'
            identity = True
            if token[0] == b'linux-iozone: ':
                identity = re.match(rb'[a-z-]+ (musl|glibc) ', tail)
                libc = identity[1].decode() if identity else None
        else:
            suite = 'libctest'
            identity = True
            if token[0] == b'linux-libctest: ':
                identity = re.match(rb'[a-z-]+ (musl|glibc) suite all ', tail)
                libc = identity[1].decode() if identity else None
        if not identity:
            errors.append(f'suite scope: line {line} has unknown record type')
        if len(owners) != 1:
            errors.append(f'suite scope: line {line} token belongs to {len(owners)} bodies')
        else:
            suites = NETWORK_SUITES if suite == 'netbench' else (suite,)
            if owners[0][1] not in suites or (libc is not None and owners[0][2] != libc):
                errors.append(f'suite scope: line {line} token belongs to the wrong suite/libc')
    return errors


def contest_contract_errors(data, basic_paths, *, lmbench=False, network=False, extra=False):
    """Check the complete platform order and exact successful runner summary."""
    errors = []
    suites = SCRIPT_SUITES
    if network:
        suites += NETWORK_SUITES
    if extra:
        suites += ('ltp',)
    if lmbench:
        suites += ('lmbench',)
    if extra:
        suites += ('cyclictest',)
    group_names = b'|'.join(suite.encode() for suite in ('basic', *suites))
    marker_forms = (
        (rb'#### OS COMP TEST GROUP',
         rb'#### OS COMP TEST GROUP (?:START|END) (?:' + group_names + rb')-(?:musl|glibc) ####\n'),
        (rb'contest: start\b', rb'contest: start \S+\n'),
        (rb'contest: end\b', rb'contest: end \S+ exit=-?\d+\n'),
        (rb'contest: ltp\b', rb'contest: ltp (?:musl|glibc) ticks=[0-9]+\n' if extra else rb'(?!)'),
        (rb'contest: lmbench\b', rb'contest: lmbench (?:musl|glibc) ticks=[0-9]+\n' if lmbench else rb'(?!)'),
    )
    # Inspect every candidate before extracting valid lines. Otherwise an
    # extra prefixed marker or malformed exit could disappear from the order
    # comparison while a different complete body still makes the run pass.
    lines = data.split(b'\n')
    for number, rawline in enumerate(lines, 1):
        line = rawline + b'\n' if number < len(lines) else rawline
        for token, form in marker_forms:
            if re.search(token, line) and not re.fullmatch(form, line):
                errors.append(f'line {number}: malformed or prefixed platform marker')
    expected_groups = [f'#### OS COMP TEST GROUP {edge} {suite}-{libc} ####'.encode()
                       for suite in ('basic', *suites)
                       for libc in LIBCS for edge in ('START', 'END')]
    groups = re.findall(rb'^#### OS COMP TEST GROUP .*? ####$', data, re.M)
    if groups != expected_groups:
        errors.append('missing/out-of-order platform group markers')
    expected = list(basic_paths) + [f'/{libc}/{suite}_testcode.sh'
                                  for suite in suites for libc in LIBCS]
    boundaries = list(re.finditer(rb'^contest: (start|end) (\S+)(?: exit=(-?\d+))?$',
                                 data, re.M))
    observed = [(match[1].decode(), match[2].decode()) for match in boundaries]
    ordered = [(edge, path) for path in expected for edge in ('start', 'end')]
    if observed != ordered or any((match[1] == b'end') != (match[3] is not None)
                                  for match in boundaries):
        errors.append('runner order/coverage differs from official manifest')
    complete = (b'contest: complete basic=64 busybox-groups=2 lua-groups=2 libctest-groups=2 '
                b'libcbench-groups=2 iozone-groups=2')
    if network:
        complete += b' iperf-groups=2 netperf-groups=2'
    if extra:
        from ltp_runtest import GROUP_BUDGET
        complete += b' ltp-groups=2'
        errors.extend(watchdog_timing_errors(data, b'ltp', GROUP_BUDGET * TICKS_PER_SECOND))
    if lmbench:
        complete += b' lmbench-groups=2'
        errors.extend(watchdog_timing_errors(data, b'lmbench', LMBENCH_WATCHDOG_TICKS))
    nonzero = 0
    if extra:
        complete += b' cyclictest-groups=2'
        nonzero = sum(match[3] is not None and int(match[3]) != 0 for match in boundaries)
    complete += f' nonzero={nonzero}'.encode()
    summaries = list(re.finditer(rb'contest: complete[^\n]*', data))
    if (len(summaries) != 1 or summaries[0][0] != complete or
            (summaries[0].start() and data[summaries[0].start() - 1] != 10) or
            summaries[0].end() == len(data) or not boundaries or
            summaries[0].start() <= boundaries[-1].end()):
        errors.append('runner did not complete with the exact group/exit summary')
    if lmbench or network or extra:
        shutdowns = list(re.finditer(rb'submission: runner exit=[^\n]*', data))
        shutdown = f'submission: runner exit={int(bool(nonzero))}; powering off'.encode()
        if (len(shutdowns) != 1 or shutdowns[0][0] != shutdown or
                shutdowns[0].start() == 0 or data[shutdowns[0].start() - 1] != 10 or
                data[shutdowns[0].end():shutdowns[0].end() + 1] != b'\n' or
                len(summaries) != 1 or shutdowns[0].start() <= summaries[0].end()):
            errors.append('missing matching init shutdown after runner summary')
    return errors


def watchdog_timing_errors(data, suite, budget):
    timings = list(re.finditer(rb'^contest: ' + suite + rb' (musl|glibc) ticks=([0-9]+)\n', data, re.M))
    exits = list(re.finditer(rb'^contest: end /(musl|glibc)/' + suite + rb'_testcode\.sh exit=0\n',
                             data, re.M))
    if ([match[1].decode() for match in timings] != list(LIBCS) or len(exits) != len(LIBCS) or
            any(timing[1] != end[1] or timing.start() != end.end() or not 0 < int(timing[2]) <= budget
                for timing, end in zip(timings, exits))):
        return [f'missing, misplaced or invalid {suite.decode()} watchdog timing']
    return []


def parse_suite_body(data, profile, suite, libc, manifest):
    """Parse the workload transcript and check the enclosing launcher exit."""
    from busybox import parse_transcript as parse_busybox
    from lua import parse_transcript as parse_lua
    from libctest import parse_suite_transcript as parse_libctest
    from libcbench_validate import parse_transcript as parse_libcbench
    from iozone_validate import parse_transcript as parse_iozone
    from lmbench_validate import parse_transcript as parse_lmbench
    path = f'/{libc}/{suite}_testcode.sh'
    pattern = (rb'^contest: start ' + re.escape(path.encode()) + rb'\n(.*?)'
               rb'^contest: end ' + re.escape(path.encode()) + rb' exit=(-?\d+)\n')
    matches = list(re.finditer(pattern, data, re.M | re.S))
    body = matches[0][1] if matches else b''
    if suite in NETWORK_SUITES:
        from netbench import parse_run
        body = matches[0][0] if len(matches) == 1 else b''
        result = parse_run(f'{suite}-submit', libc, body, expected_argv=manifest['commands'],
                           launcher_prefix=f'contest: end {path} exit='.encode(), platform=True)
        result['status'] = 'passed'
        if any(row['status'] != 'passed' for row in result['scenarios']):
            result['errors'].append('one or more network scenarios did not pass')
    else:
        parser = {'busybox': parse_busybox, 'lua': parse_lua, 'libctest': parse_libctest,
                  'libcbench': parse_libcbench, 'iozone': parse_iozone, 'lmbench': parse_lmbench}[suite]
        result = (parser(body, profile, libc, manifest, require_semantics=True)
                  if suite in ('busybox', 'lua') else parser(body, profile, libc, manifest))
    result['launcher_exit'] = int(matches[0][2]) if len(matches) == 1 else None
    if len(matches) != 1:
        result['errors'].append(f'expected one complete launcher body, got {len(matches)}')
    if result['launcher_exit'] != 0:
        result['errors'].append('launcher missing or nonzero')
    if result['errors']:
        result['status'] = 'failed'
        if suite in ('libctest', 'libcbench', 'iozone'):
            result['harness_status'] = 'failed'
    spans = [(suite, libc, *match.span(1)) for match in matches]
    return result, body, spans


def extra_launcher_body(data, suite, libc):
    """Retain the original serial body even if a launcher did not complete."""
    path = re.escape(f'/{libc}/{suite}_testcode.sh'.encode())
    starts = list(re.finditer(rb'^contest: start ' + path + rb'\n', data, re.M))
    if len(starts) != 1:
        return b'', [], None
    start = starts[0].end()
    boundary = re.search(rb'^contest: (?:start |end |timeout )|^submission: ', data[start:], re.M)
    end = start + boundary.start() if boundary else len(data)
    exit_record = re.match(rb'contest: end ' + path + rb' exit=(-?\d+)\n', data[end:])
    return data[start:end], [(suite, libc, start, end)], int(exit_record[1]) if exit_record else None


def parse_ltp_body(data, libc, tags):
    body, spans, launcher_exit = extra_launcher_body(data, 'ltp', libc)
    records = iter(re.findall(rb'^((?:RUN|TIMEOUT|FAIL) LTP CASE [^\n]*)$', body, re.M))
    rows, interrupted = [], None
    for tag in tags:
        name = tag.encode()
        if next(records, None) != b'RUN LTP CASE ' + name:
            break
        line = next(records, b'')
        timed_out = line == b'TIMEOUT LTP CASE ' + name
        if timed_out:
            line = next(records, b'')
        status = re.fullmatch(rb'FAIL LTP CASE ' + re.escape(name) + rb' : (\d{1,3})', line)
        if not status or int(status[1]) > 255:
            interrupted = dict(name=tag, exit=None, timed_out=timed_out)
            break
        rows.append(dict(name=tag, exit=int(status[1]), timed_out=timed_out))
    group_start = f'#### OS COMP TEST GROUP START ltp-{libc} ####\n'.encode()
    group_end = f'#### OS COMP TEST GROUP END ltp-{libc} ####\n'.encode()
    # New submission images announce the selection at boot and again in the
    # launcher. Older images start the launcher body directly at the group.
    # BusyBox dmesg prints the same line again during its own suite.
    preamble = data.partition(b'contest: start ')[0]
    announcements = re.findall(rb'^submission: ltp ([^\n]*)$', preamble, re.M)
    prefix = body.partition(group_start)[0]
    identity_ok = not announcements and not prefix
    if len(announcements) == 1:
        fields = announcements[0]
        expected = f'cases={len(tags)} selection='.encode() + rb'[0-9a-f]{64}'
        identity_ok = (re.fullmatch(expected, fields) is not None and
                       prefix == f'linux-ltp: {libc} '.encode() + fields + b'\n')
    complete = (launcher_exit == 0 and len(rows) == len(tags) and next(records, None) is None and
                body.count(group_start) == 1 and body.count(group_end) == 1 and
                identity_ok and body.endswith(group_end))
    result = dict(libc=libc, status='completed-unscored' if complete else 'incomplete',
                  recorded_exits=len(rows), zero_exit=sum(row['exit'] == 0 for row in rows),
                  nonzero_exit=sum(row['exit'] != 0 for row in rows),
                  timeouts=sum(row['timed_out'] for row in rows) + bool(interrupted and interrupted['timed_out']),
                  interrupted=interrupted, launcher_exit=launcher_exit,
                  expected_cases=len(tags), cases=rows, official_score=None)
    return result, body, spans


CYCLICTEST_CASES = ('NO_STRESS_P1', 'NO_STRESS_P8', 'STRESS_P1', 'STRESS_P8')
CYCLICTEST_THREAD = re.compile(
    rb'^T:[ \t]*(\d+)[ \t]+\([ \t]*(\d+)\)[ \t]+P:[ \t]*(\d+)[ \t]+I:[ \t]*(\d+)'
    rb'[ \t]+C:[ \t]*(\d+)[ \t]+Min:[ \t]*(\d+)[ \t]+Act:[ \t]*(\d+)'
    rb'[ \t]+Avg:[ \t]*(\d+)[ \t]+Max:[ \t]*(\d+)[ \t]*$', re.M)
CYCLICTEST_FIELDS = ('thread', 'tid', 'priority', 'interval_us', 'samples',
                     'min_us', 'last_us', 'avg_us', 'max_us')


def cyclictest_case(output, match, count):
    samples = [dict(zip(CYCLICTEST_FIELDS, map(int, row))) for row in CYCLICTEST_THREAD.findall(output)]
    valid = (len(samples) == count and {row['thread'] for row in samples} == set(range(count)) and
             len({row['tid'] for row in samples}) == count and
             all(row['tid'] > 0 and row['priority'] == 99 and row['samples'] > 0 and
                 row['interval_us'] == 1000 + row['thread'] * 500 and
                 row['min_us'] <= row['last_us'] <= row['max_us'] and
                 row['min_us'] <= row['avg_us'] <= row['max_us'] for row in samples))
    return dict(status=match[1].decode() if match else 'missing', valid_rows=valid, rows=samples)


def parse_cyclictest_body(data, libc):
    body, spans, launcher_exit = extra_launcher_body(data, 'cyclictest', libc)
    group_start = f'#### OS COMP TEST GROUP START cyclictest-{libc} ####\n'.encode()
    group_end = f'#### OS COMP TEST GROUP END cyclictest-{libc} ####\n'.encode()
    complete_group = body.count(group_start) == body.count(group_end) == 1
    _, _, enclosed = body.partition(group_start)
    workload, end_marker, after = enclosed.partition(group_end)
    complete_group = complete_group and bool(end_marker)
    if not complete_group:
        workload = enclosed if workload else body
    controls = re.findall(rb'^====== (?:cyclictest |(?:start|kill) hackbench)[^\n]*$', workload, re.M)
    expected, cases = [], {}
    for index, name in enumerate(CYCLICTEST_CASES):
        case = b'====== cyclictest ' + name.encode()
        begin, end = case + b' begin ======', case + b' end: '
        _, _, rest = workload.partition(begin + b'\n')
        output, _, footer = rest.partition(end)
        match = re.match(rb'(success|fail) ======\n', footer)
        cases[name] = cyclictest_case(output, match, 1 if index % 2 == 0 else 8)
        if index == 2:
            expected.append(b'====== start hackbench ======')
        expected.extend((begin, end + (match[1] if match else b'') + b' ======'))
    stop = re.findall(rb'^====== kill hackbench: (success|fail, ignore STRESS result) ======$', workload, re.M)
    if len(stop) == 1:
        expected.append(b'====== kill hackbench: ' + stop[0] + b' ======')
    ordered = len(stop) == 1 and controls == expected
    lifecycle = list(re.finditer(rb'^linux-cyclictest: ' + libc.encode() +
                                rb' shell-raw=(-?\d+) timeout=([01]) script-drained=([01])'
                                rb' recovered=([01]) cleanup=([01])$',
                                after if complete_group else body, re.M))
    # The script signals hackbench without waiting for it. Accept its final
    # timing while the launcher is still waiting for descendants to exit.
    timing_limit = len(workload)
    if complete_group and len(lifecycle) == 1:
        timing_limit += len(end_marker) + lifecycle[0].start()
    hackbench_time = list(re.finditer(rb'^Time:[ \t]+(\d+\.\d+)[ \t]*$', enclosed, re.M))
    sigint = (b'Signal 2 caught' in workload and len(hackbench_time) == 1 and
              hackbench_time[0].end() <= timing_limit and float(hackbench_time[0][1]) > 0)
    fields = ('shell_raw', 'timeout', 'script_drained', 'recovered', 'cleanup')
    cleanup = dict(zip(fields, map(int, lifecycle[0].groups()))) if len(lifecycle) == 1 else {}
    errors = []
    if not complete_group or not ordered:
        errors.append('missing, incomplete or out-of-order cyclictest group')
    if (launcher_exit not in (0, 1) or cleanup.get('cleanup') != 0 or
            body.count(b'linux-cyclictest: ') != 1):
        errors.append('cyclictest launcher lifecycle or p3 cleanup unverified')
    elif launcher_exit or cleanup != dict(shell_raw=0, timeout=0, script_drained=1, recovered=0, cleanup=0):
        errors.append('cyclictest script needed recovery or did not exit cleanly')
    if not sigint or stop != [b'success']:
        errors.append('original hackbench completion after SIGINT unverified')
    for name, row in cases.items():
        if row['status'] != 'success' or not row['valid_rows']:
            errors.append(f'{name}: cyclictest failed or lacked valid samples')
    result = dict(libc=libc, status='failed' if errors else 'passed', errors=errors,
                  launcher_exit=launcher_exit, complete_group=complete_group, order_ok=ordered,
                  cases=cases, hackbench_sigint=sigint, cleanup=cleanup)
    return result, body, spans


def run_guest(cmd, out, budget, lmbench, extra=False):
    # Preserve diagnostics beyond the acceptance window using the selected
    # launcher watchdogs. The acceptance budget remains independent.
    limit = budget
    if lmbench:
        limit += len(LIBCS) * LMBENCH_WATCHDOG_TICKS // TICKS_PER_SECOND
    if extra:
        from ltp_runtest import GROUP_BUDGET
        limit += len(LIBCS) * (GROUP_BUDGET + CYCLICTEST_WATCHDOG_TICKS // TICKS_PER_SECOND)
    report = dict(budget_seconds=budget, observation_limit_seconds=limit)
    errors = []
    with (out / 'guest.log').open('wb') as log, tempfile.TemporaryDirectory(
            prefix='qemu-snapshot-', dir=out.resolve()) as snapshots:
        started = time.monotonic()
        try:
            result = subprocess.run(cmd, stdin=subprocess.DEVNULL, stdout=log,
                                    stderr=subprocess.STDOUT, timeout=limit,
                                    env={**os.environ, 'TMPDIR': snapshots})
            report['qemu_exit'] = result.returncode
            if result.returncode:
                errors.append(f'QEMU exited {result.returncode}')
        except subprocess.TimeoutExpired:
            report['qemu_exit'] = None
            errors.append('QEMU did not shut down before timeout')
        elapsed = time.monotonic() - started
    report.update(wall_seconds=round(elapsed, 3), within_budget=elapsed <= budget)
    if (lmbench or extra) and not report['within_budget']:
        errors.append(f'QEMU exceeded the {budget}s acceptance budget')
    (out / 'qemu-runtime.json').write_text(json.dumps(report, indent=2) + '\n')
    return errors


def extra_inputs(profile, disk, out):
    from ltp_runtest import MANIFEST, expected_tags, extra_runtests
    manifest = out / 'ltp-cases.json'
    manifest.write_bytes(MANIFEST.read_bytes())
    runtests = ('syscalls', *extra_runtests(json.loads(manifest.read_bytes())))
    tags, cyclictest = {}, {}
    elf_machine = 243 if profile == 'riscv-qemu' else 258
    for libc in LIBCS:
        listings = {}
        for name in runtests:
            listing = disk_file(disk, f'/{libc}/ltp/runtest/{name}')
            (out / f'ltp-{libc}-{name}.txt').write_bytes(listing)
            listings[name] = listing.decode('ascii')
        tags[libc] = expected_tags(listings, manifest)
        files = {}
        for name in ('cyclictest_testcode.sh', 'cyclictest', 'hackbench', 'busybox'):
            contents = disk_file(disk, f'/{libc}/{name}')
            if name.endswith('.sh'):
                script = contents.decode('ascii')
                (out / f'cyclictest-{libc}-script.sh').write_bytes(contents)
            elif contents[:6] != b'\x7fELF\x02\x01' or int.from_bytes(contents[18:20], 'little') != elf_machine:
                raise ValueError(f'{libc}: wrong cyclictest input ELF {name}')
            files[name] = dict(sha256=hashlib.sha256(contents).hexdigest(), size=len(contents))
        arguments = re.findall(r'^run_cyclictest ([A-Z0-9_]+) "([^"]+)"$', script, re.M)
        expected = [(name, ['-a', '-i', '1000', '-t' + name[-1], '-p99', '-D', '1s', '-q'])
                    for name in CYCLICTEST_CASES]
        if ([(name, argv.split()) for name, argv in arguments] != expected or
                script.splitlines().count('./hackbench -l 100000000 &') != 1 or
                script.splitlines().count('sleep 1') != 2 or
                script.splitlines().count('kill -2 $hackbench_pid') != 1):
            raise ValueError(f'{libc}: unexpected original cyclictest commands')
        cyclictest[libc] = dict(commands=dict(expected), files=files)
    (out / 'cyclictest-inputs.json').write_text(json.dumps(cyclictest, indent=2) + '\n')
    return tags


def disk_file(disk, path):
    return subprocess.check_output(['debugfs', '-R', f'cat {path}', str(disk)],
                                   stderr=subprocess.DEVNULL)


def run(profile, disk, out, timeout):
    out.mkdir(parents=True, exist_ok=True)
    rv = profile == 'riscv-qemu'
    suffix = 'rv' if rv else 'la'
    machine = 'riscv64' if rv else 'loongarch64'
    kernel = Path('kernel-' + suffix)
    native = Path('disk.img' if rv else 'disk-la.img')
    config = dict(line.split('=', 1) for line in
                  Path(f'build/submission/{profile}/run.conf').read_text().splitlines())
    mode = config.get('SUBMISSION_LMBENCH', '0')
    if mode not in ('0', '1') or os.environ.get('WHU_SUBMISSION_LMBENCH', mode) != mode:
        raise ValueError('lmbench mode differs from the exported build configuration')
    lmbench = mode == '1'
    extra_mode = config.get('SUBMISSION_EXTRA', '0')
    if extra_mode not in ('0', '1'):
        raise ValueError('invalid extra suite mode in the exported build configuration')
    extra = extra_mode == '1'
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
    from busybox import extract_inputs as extract_busybox_inputs
    from lua import extract_inputs as extract_lua_inputs
    from libctest import extract_inputs as extract_libctest_inputs
    busybox_inputs=extract_busybox_inputs(profile,disk,out/'busybox-inputs',('musl','glibc'))
    lua_inputs=extract_lua_inputs(profile,disk,out/'lua-inputs',('musl','glibc'))
    libctest_inputs=extract_libctest_inputs(profile,disk,out/'libctest-inputs',('musl','glibc'),full=True)
    from libcbench_validate import extract_inputs as extract_libcbench_inputs
    libcbench_inputs=extract_libcbench_inputs(profile,disk,out/'libcbench-inputs',('musl','glibc'))
    from iozone_validate import extract_inputs as extract_iozone_inputs
    iozone_inputs=extract_iozone_inputs(profile,disk,out/'iozone-inputs',('musl','glibc'))
    before = {str(p): digest(p) for p in (disk, native)}
    (out / 'images.before.json').write_text(json.dumps(before, indent=2) + '\n')
    expected_sha = os.environ.get('RV_SHA' if rv else 'LA_SHA')
    if expected_sha and before[str(disk)] != expected_sha:
        raise RuntimeError('container disk differs from host input')
    from netbench import digests as network_digests
    network_inputs = out / 'network-inputs'
    network_inputs.mkdir()
    if network_digests(profile, disk, network_inputs, submission_argv=NETWORK_SUITES) != before[str(disk)]:
        raise RuntimeError('official network disk differs from frozen input')
    network_argv = {suite: json.loads((network_inputs / f'{suite}-argv.json').read_text())
                    for suite in NETWORK_SUITES}
    if lmbench:
        from lmbench import extract_inputs as extract_lmbench_inputs
        lmbench_inputs = extract_lmbench_inputs(profile, disk, out / 'lmbench-inputs',
                                                LIBCS, before[str(disk)])
        (out / 'lmbench-inputs.json').write_text(json.dumps(lmbench_inputs, indent=2) + '\n')
    if extra:
        ltp_tags = extra_inputs(profile, disk, out)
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
            '-netdev', 'user,id=net' if rv else 'user,id=net0',
            '-icount', 'shift=3,align=off,sleep=off',
            '-rtc', 'base=utc,clock=vm', '-snapshot']
    (out / 'command.json').write_text(json.dumps(cmd, indent=2) + '\n')
    (out / 'qemu-version.txt').write_bytes(subprocess.check_output([qemu, '--version']))
    errors = run_guest(cmd, out, timeout, lmbench, extra)
    after = {str(p): digest(p) for p in (disk, native)}
    (out / 'images.after.json').write_text(json.dumps(after, indent=2) + '\n')
    if before != after:
        raise RuntimeError('source disk changed')
    data = (out / 'guest.log').read_bytes().replace(b'\r\n', b'\n')
    if b'panic:' in data or b'BOOT-FAIL:' in data:
        errors.append('kernel boot/panic failure')
    errors.extend(contest_contract_errors(data, [row[3] for row in rows], lmbench=lmbench,
                                          network=True, extra=extra))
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
    suite_results, suite_spans = {}, []
    for suite, inputs in (('busybox', busybox_inputs), ('lua', lua_inputs)):
        suite_results[suite] = []
        for libc in ('musl', 'glibc'):
            result, body, spans = parse_suite_body(data, profile, suite, libc, inputs[libc])
            suite_spans.extend(spans)
            if result['errors']:
                errors.append(f'{libc}: {suite} validation failed')
            (out / f'{suite}-{libc}.json').write_text(json.dumps(result, indent=2) + '\n')
            (out / f'{suite}-{libc}.log').write_bytes(body)
            suite_results[suite].append(dict(libc=libc, status=result['status'],
                                             records=len(result['observed_records']),
                                             shell_exit=result['shell_exit'],
                                             launcher_exit=result['launcher_exit'],
                                             supplemental_semantics=result['supplemental_semantics']))
    suite_results['libctest'] = []
    for libc in ('musl', 'glibc'):
        result, body, spans = parse_suite_body(data, profile, 'libctest', libc, libctest_inputs[libc])
        suite_spans.extend(spans)
        if result['status'] != 'passed':
            errors.append(f'{libc}: complete libctest validation failed')
        (out / f'libctest-{libc}.json').write_text(json.dumps(result, indent=2) + '\n')
        (out / f'libctest-{libc}.log').write_bytes(body)
        counts = dict(collections.Counter(row['status'] for row in result['rows']))
        suite_results['libctest'].append(dict(libc=libc, status=result['status'],
                                             harness_status=result['harness_status'],
                                             cases=counts, shell_exit=result['shell_exit'],
                                             launcher_exit=result['launcher_exit']))
    suite_results['libcbench'] = []
    for libc in ('musl', 'glibc'):
        result, body, spans = parse_suite_body(data, profile, 'libcbench', libc, libcbench_inputs[libc])
        suite_spans.extend(spans)
        if result['errors']:
            errors.append(f'{libc}: libcbench output/lifecycle validation failed')
        (out / f'libcbench-{libc}.json').write_text(json.dumps(result, indent=2) + '\n')
        (out / f'libcbench-{libc}.log').write_bytes(body)
        suite_results['libcbench'].append(dict(libc=libc, status=result['status'],
                                             records=len(result['rows']), shell_exit=result['shell_exit'],
                                             launcher_exit=result['launcher_exit'],
                                             workload_semantics=result['workload_semantics'],
                                             memory_statistics=result['memory_statistics']))
    suite_results['iozone'] = []
    for libc in ('musl', 'glibc'):
        result, body, spans = parse_suite_body(data, profile, 'iozone', libc, iozone_inputs[libc])
        suite_spans.extend(spans)
        if result['errors']:
            errors.append(f'{libc}: iozone output/lifecycle validation failed')
        elif result['unsupported']:
            errors.append(f'{libc}: iozone original vector mode unsupported')
        (out / f'iozone-{libc}.json').write_text(json.dumps(result, indent=2) + '\n')
        (out / f'iozone-{libc}.log').write_bytes(body)
        suite_results['iozone'].append(dict(libc=libc, status=result['status'],
                                           harness_status=result['harness_status'],
                                           supported_output_completed=result['supported_output_completed'],
                                           unsupported=result['unsupported'],
                                           shell_exit=result['shell_exit'], launcher_exit=result['launcher_exit'],
                                           workload_semantics=result['workload_semantics']))
    for suite in NETWORK_SUITES:
        suite_results[suite] = []
        for libc in LIBCS:
            result, body, spans = parse_suite_body(data, profile, suite, libc,
                                                   dict(commands=network_argv[suite][libc]))
            suite_spans.extend(spans)
            if result['errors']:
                errors.append(f'{libc}: {suite} validation failed')
            (out / f'{suite}-{libc}.json').write_text(json.dumps(result, indent=2) + '\n')
            (out / f'{suite}-{libc}.log').write_bytes(body)
            suite_results[suite].append(result)
    if extra:
        suite_results['ltp'] = []
        for libc in LIBCS:
            result, body, spans = parse_ltp_body(data, libc, ltp_tags[libc])
            suite_spans.extend(spans)
            if result['status'] != 'completed-unscored':
                errors.append(f'{libc}: incomplete LTP inventory or launcher cleanup')
            (out / f'ltp-{libc}.json').write_text(json.dumps(result, indent=2) + '\n')
            (out / f'ltp-{libc}.log').write_bytes(body)
            suite_results['ltp'].append(result)
    if lmbench:
        suite_results['lmbench'] = []
        for libc in LIBCS:
            result, body, spans = parse_suite_body(data, profile, 'lmbench', libc, lmbench_inputs[libc])
            suite_spans.extend(spans)
            timings = re.findall(rb'^contest: lmbench ' + libc.encode() + rb' ticks=([0-9]+)$',
                                 data, re.M)
            result['runner_ticks'] = int(timings[0]) if len(timings) == 1 else None
            if result['errors']:
                errors.append(f'{libc}: lmbench output/lifecycle validation failed')
            (out / f'lmbench-{libc}.json').write_text(json.dumps(result, indent=2) + '\n')
            (out / f'lmbench-{libc}.log').write_bytes(body)
            suite_results['lmbench'].append(dict(libc=libc, status=result['status'],
                                                 outputs=len(result['rows']),
                                                 score_fields=len(result['score_fields']),
                                                 runner_ticks=result['runner_ticks'],
                                                 launcher_exit=result['launcher_exit']))
    if extra:
        suite_results['cyclictest'] = []
        for libc in LIBCS:
            result, body, spans = parse_cyclictest_body(data, libc)
            suite_spans.extend(spans)
            errors.extend(f'{libc}: {problem}' for problem in result['errors'])
            (out / f'cyclictest-{libc}.json').write_text(json.dumps(result, indent=2) + '\n')
            (out / f'cyclictest-{libc}.log').write_bytes(body)
            suite_results['cyclictest'].append(result)
    errors.extend(suite_scope_errors(data, suite_spans))
    summary = dict(profile=profile, status='failed' if errors else 'passed', errors=errors,
                   cases=dict(collections.Counter(case['status'] for case in cases)),
                   **suite_results)
    (out / 'summary.json').write_text(json.dumps(summary, indent=2) + '\n')
    print(json.dumps(summary), flush=True)
    return bool(errors)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--rv-disk', type=Path, required=True)
    parser.add_argument('--la-disk', type=Path, required=True)
    parser.add_argument('--logs', type=Path, required=True)
    parser.add_argument('--timeout', type=int, default=4200)
    parser.add_argument('--jobs', choices=('1', 'auto'),
                        default=os.environ.get('WHU_SUBMISSION_JOBS', '1'),
                        help='run serially (1), or run both profiles when resources allow (auto)')
    args = parser.parse_args()
    if args.jobs not in ('1', 'auto'):
        parser.error('WHU_SUBMISSION_JOBS must be 1 or auto')
    if args.timeout < 1:
        parser.error('--timeout must be positive')
    os.chdir(ROOT)
    args.logs.mkdir(parents=True, exist_ok=True)
    schedule = submission_schedule(args.jobs)
    (args.logs / 'schedule.json').write_text(json.dumps(schedule, indent=2) + '\n')
    print(f'submission schedule: {json.dumps(schedule)}', flush=True)
    profiles = (('riscv-qemu', args.rv_disk), ('loongarch-qemu', args.la_disk))

    def check_profile(task):
        profile, disk = task
        started = time.monotonic()
        try:
            failed = run(profile, disk.resolve(), args.logs / profile, args.timeout)
        except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
            print(f'{profile}: {error}', flush=True)
            failed = True
        return dict(profile=profile, failed=failed, seconds=round(time.monotonic() - started, 3))

    started = time.monotonic()
    if schedule['jobs'] == 2:
        with ThreadPoolExecutor(max_workers=2) as workers:
            results = list(workers.map(check_profile, profiles))
    else:
        results = list(map(check_profile, profiles))
    schedule.update(profiles=results, seconds=round(time.monotonic() - started, 3))
    (args.logs / 'schedule.json').write_text(json.dumps(schedule, indent=2) + '\n')
    return int(any(result['failed'] for result in results))


if __name__ == '__main__':
    raise SystemExit(main())
