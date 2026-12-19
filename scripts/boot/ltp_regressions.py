"""Cross-check selected LTP summaries against docker-submission case records."""
import argparse
import csv
import json
from pathlib import Path
import re
import sys


def inspect_case(body, report, tag, expected):
    rows = [r for r in report['cases'] if r['name'] == tag]
    starts = list(re.finditer(r'^RUN LTP CASE ' + re.escape(tag) + '$', body, re.M))
    if len(rows) != 1 or len(starts) != 1:
        return 'missing-or-duplicate', None, None, None
    row = rows[0]
    block = body[starts[0].end():].split('\nRUN LTP CASE ', 1)[0]
    ends = re.findall(r'^FAIL LTP CASE ' + re.escape(tag) + r' : (\d+)$', block, re.M)
    timeout = f'TIMEOUT LTP CASE {tag}' in block.splitlines()
    summaries = re.findall(r'^Summary:\npassed\s+(\d+)\nfailed\s+(\d+)\n'
                           r'broken\s+(\d+)\nskipped\s+(\d+)\nwarnings\s+(\d+)$',
                           block, re.M)
    passed = int(summaries[0][0]) if len(summaries) == 1 else None
    if ends != [str(row['exit'])] or timeout != row['timed_out']:
        state = 'log-mismatch'
    elif timeout:
        state = 'timeout'
    elif row['exit']:
        state = 'nonzero'
    elif passed is None:
        state = 'unverified'
    elif passed != expected or any(map(int, summaries[0][1:])):
        state = 'summary-changed'
    else:
        state = 'matched'
    return state, row['exit'], timeout, passed


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('run', type=Path)
    parser.add_argument('changes', type=Path, help='ltp-changes.tsv with Guard reference')
    args = parser.parse_args()
    writer = csv.writer(sys.stdout, delimiter='\t', lineterminator='\n')
    writer.writerow(('cell', 'case', 'group', 'result', 'exit', 'timeout', 'passed', 'guard_pass'))
    failed = False
    with args.changes.open() as source:
        for item in csv.DictReader(source, delimiter='\t'):
            libc, arch = item['cell'].split('-')
            profile = {'rv': 'riscv-qemu', 'la': 'loongarch-qemu'}[arch]
            base = args.run / profile / ('ltp-' + libc)
            report = json.loads(base.with_suffix('.json').read_text())
            if report['libc'] != libc:
                raise ValueError(f'Unexpected libc in {base}')
            group = report['status']
            result = inspect_case(base.with_suffix('.log').read_text(errors='replace'),
                                  report, item['case'], int(item['guard_pass']))
            writer.writerow((item['cell'], item['case'], group, *result, item['guard_pass']))
            failed |= group != 'completed-unscored' or result[0] != 'matched'
    return int(failed)


if __name__ == '__main__':
    sys.exit(main())
