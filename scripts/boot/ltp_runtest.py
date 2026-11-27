"""Build the bounded submission selection from reviewed LTP runtest rows."""
import json
from pathlib import Path
import re


MANIFEST = Path(__file__).with_name('ltp-cases.json')
CASE_BUDGET = 30
LONG_CASES = {'pipe04': 75}
GROUP_BUDGET = 1200
REAP_BUDGET = 2


def selection():
    manifest = json.loads(MANIFEST.read_text())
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
    if not rows or sum(seconds + REAP_BUDGET for _, seconds in rows) >= GROUP_BUDGET:
        raise ValueError('LTP selection exceeds the group budget')
    return rows


def expected_tags(text):
    expected = {words[0]: words for words, _ in selection()}
    tags = []
    for line in text.splitlines():
        words = line.split()
        if words and words[0] in expected:
            if words != expected.pop(words[0]) or words[0] in tags:
                raise ValueError(f'unexpected LTP command: {line}')
            tags.append(words[0])
        elif words and words[0] in tags:
            raise ValueError(f'duplicate LTP tag: {words[0]}')
    if expected:
        raise ValueError(f'missing LTP tags: {", ".join(expected)}')
    return tags


if __name__ == '__main__':
    print(f'#define LTP_REAP_SECONDS {REAP_BUDGET}')
    print('static const struct ltp_case ltp_cases[] = {')
    for words, seconds in selection():
        print(f'  {{ {{{", ".join(map(json.dumps, words))}, 0}}, {seconds} }},')
    print('};')
