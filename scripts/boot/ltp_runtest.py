"""Build the bounded submission selection from reviewed LTP runtest rows."""
import hashlib
import json
from pathlib import Path
import re


MANIFEST = Path(__file__).with_name('ltp-cases.json')
CASE_BUDGET = 30
LONG_CASES = {'pipe04': 75, 'gettimeofday02': 18, 'link05': 30, 'write01': 12, 'mlock03': 8}
SYSCALL_CASE_BUDGET = 8
GROUP_BUDGET = 8490
REAP_BUDGET = 2
CLEANUP_BUDGET = 15
CLEANUP_MAX_SECONDS = 60
REAP_RESERVE = 6


def batches(manifest):
    rows = []
    seen = set()
    for case in manifest['selected'] + manifest['submission_extra']:
        words = case['runtest_command'].split()
        if (case['runtest_file'] != 'runtest/syscalls' or not 2 <= len(words) <= 8
                or words[0] != case['name'] or words[0] in seen
                or any(not re.fullmatch(r'-?[A-Za-z0-9_][A-Za-z0-9_.-]{0,62}', w) for w in words)):
            raise ValueError(f'invalid submission LTP row: {case}')
        seen.add(words[0])
        rows.append((words, LONG_CASES.get(words[0], CASE_BUDGET)))

    def syscall_rows(names):
        batch = []
        for name in names:
            if not isinstance(name, str) or not re.fullmatch(r'[A-Za-z0-9_]{1,63}', name) or name in seen:
                raise ValueError(f'invalid or duplicate submission syscall case: {name}')
            seen.add(name)
            batch.append(([name, name], LONG_CASES.get(name, SYSCALL_CASE_BUDGET)))
        return batch

    rows += syscall_rows(manifest.get('submission_syscalls', []))
    followup = syscall_rows(manifest.get('submission_followup', []))
    if not rows or batch_cost(rows) + CLEANUP_BUDGET + REAP_BUDGET + REAP_RESERVE >= GROUP_BUDGET:
        raise ValueError('LTP selection exceeds the group budget')
    if latest_followup_start(followup) <= 0:
        raise ValueError('LTP follow-up batch exceeds the group budget')
    return rows, followup


def batch_cost(rows):
    return sum(seconds + REAP_BUDGET for _, seconds in rows)


def latest_followup_start(rows):
    return GROUP_BUDGET - batch_cost(rows) - CLEANUP_MAX_SECONDS - REAP_BUDGET - REAP_RESERVE - 1


def selection(manifest_path=MANIFEST):
    original, followup = batches(json.loads(manifest_path.read_text()))
    return original + followup


def expected_tags(text, manifest_path=MANIFEST):
    original, followup = batches(json.loads(manifest_path.read_text()))
    expected = {words[0]: words for words, _ in original + followup}
    followup_names = {words[0] for words, _ in followup}
    tags = []
    later_tags = []
    seen = set()
    for line in text.splitlines():
        words = line.split()
        if words and words[0] in expected:
            if words != expected.pop(words[0]):
                raise ValueError(f'unexpected LTP command: {line}')
            group = later_tags if words[0] in followup_names else tags
            group.append(words[0])
            seen.add(words[0])
        elif words and words[0] in seen:
            raise ValueError(f'duplicate LTP tag: {words[0]}')
    if expected:
        raise ValueError(f'missing LTP tags: {", ".join(expected)}')
    return tags + later_tags


if __name__ == '__main__':
    manifest = json.loads(MANIFEST.read_text())
    original, followup = batches(manifest)
    test_volume = set(manifest.get('test_volume', []))
    cases = [(words, seconds, int(words[0] in test_volume)) for words, seconds in original + followup]
    identity = hashlib.sha256(json.dumps(cases, separators=(',', ':')).encode()).hexdigest()
    if followup:
        # The split changes execution order and must be covered by the identity.
        identity = hashlib.sha256(f'{identity}:{len(original)}'.encode()).hexdigest()
    print(f'#define LTP_ORIGINAL_COUNT {len(original)}')
    print(f'#define LTP_FOLLOWUP_LATEST_START {latest_followup_start(followup)}')
    print(f'#define LTP_CLEANUP_MAX_SECONDS {CLEANUP_MAX_SECONDS}')
    print(f'#define LTP_GROUP_SECONDS {GROUP_BUDGET}')
    print(f'#define LTP_REAP_SECONDS {REAP_BUDGET}')
    print(f'#define LTP_CLEANUP_SECONDS {CLEANUP_BUDGET}')
    print(f'#define LTP_REAP_RESERVE_SECONDS {REAP_RESERVE}')
    print(f'#define LTP_SELECTION_COUNT {len(cases)}')
    print(f'#define LTP_SELECTION_SHA256 "{identity}"')
    print('#ifdef LTP_DEFINE_CASES')
    print('static const struct ltp_case ltp_cases[] = {')
    for words, seconds, fixture in cases:
        print(f'  {{ {{{", ".join(map(json.dumps, words))}, 0}}, {seconds}, {fixture} }},')
    print('};')
    print('#endif')
