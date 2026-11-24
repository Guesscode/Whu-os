#!/usr/bin/env python3
"""Run the original iperf3 and netperf image scripts in a private guest."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess

from busybox import image_cat, write_json
from smoke import Guest, ROOT, command

SCENARIOS = {
    'iperf': ('BASIC_UDP', 'BASIC_TCP', 'PARALLEL_UDP', 'PARALLEL_TCP',
              'REVERSE_UDP', 'REVERSE_TCP'),
    'netperf': ('UDP_STREAM', 'TCP_STREAM', 'UDP_RR', 'TCP_RR', 'TCP_CRR'),
}
LIBCS = ('musl', 'glibc')
PROFILES = ('riscv-qemu', 'loongarch-qemu')
NUMBER = r'\d+(?:\.\d+)?'
IPERF_ROW = re.compile(
    rf'^\[\s*(\d+|SUM)\]\s+{NUMBER}-{NUMBER}\s+sec\s+'
    rf'({NUMBER}) ([KMGT]?Bytes)\s+({NUMBER}) ([KMGT]?bits/sec)'
    r'(.*?)\s+(sender|receiver)\s*$'
)
COMPLETE = b'linux-run: /linux_netbench exit='


def digests(profile, disk, out):
    manifest = json.loads(Path(__file__).with_name('netbench-inputs.json').read_text())[profile]
    files = {}
    for path, expected in manifest['files'].items():
        data = image_cat(disk, path, out / (path[1:].replace('/', '-') + '.debugfs.log'))
        observed = hashlib.sha256(data).hexdigest()
        if observed != expected:
            raise ValueError(f'{path}: expected {expected}, observed {observed}')
        files[path] = {'sha256': observed, 'bytes': len(data)}
    write_json(out / 'inputs.json', dict(image_sha256=manifest['image_sha256'], files=files))
    return manifest['image_sha256']


def disk_sha(disk):
    with disk.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def iperf_evidence(name, lines):
    if lines.count('iperf Done.') != 1:
        raise ValueError('missing completion report')
    if name.startswith('REVERSE') and not any(
            'Reverse mode, remote host ' in line and ' is sending' in line for line in lines):
        raise ValueError('missing reverse direction')
    flows = {}
    for line in lines:
        row = IPERF_ROW.fullmatch(line)
        if not row:
            continue
        stream, size, size_unit, rate, rate_unit, suffix, role = row.groups()
        metrics = dict(transfer=f'{size} {size_unit}', bitrate=f'{rate} {rate_unit}')
        if float(size) <= 0 or float(rate) <= 0:
            raise ValueError(f'{stream} {role} reports zero traffic')
        if name.endswith('UDP'):
            packets = re.search(r'(\d+)\s*/\s*(\d+)\s+\(', suffix)
            if not packets:
                raise ValueError(f'{stream} {role} lacks UDP datagram accounting')
            lost, total = map(int, packets.groups())
            if not 0 <= lost < total:
                raise ValueError(f'{stream} {role} delivered no UDP datagrams')
            metrics.update(lost=lost, datagrams=total)
        ends = flows.setdefault(stream, {})
        if role in ends:
            raise ValueError(f'duplicate {stream} {role} report')
        ends[role] = metrics
    expected = 5 if name.startswith('PARALLEL') else 1
    if len(flows) - ('SUM' in flows) != expected or ('SUM' in flows) != (expected > 1):
        raise ValueError(f'expected {expected} streams and corresponding totals')
    if any(set(ends) != {'sender', 'receiver'} for ends in flows.values()):
        raise ValueError('missing a sender or receiver report')
    return dict(streams=flows, total=flows['SUM'] if 'SUM' in flows else next(iter(flows.values())))


def netperf_evidence(name, lines):
    # The original binaries use netperf's classic two-row UDP and RR layouts.
    rows = [line.split() for line in lines
            if re.fullmatch(rf'\s*{NUMBER}(?:\s+{NUMBER})+\s*', line)]
    if name == 'UDP_STREAM':
        if len(rows) != 2 or len(rows[0]) != 6 or len(rows[1]) != 4:
            raise ValueError('missing UDP sender and receiver counters')
        _buf, size, elapsed, sends, errors, send_rate = rows[0]
        _buf, remote_elapsed, receives, receive_rate = rows[1]
        if min(map(float, (size, elapsed, sends, send_rate, remote_elapsed, receives, receive_rate))) <= 0:
            raise ValueError('zero UDP traffic')
        return dict(messages_sent=int(sends), messages_received=int(receives), send_errors=int(errors),
                    sender_mbps=float(send_rate), receiver_mbps=float(receive_rate))
    if name == 'TCP_STREAM':
        if len(rows) != 1 or len(rows[0]) != 5 or min(map(float, rows[0])) <= 0:
            raise ValueError('missing positive TCP stream throughput')
        return dict(receiver_mbps=float(rows[0][-1]), elapsed_seconds=float(rows[0][-2]))
    if len(rows) != 2 or len(rows[0]) != 6 or len(rows[1]) != 2:
        raise ValueError('missing request/response result')
    elapsed, rate = map(float, rows[0][-2:])
    if elapsed <= 0 or rate <= 0 or elapsed * rate < 1:
        raise ValueError('no completed transactions')
    return dict(transactions_per_second=rate, elapsed_seconds=elapsed)


def fields(lines, prefix):
    values = [int(line[len(prefix):]) for line in lines if line.startswith(prefix)
              and re.fullmatch(r'-?\d+', line[len(prefix):])]
    return values[0] if len(values) == 1 else None


def parse_run(suite, libc, body, transport_error=None):
    ready = suite == 'iperf-ready'
    benchmark = 'iperf' if ready else suite
    lines = body.decode(errors='replace').splitlines()
    child = fields(lines, 'netbench: child_exit=')
    cleanup = fields(lines, 'netbench: cleanup=')
    launcher = fields(lines, COMPLETE.decode())
    timeout = child == 124 or (transport_error or '').startswith('timeout ')
    group = f'{suite}-{libc}'
    start = f'#### OS COMP TEST GROUP START {group} ####'
    end = f'#### OS COMP TEST GROUP END {group} ####'
    markers = [line for line in lines if '#### OS COMP TEST GROUP' in line]
    errors = []
    startup = fields(lines, 'netbench: startup=') if ready else None
    if ready and (lines.count('netbench: identity=iperf-ready') != 1 or startup != 0
                  or fields(lines, 'netbench: private_script_removed=') != 0
                  or fields(lines, 'netbench: server_ready_count=') not in (6, 7)):
        errors.append('synchronized diagnostic startup or private-script cleanup failed')
    if (markers != [start, end] and not (timeout and markers == [start])):
        errors.append('missing, extra or misplaced group boundary')
    if transport_error:
        errors.append(transport_error)
    if re.search(r'\b(?:usertrap(?:\(\))?:|panic:|BOOT-FAIL:)', '\n'.join(lines)):
        errors.append('guest fault')
    if child != 0 or launcher != 0 or cleanup != 0:
        errors.append(f'child={child}, launcher={launcher}, cleanup={cleanup}')
    if start in lines:
        left = lines.index(start) + 1
        right = lines.index(end) if end in lines else len(lines)
    else:
        left = right = 0
    pattern = re.compile(rf'^====== {benchmark} (\S+) (begin|end: (success|fail)) ======$')
    records = [(index, pattern.fullmatch(line)) for index, line in enumerate(lines)
               if f'====== {benchmark} ' in line]
    expected = [(name, edge) for name in SCENARIOS[benchmark] for edge in ('begin', 'end')]
    observed = [(match[1], 'begin' if match[2] == 'begin' else 'end')
                for _, match in records if match]
    if (any(not match or not left <= index < right for index, match in records)
            or observed != (expected[:len(observed)] if timeout else expected)):
        errors.append('scenario markers malformed or out of order')
    scenarios = []
    for name in SCENARIOS[benchmark]:
        row = {'name': name, 'status': 'not-run', 'exit': None}
        begin = [(idx, match) for idx, match in records if match and match[1] == name
                 and match[2] == 'begin']
        finish = [(idx, match) for idx, match in records if match and match[1] == name and match[3]]
        if len(begin) == len(finish) == 1 and begin[0][0] < finish[0][0]:
            left_idx, right_idx = begin[0][0], finish[0][0]
            row['exit'] = finish[0][1][3]  # The original script reports only zero/nonzero.
            try:
                evidence = iperf_evidence if benchmark == 'iperf' else netperf_evidence
                if row['exit'] == 'fail':
                    raise ValueError('original command returned nonzero')
                row.update(status='passed', **evidence(name, lines[left_idx + 1:right_idx]))
            except ValueError as error:
                row.update(status='failed', reason=str(error))
        elif begin:
            row.update(status='timeout' if timeout else 'failed', reason='no complete scenario exit')
        scenarios.append(row)
    return dict(suite=suite, libc=libc, child_exit=child, launcher_exit=launcher,
                cleanup=cleanup, errors=errors, scenarios=scenarios, startup=startup,
                timeout_phase=fields(lines, 'netbench: timeout_phase=') if ready else None,
                private_script_removed=fields(lines, 'netbench: private_script_removed=') if ready else None,
                input_identity='synchronized-diagnostic' if ready else 'original-script')


def run_guest(args, disk, out):
    cmd = command(args.profile, args.cpus, disk=disk, memory=args.memory)
    write_json(out / 'command.json', cmd)
    (out / 'qemu-version.txt').write_bytes(subprocess.check_output([cmd[0], '--version']))
    selected = tuple(SCENARIOS) if args.suite == 'all' else (args.suite,)
    plan = [(round_no, suite, libc) for round_no in range(1, args.repeat + 1)
            for suite in selected for libc in LIBCS]
    if args.check_timeout_cleanup:
        plan.insert(0, (0, 'iperf-ready' if selected == ('iperf-ready',) else 'iperf', 'musl'))
    guest = Guest(cmd, out / 'guest.log')
    results = []
    unready = None
    try:
        try:
            guest.expect(b'$ ', 120)
        except RuntimeError as error:
            unready = str(error)
        for round_no, suite, libc in plan:
            start = len(guest.data)
            transport = unready
            budget = args.guest_timeout if round_no else 1
            if not transport:
                try:
                    guest.send(f'linux_run /linux_netbench {libc} {suite} {budget}')
                    guest.expect(COMPLETE, budget + 30)
                    guest.expect(b'\n', 5)
                    guest.expect(b'$ ', 5)
                except (RuntimeError, OSError) as error:
                    transport = unready = str(error)
            body = bytes(guest.data[start:])
            (out / f'round-{round_no}-{suite}-{libc}.log').write_bytes(body)
            result = parse_run(suite, libc, body, transport)
            result['round'] = round_no
            if round_no == 0:
                result['timeout_cleanup_verified'] = (
                    result['child_exit'] == result['launcher_exit'] == 124
                    and result['cleanup'] == 0
                    and ((suite != 'iperf-ready' and any(row['status'] == 'timeout'
                                                        for row in result['scenarios']))
                         or (suite == 'iperf-ready' and result['private_script_removed'] == 0
                             and ((result['startup'] == -110 and result['timeout_phase'] == 1)
                                  or (result['startup'] == 0 and result['timeout_phase'] == 2))))
                )
            results.append(result)
            print(f'{args.profile} round {round_no} {suite}-{libc}: '
                  + ' '.join(f"{row['name']}={row['status']}" for row in result['scenarios']),
                  flush=True)
            write_json(out / 'results.json', results)
    finally:
        guest.close()
    return int(any(
        (result['errors'] or any(row['status'] != 'passed' for row in result['scenarios']))
        if result['round'] else not result['timeout_cleanup_verified']
        for result in results
    ))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--profile', choices=PROFILES, required=True)
    parser.add_argument('--disk', type=Path, required=True)
    parser.add_argument('--logs', type=Path, required=True)
    parser.add_argument('--suite', choices=(*SCENARIOS, 'iperf-ready', 'all'), default='all')
    parser.add_argument('--cpus', type=int, choices=range(1, 5), default=1)
    parser.add_argument('--memory', default='1G')
    parser.add_argument('--repeat', type=int, default=1)
    parser.add_argument('--guest-timeout', type=int, default=45)
    parser.add_argument('--check-timeout-cleanup', action='store_true')
    args = parser.parse_args()
    if not (1 <= args.guest_timeout <= 600 and args.repeat >= 1):
        parser.error('guest-timeout must be 1–600 seconds and repeat must be positive')
    if args.check_timeout_cleanup and args.suite == 'netperf':
        parser.error('timeout cleanup probe requires iperf')
    disk, out = args.disk.resolve(strict=True), args.logs.resolve()
    if not disk.is_file() or ',' in str(disk):
        parser.error('disk must be a regular file with a comma-free path')
    out.mkdir(parents=True, exist_ok=False)
    os.chdir(ROOT)
    before = disk_sha(disk)
    try:
        expected = digests(args.profile, disk, out)
        if before != expected:
            raise ValueError(f'official disk sha256 differs: expected {expected}, observed {before}')
        status = run_guest(args, disk, out)
    finally:
        after = disk_sha(disk)
        write_json(out / 'disk.json', dict(path=str(disk), before=before, after=after))
        if before != after:
            raise RuntimeError('official source disk changed')
    return status


if __name__ == '__main__':
    raise SystemExit(main())
