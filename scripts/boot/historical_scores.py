"""Replay a two-architecture submission with the December GroveS score columns."""
import argparse
import hashlib
import json
import math
from pathlib import Path

from plus_scores import GROUPS, replay

# SHA256 of the ordered sha256sum manifest of the 22 public d1bb3a3 judges.
MANIFEST = '6b06865cc79a3cbf2e9da1ebae34fa14bb66cdeda124dc3786487120f159ff68'


def fold_ltp(raw):
    return 500 * math.log10(1 + 9 * min(10000, max(0, raw)) / 10000)


def summarize(matrix):
    totals = {}
    for suite, cells in matrix.items():
        # Online receipts have no glibc libctest column. Keep both in the raw matrix.
        included = [entry for name, entry in cells.items()
                    if suite != 'libctest' or name.startswith('musl-')]
        if any(entry['status'] != 'scored' for entry in included):
            totals[suite] = None
        elif suite == 'ltp':
            totals[suite] = sum(fold_ltp(sum(cells[lib + '-' + arch]['points']
                                             for arch in ('rv', 'la')))
                                for lib in ('glibc', 'musl'))
        else:
            totals[suite] = sum(entry['points'] for entry in included)
    return totals


def evaluate(run, judges):
    files = sorted(judges.glob('judge_*.py'))
    manifest = ''.join(f'{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.name}\n'
                       for p in files)
    if hashlib.sha256(manifest.encode()).hexdigest() != MANIFEST:
        raise ValueError('expected the historical d1bb3a3 judge set including LTP')
    matrix = {suite: {} for suite in GROUPS}
    for folder, arch in [('riscv-qemu', 'rv'), ('loongarch-qemu', 'la')]:
        root = run / folder
        results = replay(root, judges)
        for suite, libs in results.items():
            for lib, entry in libs.items():
                if entry['source'] != 'submission':
                    raise ValueError('full submission logs required')
                if suite == 'ltp' and entry['status'] == 'scored':
                    meta = json.loads((root / f'ltp-{lib}.json').read_text())
                    names = [case['name'] for case in meta['cases']]
                    if (meta['recorded_exits'] != meta['expected_cases'] or
                            meta['launcher_exit'] != 0 or
                            names != [case['name'] for case in entry['cases']]):
                        entry['status'] = 'incomplete-ltp'
                    entry['timeouts'] = meta['timeouts']
                    entry['zero_exit'] = meta['zero_exit']
                matrix[suite][lib + '-' + arch] = entry
    totals = summarize(matrix)
    total = None if None in totals.values() else sum(totals.values())
    return dict(model='GroveS local replay', totals=totals, total=total, matrix=matrix)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('run', type=Path)
    parser.add_argument('judges', type=Path)
    args = parser.parse_args()
    print(json.dumps(evaluate(args.run, args.judges), indent=2, allow_nan=False))
