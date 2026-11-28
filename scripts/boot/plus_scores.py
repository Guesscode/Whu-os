"""Replay trusted oscomp judge scripts on completed guest log groups."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import subprocess
import sys

from ltp_runtest import MANIFEST as LTP_MANIFEST, expected_tags
from submission import parse_ltp_body

GROUPS = ('basic', 'busybox', 'cyclictest', 'iozone', 'iperf', 'libcbench',
          'libctest', 'lmbench', 'ltp', 'lua', 'netperf')


def score_group(body, judge):
    if not judge.is_file():
        return {'status': 'judge-missing'}
    result = {'judge_sha256': hashlib.sha256(judge.read_bytes()).hexdigest()}
    try:
        proc = subprocess.run([sys.executable, '-I', str(judge)], input=body,
                              capture_output=True, check=True, timeout=60)
        rows = json.loads(proc.stdout)
        if not isinstance(rows, list) or not rows:
            raise ValueError('judge returned no scoring rows')
        valid = []
        bad = []
        cases = []
        for row in rows:
            points = row['score'] if 'score' in row else row['pass']
            measurement = row.get('res', row.get('result'))
            if not math.isfinite(points) or (isinstance(measurement, (int, float)) and not math.isfinite(measurement)):
                bad.append(row['name'])
                cases.append({'name': row['name'], 'points': None, 'status': 'invalid-measurement'})
            else:
                valid.append(points)
                case = {'name': row['name'], 'points': points}
                if isinstance(measurement, (int, float)):
                    case['measurement'] = measurement
                cases.append(case)
        result.update(status='invalid-measurement' if bad else 'scored',
                      points=None if bad else sum(valid), items=len(rows),
                      positive_items=sum(value > 0 for value in valid), invalid=bad, cases=cases)
    except (OSError, subprocess.SubprocessError, ValueError, TypeError, KeyError) as exc:
        result.update(status='judge-error', detail=str(exc))
    return result


def score_submission_ltp(run, platform_data, judges, libc):
    if not platform_data:
        return {'status': 'missing-group'}
    listing = run / f'ltp-{libc}-syscalls.txt'
    if not listing.is_file():
        return {'status': 'missing-ltp-runtest', 'source': 'submission'}
    manifest = run / 'ltp-cases.json'
    if not manifest.exists():
        # Older submission archives can be replayed when their case order
        # still matches the checked-out manifest.
        manifest = LTP_MANIFEST
    try:
        tags = expected_tags(listing.read_text(encoding='ascii'), manifest)
    except (OSError, ValueError, KeyError, TypeError) as exc:
        return {'status': 'invalid-ltp-manifest', 'source': 'submission', 'detail': str(exc)}
    result, body, _ = parse_ltp_body(platform_data, libc, tags)
    if result['status'] != 'completed-unscored':
        return {'status': 'incomplete-group', 'source': 'submission',
                'expected_cases': len(tags), 'recorded_exits': result['recorded_exits']}
    entry = score_group(body, judges / f'judge_ltp-{libc}.py')
    if entry['status'] == 'scored' and [row['name'] for row in entry['cases']] != tags:
        entry.update(status='judge-output-mismatch', points=None)
    return dict(entry, source='submission', timeouts=result['timeouts'],
                expected_cases=len(tags))


def replay(run, judges):
    matrix = {}
    platform = run / 'platform' / 'guest.log'
    # Also accept the architecture directory from docker-submission.sh.
    if not platform.exists():
        platform = run / 'guest.log'
    platform_data = platform.read_bytes().replace(b'\r\n', b'\n') if platform.exists() else b''
    for suite in GROUPS:
        matrix[suite] = {}
        for libc in ('glibc', 'musl'):
            name = suite + '-' + libc
            if suite == 'ltp':
                matrix[suite][libc] = score_submission_ltp(platform.parent, platform_data, judges, libc)
                continue
            data = platform_data
            source = 'submission'
            group = name
            network = run / suite / ('round-1-' + suite + '-submit-' + libc + '.log')
            shell = run / suite / libc / suite / 'guest.log'
            if network.exists():
                source, data, group = 'standalone-submit', network.read_bytes(), suite + '-submit-' + libc
            elif shell.exists():
                source, data = 'official-script', shell.read_bytes()
            start = ('#### OS COMP TEST GROUP START ' + group + ' ####').encode()
            end = start.replace(b' START ', b' END ')
            if start not in data:
                entry = {'status': 'missing-group'}
            elif data.count(start) != 1 or data.count(end) != 1 or data.index(start) > data.index(end):
                entry = {'status': 'incomplete-group'}
                if suite == 'lmbench' and data.count(start) == 1 and end not in data:
                    partial = score_group(data.split(start, 1)[1], judges / ('judge_' + name + '.py'))
                    entry['partial_measurements'] = [
                        {'name': case['name'], 'measurement': case['measurement']}
                        for case in partial.get('cases', []) if case.get('measurement', 0) > 0
                    ]
                    if 'judge_sha256' in partial:
                        entry['judge_sha256'] = partial['judge_sha256']
            else:
                body = data.split(start, 1)[1].split(end, 1)[0]
                entry = score_group(body.replace(b'\r\n', b'\n'), judges / ('judge_' + name + '.py'))
            matrix[suite][libc] = dict(entry, source=source)
    return matrix


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('run', type=Path, help='one architecture result directory')
    parser.add_argument('judges', type=Path, help='local directory of trusted judge_*.py')
    args = parser.parse_args()
    if not args.run.is_dir() or not args.judges.is_dir():
        parser.error('both inputs must be directories')
    print(json.dumps(replay(args.run, args.judges), indent=2, ensure_ascii=False, allow_nan=False))
