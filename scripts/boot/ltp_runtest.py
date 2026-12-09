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
REAP_RESERVE = 6


def selection(manifest_path=MANIFEST):
    manifest = json.loads(manifest_path.read_text())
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
    for name in manifest.get('submission_syscalls', []):
        if not isinstance(name, str) or not re.fullmatch(r'[A-Za-z0-9_]{1,63}', name) or name in seen:
            raise ValueError(f'invalid or duplicate submission syscall case: {name}')
        seen.add(name)
        rows.append(([name, name], LONG_CASES.get(name, SYSCALL_CASE_BUDGET)))
    worst_case = sum(seconds + REAP_BUDGET for _, seconds in rows)
    worst_case += CLEANUP_BUDGET + REAP_BUDGET + REAP_RESERVE
    if not rows or worst_case >= GROUP_BUDGET:
        raise ValueError('LTP selection exceeds the group budget')
    return rows


def expected_tags(text, manifest_path=MANIFEST):
    expected = {words[0]: words for words, _ in selection(manifest_path)}
    tags = []
    seen = set()
    for line in text.splitlines():
        words = line.split()
        if words and words[0] in expected:
            if words != expected.pop(words[0]):
                raise ValueError(f'unexpected LTP command: {line}')
            tags.append(words[0])
            seen.add(words[0])
        elif words and words[0] in seen:
            raise ValueError(f'duplicate LTP tag: {words[0]}')
    if expected:
        raise ValueError(f'missing LTP tags: {", ".join(expected)}')
    return tags


if __name__ == '__main__':
    test_volume = set(json.loads(MANIFEST.read_text()).get('test_volume', []))
    cases = [(words, seconds, int(words[0] in test_volume)) for words, seconds in selection()]
    identity = hashlib.sha256(json.dumps(cases, separators=(',', ':')).encode()).hexdigest()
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
