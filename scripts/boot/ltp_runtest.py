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


def extra_runtests(manifest):
    sources = manifest.get('submission_runtests', {})
    if not isinstance(sources, dict):
        raise ValueError('invalid LTP runtest source mapping')
    for name, tags in sources.items():
        if (not re.fullmatch(r'[A-Za-z0-9_][A-Za-z0-9_.-]*', name)
                or name == 'syscalls' or not isinstance(tags, list) or not tags):
            raise ValueError(f'invalid LTP runtest source: {name}')
    return sources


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

    def simple_rows(names):
        batch = []
        for name in names:
            if not isinstance(name, str) or not re.fullmatch(r'[A-Za-z0-9_]{1,63}', name) or name in seen:
                raise ValueError(f'invalid or duplicate submission LTP case: {name}')
            seen.add(name)
            batch.append(([name, name], LONG_CASES.get(name, SYSCALL_CASE_BUDGET)))
        return batch

    rows += simple_rows(manifest.get('submission_syscalls', []))
    followup = simple_rows(manifest.get('submission_followup', []))
    for names in extra_runtests(manifest).values():
        followup += simple_rows(names)
    arguments = manifest.get('submission_followup_argv', {})
    if not isinstance(arguments, dict) or arguments.keys() - {argv[0] for argv, _ in followup}:
        raise ValueError('invalid LTP follow-up argument mapping')
    for index, (words, seconds) in enumerate(followup):
        tag = words[0]
        if tag not in arguments:
            continue
        argv = arguments[tag]
        if (not isinstance(argv, list) or not 1 <= len(argv) <= 7
                or not isinstance(argv[0], str)
                or not re.fullmatch(r'[A-Za-z0-9_][A-Za-z0-9_.-]{0,62}', argv[0])
                or any(not isinstance(word, str) or not re.fullmatch(r'-?[A-Za-z0-9_][A-Za-z0-9_.-]{0,62}', word)
                       for word in argv[1:])):
            raise ValueError(f'invalid LTP follow-up argv for {tag}')
        followup[index] = ([tag, *argv], seconds)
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
    manifest = json.loads(manifest_path.read_text())
    original, followup = batches(manifest)
    sources = extra_runtests(manifest)
    owners = {tag: name for name, names in sources.items() for tag in names}
    listings = {'syscalls': text} if isinstance(text, str) else text
    expected = {words[0]: words for words, _ in original + followup}
    followup_names = {words[0] for words, _ in followup}
    tags = []
    later_tags = []
    seen = set()
    for source in ('syscalls', *sources):
        if source not in listings:
            raise ValueError(f'missing LTP runtest source: {source}')
        for line in listings[source].splitlines():
            words = line.split()
            if not words or owners.get(words[0], 'syscalls') != source:
                continue
            tag = words[0]
            if tag in seen:
                raise ValueError(f'duplicate LTP tag: {tag}')
            if tag in expected:
                if words != expected.pop(tag):
                    raise ValueError(f'unexpected LTP command: {line}')
                group = later_tags if tag in followup_names else tags
                group.append(tag)
                seen.add(tag)
    if expected:
        raise ValueError(f'missing LTP tags: {", ".join(expected)}')
    return tags + later_tags


if __name__ == '__main__':
    manifest = json.loads(MANIFEST.read_text())
    original, followup = batches(manifest)
    test_volume = set(manifest.get('test_volume', []))
    ext4_volume = set(manifest.get('ext4_test_volume', []))
    if ext4_volume & test_volume:
        raise ValueError('conflicting LTP volume format')
    cases = [(words, seconds, 2 if words[0] in ext4_volume else int(words[0] in test_volume))
             for words, seconds in original + followup]
    identity = hashlib.sha256(json.dumps(cases, separators=(',', ':')).encode()).hexdigest()
    if followup:
        # The split changes execution order and must be covered by the identity.
        identity = hashlib.sha256(f'{identity}:{len(original)}'.encode()).hexdigest()
    sources = extra_runtests(manifest)
    files = ['syscalls', *sources]
    source_ids = {tag: i for i, tags in enumerate(sources.values(), 1) for tag in tags}
    if sources:
        mapping = json.dumps(list(sources.items()), separators=(',', ':'))
        identity = hashlib.sha256(f'{identity}:{mapping}'.encode()).hexdigest()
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
    paths = ', '.join(json.dumps('ltp/runtest/' + name) for name in files)
    print(f'static const char *const ltp_runtest_files[] = {{{paths}}};')
    print('static const struct ltp_case ltp_cases[] = {')
    for words, seconds, fixture in cases:
        print(f'  {{ {{{", ".join(map(json.dumps, words))}, 0}}, {seconds}, {fixture}, {source_ids.get(words[0], 0)} }},')
    print('};')
    print('#endif')
