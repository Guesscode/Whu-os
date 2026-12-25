#!/usr/bin/env python3
"""Check basic result evidence; optionally replay the archived dual-entry runs."""
import argparse
from collections import Counter
import json
from pathlib import Path
import re
import unittest

from basic_validate import validate
from boot.submission import (busybox_scope_errors, contest_contract_errors,
                             execve_output_error, parse_suite_body, suite_scope_errors)


SUCCESS = {
    'mmap': 'file len: 27\nmmap content:   Hello, mmap successfully!\n',
    'munmap': 'file len: 27\nmunmap return: 0\nmunmap successfully!\n',
    'mount': 'Mounting dev:/dev/vda2 to ./mnt\nmount return: 0\n'
             'mount successfully\numount return: 0\n',
    'umount': 'Mounting dev:/dev/vda2 to ./mnt\nmount return: 0\n'
              'umount success.\nreturn: 0\n',
}

PLATFORM_COMPLETE = (b'contest: complete basic=64 busybox-groups=2 lua-groups=2 '
                     b'libctest-groups=2 libcbench-groups=2 iozone-groups=2 nonzero=0\n')


def output(name, body):
    return (f'========== START test_{name} ==========\n{body}'
            f'========== END test_{name} ==========\n').encode()


def busybox_scope_fixture(before=b'', between=b'', after=b'', newline=b'\n'):
    groups = []
    for libc in ('musl', 'glibc'):
        groups.append((f'contest: start /{libc}/busybox_testcode.sh\n'
                       f'#### OS COMP TEST GROUP START busybox-{libc} ####\n'
                       '\x1b[H\x1b[Jtestcase busybox clear success\n'
                       f'#### OS COMP TEST GROUP END busybox-{libc} ####\n'
                       f'linux-suite: {libc} semantics false=1 append=pass background=pass reap=pass\n'
                       f'linux-suite: {libc} exit=0\n'
                       f'contest: end /{libc}/busybox_testcode.sh exit=0\n').encode())
    data = (before + groups[0] + between + groups[1] + after).replace(b'\n', newline)
    spans = []
    for libc in ('musl', 'glibc'):
        path = f'/{libc}/busybox_testcode.sh'.encode()
        match = re.search(rb'^contest: start ' + re.escape(path) + rb'\r?\n(.*?)'
                          rb'^contest: end ' + re.escape(path) + rb' exit=0\r?\n',
                          data, re.M | re.S)
        spans.append(match.span(1))
    return data, spans


def platform_fixture():
    """Synthetic complete platform output; no archived guest results required."""
    scripts = ('date.lua', 'file_io.lua', 'max_min.lua', 'random.lua', 'remove.lua',
               'round_num.lua', 'sin30.lua', 'sort.lua', 'strings.lua')
    manifests = {
        'busybox': dict(files={'busybox_cmd.txt': {'sha256': '0' * 64}}, commands=[
            dict(ordinal=1, raw_command='clear', expected_echo='clear'),
            dict(ordinal=2, raw_command='false', expected_echo='false')]),
        'lua': dict(files={'lua_testcode.sh': {'sha256': '0' * 64}}, commands=[
            dict(ordinal=i, script=name, raw_command='./test.sh ' + name,
                 script_sha256='0' * 64) for i, name in enumerate(scripts, 1)]),
    }
    lines, paths = [], []
    for libc in ('musl', 'glibc'):
        lines.append(f'#### OS COMP TEST GROUP START basic-{libc} ####')
        for number in range(32):
            path = f'/{libc}/basic/case{number}'
            paths.append(path)
            lines.extend((f'contest: start {path}', f'contest: end {path} exit=0'))
        lines.append(f'#### OS COMP TEST GROUP END basic-{libc} ####')
    for suite in ('busybox', 'lua'):
        for libc in ('musl', 'glibc'):
            path = f'/{libc}/{suite}_testcode.sh'
            lines.extend((f'contest: start {path}',
                          f'#### OS COMP TEST GROUP START {suite}-{libc} ####'))
            if suite == 'busybox':
                lines.extend(('\x1b[H\x1b[Jtestcase busybox clear success',
                              'testcase busybox false success'))
            else:
                lines.extend(f'testcase lua {script} success' for script in scripts)
            lines.append(f'#### OS COMP TEST GROUP END {suite}-{libc} ####')
            if suite == 'busybox':
                lines.extend((f'linux-suite: {libc} semantics false=1 append=pass background=pass reap=pass',
                              f'linux-suite: {libc} exit=0'))
            else:
                lines.extend((f'linux-lua: {libc} semantics PASS date file maxmin random round sin sort strings exit',
                              f'linux-lua: {libc} exit=0'))
            lines.append(f'contest: end {path} exit=0')
    for suite in ('libctest', 'libcbench', 'iozone'):
        for libc in ('musl', 'glibc'):
            path = f'/{libc}/{suite}_testcode.sh'
            lines.extend((f'contest: start {path}',
                          f'#### OS COMP TEST GROUP START {suite}-{libc} ####',
                          f'#### OS COMP TEST GROUP END {suite}-{libc} ####',
                          f'contest: end {path} exit=0'))
    return ('\n'.join(lines) + '\n').encode() + PLATFORM_COMPLETE, paths, manifests


def platform_check(data, paths, manifests):
    data = data.replace(b'\r\n', b'\n')  # Same normalization as submission.run.
    errors = contest_contract_errors(data, paths)
    results, spans = {}, []
    for suite in ('busybox', 'lua'):
        for libc in ('musl', 'glibc'):
            result, _, bodies = parse_suite_body(data, 'riscv-qemu', suite, libc, manifests[suite])
            results[suite, libc] = result
            spans.extend(bodies)
            errors.extend(result['errors'])
    errors.extend(suite_scope_errors(data, spans))
    return errors, results, spans


class EvidenceChecks(unittest.TestCase):
    def test_submission_mixed_platform_complete(self):
        data, paths, manifests = platform_fixture()
        for transcript in (data, data.replace(b'\n', b'\r\n')):
            with self.subTest(crlf=b'\r' in transcript):
                errors, results, spans = platform_check(transcript, paths, manifests)
                self.assertEqual(errors, [])
                self.assertEqual(len(spans), 4)
                for (suite, _), result in results.items():
                    self.assertEqual(result['status'], 'wrapper-passed')
                    self.assertEqual(result['supplemental_semantics'], 'passed')
                    self.assertEqual(result['launcher_exit'], 0)
                    self.assertEqual(result['shell_exit'], 0)
                    self.assertEqual(result['reference_scoring'], 'not-run')
                    self.assertEqual(len(result['observed_records']), 9 if suite == 'lua' else 2)
                    self.assertTrue(all(row['raw_exit'] is None for row in result['commands']))

    def test_submission_mixed_tokens_outside_bodies(self):
        data, paths, manifests = platform_fixture()
        positions = (0, data.index(b'contest: start /musl/lua_testcode.sh'), len(data))
        for position in positions:
            for token in (b'testcase busybox clear success\n', b'testcase lua date.lua success\n',
                          b'prefix-no-LFtestcase malformed\n', b'linux-suite: musl exit=0\n',
                          b'prefixlinux-lua: glibc exit=0\n'):
                with self.subTest(position=position, token=token):
                    bad = data[:position] + token + data[position:]
                    errors, _, _ = platform_check(bad, paths, manifests)
                    self.assertTrue(any('suite scope:' in error and '0 bodies' in error
                                        for error in errors))

    def test_submission_mixed_cross_suite_tokens(self):
        data, paths, manifests = platform_fixture()
        for suite, token in (('busybox', b'testcase lua date.lua success\n'),
                             ('busybox', b'linux-lua: musl exit=0\n'),
                             ('lua', b'testcase busybox clear success\n'),
                             ('lua', b'linux-suite: musl exit=0\n'),
                             ('busybox', b'linux-suite: glibc exit=0\n'),
                             ('lua', b'linux-lua: glibc exit=0\n')):
            with self.subTest(suite=suite, token=token):
                marker = f'#### OS COMP TEST GROUP START {suite}-musl ####\n'.encode()
                errors, _, _ = platform_check(data.replace(marker, marker + token), paths, manifests)
                self.assertTrue(any('wrong suite/libc' in error for error in errors))

    def test_submission_mixed_unknown_tokens_and_body_types(self):
        data, paths, manifests = platform_fixture()
        marker = b'#### OS COMP TEST GROUP START busybox-musl ####\n'
        for token in (b'testcase unknown command success\n', b'linux-lua: other exit=0\n',
                      b'linux-suite: other exit=0\n'):
            with self.subTest(token=token):
                errors, _, _ = platform_check(data.replace(marker, marker + token), paths, manifests)
                self.assertTrue(any('unknown record type' in error for error in errors))
        _, _, spans = platform_check(data, paths, manifests)
        bad = [('unknown', *spans[0][1:]), *spans[1:]]
        self.assertTrue(any('unknown body type' in error for error in suite_scope_errors(data, bad)))

    def test_submission_mixed_overlapping_invalid_and_partial_spans(self):
        data, paths, manifests = platform_fixture()
        _, _, spans = platform_check(data, paths, manifests)
        errors = suite_scope_errors(data, spans + [spans[0]])
        self.assertTrue(any('overlapping bodies' in error for error in errors))
        self.assertTrue(any('2 bodies' in error for error in errors))
        self.assertTrue(suite_scope_errors(data, [('lua', 'musl', -1, len(data))]))
        token = data.index(b'testcase ')
        partial = [(*spans[0][:3], token + len(b'testcase ') - 1), *spans[1:]]
        self.assertTrue(any('0 bodies' in error for error in suite_scope_errors(data, partial)))

    def test_submission_lua_duplicate_records_trailers_and_bodies(self):
        data, paths, manifests = platform_fixture()
        _, _, spans = platform_check(data, paths, manifests)
        start = data.index(b'contest: start /musl/lua_testcode.sh\n')
        finish = data.index(b'\n', spans[2][3]) + 1
        for token in (b'testcase lua date.lua success\n', b'linux-lua: musl exit=0\n',
                      data[start:finish]):
            with self.subTest(token=token):
                bad = data.replace(token, token + token, 1)
                errors, results, _ = platform_check(bad, paths, manifests)
                self.assertTrue(errors)
                self.assertEqual(results['lua', 'musl']['status'], 'failed')

    def test_submission_lua_requires_trailer_and_semantics(self):
        data, paths, manifests = platform_fixture()
        for line in (b'linux-lua: musl exit=0\n',
                     b'linux-lua: musl semantics PASS date file maxmin random round sin sort strings exit\n'):
            with self.subTest(line=line):
                errors, results, _ = platform_check(data.replace(line, b''), paths, manifests)
                self.assertTrue(errors)
                self.assertEqual(results['lua', 'musl']['status'], 'failed')

    def test_submission_lua_actual_launcher_exit_is_separate(self):
        data, paths, manifests = platform_fixture()
        for code in (1, 127, -1):
            with self.subTest(code=code):
                bad = data.replace(b'contest: end /musl/lua_testcode.sh exit=0',
                                   f'contest: end /musl/lua_testcode.sh exit={code}'.encode())
                errors, results, _ = platform_check(bad, paths, manifests)
                result = results['lua', 'musl']
                self.assertTrue(errors)
                self.assertEqual(result['status'], 'failed')
                self.assertEqual(result['shell_exit'], 0)
                self.assertEqual(result['launcher_exit'], code)
                self.assertEqual(result['supplemental_semantics'], 'passed')

    def test_submission_lua_launcher_setup_failure_is_not_semantic_pass(self):
        data, paths, manifests = platform_fixture()
        _, _, spans = platform_check(data, paths, manifests)
        start, end = spans[2][2:]
        bad = (data[:start] + b'linux-lua: musl launcher FAIL stage=alias-conflict\n'
               b'linux-lua: musl exit=255\n' + data[end:])
        bad = bad.replace(b'contest: end /musl/lua_testcode.sh exit=0',
                          b'contest: end /musl/lua_testcode.sh exit=1')
        errors, results, _ = platform_check(bad, paths, manifests)
        self.assertTrue(errors)
        self.assertEqual(results['lua', 'musl']['status'], 'failed')
        self.assertEqual(results['lua', 'musl']['supplemental_semantics'], 'not-run')

    def test_submission_mixed_exact_completion_summary(self):
        data, paths, _ = platform_fixture()
        line = PLATFORM_COMPLETE
        for replacement in (b'', b'contest: complete\n', line + line,
                            line.replace(b'nonzero=0', b'nonzero=1'),
                            line.replace(b'lua-groups=2', b'lua-groups=1'),
                            b'prefix' + line, line.rstrip(b'\n')):
            with self.subTest(replacement=replacement):
                self.assertTrue(contest_contract_errors(data.replace(line, replacement), paths))
        self.assertTrue(contest_contract_errors(line + data.replace(line, b''), paths))

    def test_submission_mixed_requires_group_and_case_order(self):
        data, paths, _ = platform_fixture()
        first = b'#### OS COMP TEST GROUP START busybox-musl ####'
        second = b'#### OS COMP TEST GROUP START lua-musl ####'
        bad = data.replace(first, b'PLACEHOLDER').replace(second, first).replace(b'PLACEHOLDER', second)
        self.assertTrue(contest_contract_errors(bad, paths))
        bad = data.replace(b'contest: end /musl/basic/case0 exit=0\n', b'')
        bad = bad.replace(b'contest: start /musl/basic/case1\n',
                          b'contest: start /musl/basic/case1\ncontest: end /musl/basic/case0 exit=0\n')
        self.assertTrue(contest_contract_errors(bad, paths))

    def test_submission_mixed_malformed_platform_markers_cannot_disappear(self):
        data, paths, manifests = platform_fixture()
        complete = PLATFORM_COMPLETE
        for marker in (b'prefix#### OS COMP TEST GROUP START lua-musl ####\n',
                       b'prefix\r#### OS COMP TEST GROUP START lua-musl ####\n',
                       b'prefix\rcontest: end /musl/lua_testcode.sh exit=1\n',
                       b'contest: end /musl/lua_testcode.sh exit=1 \n',
                       b'contest: end /glibc/busybox_testcode.sh exit=127garbage\n',
                       b'prefixcontest: start /musl/lua_testcode.sh\n',
                       b'contest: start /musl/lua_testcode.sh extra\n',
                       b'contest: end /musl/lua_testcode.sh\n',
                       b'#### OS COMP TEST GROUP START unknown-musl ####\n',
                       b'#### OS COMP TEST GROUP START lua-musl ####',
                       b'contest: end /musl/lua_testcode.sh exit=0'):
            with self.subTest(marker=marker):
                bad = data.replace(complete, marker + complete)
                errors, _, _ = platform_check(bad, paths, manifests)
                self.assertTrue(any('malformed or prefixed platform marker' in error
                                    for error in errors))

    def test_submission_busybox_scope_complete_bodies(self):
        for newline in (b'\n', b'\r\n'):
            data, spans = busybox_scope_fixture(before=b'basic diagnostics\n', newline=newline)
            with self.subTest(newline=newline):
                self.assertEqual(busybox_scope_errors(data, spans), [])

    def test_submission_busybox_scope_extra_cases_at_every_outer_position(self):
        for location in ('before', 'between', 'after'):
            for record in (b'testcase busybox false success\n',
                           b'prefix-without-LFtestcase malformed\n'):
                data, spans = busybox_scope_fixture(**{location: record})
                with self.subTest(location=location, record=record):
                    self.assertTrue(busybox_scope_errors(data, spans))

    def test_submission_busybox_scope_extra_launchers_at_every_outer_position(self):
        for location in ('before', 'between', 'after'):
            for record in (b'linux-suite: musl exit=0\n',
                           b'prefixlinux-suite: glibc semantics false=1 append=pass background=pass reap=pass\n'):
                data, spans = busybox_scope_fixture(**{location: record})
                with self.subTest(location=location, record=record):
                    self.assertTrue(busybox_scope_errors(data, spans))

    def test_submission_busybox_scope_duplicate_trailers_after_both_bodies(self):
        data, spans = busybox_scope_fixture(between=b'linux-suite: musl exit=0\n',
                                           after=b'linux-suite: glibc exit=0\n')
        errors = busybox_scope_errors(data, spans)
        self.assertEqual(len(errors), 2)
        self.assertTrue(all('belongs to 0 bodies' in error for error in errors))

    def test_submission_busybox_scope_overlapping_spans(self):
        data, spans = busybox_scope_fixture()
        errors = busybox_scope_errors(data, spans + [spans[0]])
        self.assertTrue(any('overlapping bodies' in error for error in errors))
        self.assertTrue(any('belongs to 2 bodies' in error for error in errors))

    def test_submission_busybox_scope_missing_or_partial_token_ownership(self):
        data, spans = busybox_scope_fixture()
        self.assertTrue(busybox_scope_errors(data, []))
        token = data.index(b'testcase ')
        partial = [(spans[0][0], token + len(b'testcase ') - 1), spans[1]]
        self.assertTrue(busybox_scope_errors(data, partial))

    def test_submission_execve_exact_output(self):
        good = output('execve', '  I am test_echo.\nexecve success.\n').replace(
            b'END test_execve', b'END main')
        for data in (good, good.replace(b'\n', b'\r\n'),
                     good.replace(b'\n', b'\n\n'), b'loader diagnostic\n' + good):
            with self.subTest(data=data):
                self.assertEqual(execve_output_error(data), '')

    def test_submission_execve_diagnostics_cannot_hide_in_semantic_pass(self):
        for number in (48, 96, 99):
            diagnostic = f'linux syscall {number} not implemented\n'
            for body in (diagnostic + '  I am test_echo.\nexecve success.\n',
                         '  I am test_echo.\n' + diagnostic + 'execve success.\n'):
                data = output('execve', body).replace(b'END test_execve', b'END main')
                with self.subTest(number=number, body=body):
                    self.assertEqual(validate('execve', data)[0], 'passed')
                    self.assertNotEqual(execve_output_error(data), '')

    def test_submission_execve_preserves_whitespace_and_order(self):
        for body in ('I am test_echo.\nexecve success.\n',
                     '  I am test_echo. \nexecve success.\n',
                     '  I am test_echo.\nexecve success. \n',
                     ' \n  I am test_echo.\nexecve success.\n',
                     'execve success.\n  I am test_echo.\n'):
            with self.subTest(body=body):
                self.assertNotEqual(execve_output_error(output('execve', body)), '')

    def test_submission_execve_requires_complete_block(self):
        body = '  I am test_echo.\nexecve success.\n'
        good = output('execve', body)
        for data in (body.encode(), output('wrong', body), output('execve', ''),
                     output('execve', '  I am test_echo.\n'),
                     good[:good.index(b'========== END ')],
                     output('execve', '') + output('later', body)):
            with self.subTest(data=data):
                self.assertNotEqual(execve_output_error(data), '')

    def test_success_on_both_architectures(self):
        for name, body in SUCCESS.items():
            for machine in ('riscv64', 'loongarch64'):
                with self.subTest(name=name, machine=machine):
                    self.assertEqual(validate(name, output(name, body), machine)[0], 'passed')

    def test_serial_crlf(self):
        for name, body in SUCCESS.items():
            with self.subTest(name=name):
                self.assertEqual(validate(name, output(name, body).replace(b'\n', b'\r\n'))[0],
                                 'passed')

    def test_umount_skipped_after_failed_mount(self):
        # This is the official program's exit-0 path, without the ENOSYS log.
        self.assertEqual(validate('umount', output('umount', 'mount return: -38\n'))[0],
                         'validation-failed')

    def test_no_success_from_later_test(self):
        bad = output('umount', 'mount return: -38\n')
        later = output('mount', SUCCESS['umount'])
        self.assertEqual(validate('umount', bad + later)[0], 'validation-failed')

    def test_missing_mmap_content(self):
        for body in ('file len: 27\n', 'file len: 27\nmmap error.\n',
                     SUCCESS['mmap'].replace('Hello, mmap successfully!', 'wrong contents')):
            with self.subTest(body=body):
                self.assertEqual(validate('mmap', output('mmap', body))[0], 'validation-failed')

    def test_wrong_file_size(self):
        for name in ('mmap', 'munmap'):
            with self.subTest(name=name):
                self.assertEqual(validate(name, output(name, SUCCESS[name].replace('27', '270')))[0],
                                 'validation-failed')

    def test_failed_returns_even_with_success_message(self):
        for name in ('mount', 'umount', 'munmap'):
            for value in ('-38', '1', '0123'):
                with self.subTest(name=name, value=value):
                    bad = SUCCESS[name].replace('return: 0', 'return: ' + value)
                    self.assertEqual(validate(name, output(name, bad))[0], 'validation-failed')

    def test_mount_cleanup_must_succeed(self):
        bad = SUCCESS['mount'].replace('umount return: 0', 'umount return: -16')
        self.assertEqual(validate('mount', output('mount', bad))[0], 'validation-failed')

    def test_conflicting_return_evidence_is_rejected(self):
        bad = SUCCESS['umount'] + 'mount return: -16\n'
        self.assertEqual(validate('umount', output('umount', bad))[0], 'validation-failed')

    def test_missing_success_evidence(self):
        for name, body in SUCCESS.items():
            # Each evidence line is necessary, including the success branch.
            for line in body.splitlines():
                if line.startswith('Mounting dev:'):
                    continue
                with self.subTest(name=name, omitted=line):
                    self.assertEqual(validate(name, output(name, body.replace(line + '\n', '')))[0],
                                     'validation-failed')

    def test_wrong_or_missing_markers(self):
        for name, body in SUCCESS.items():
            for data in (body.encode(), output('wrong', body),
                         output(name, body).replace(b'END test_' + name.encode(), b'END test_wrong')):
                with self.subTest(name=name, data=data):
                    self.assertEqual(validate(name, data)[0], 'validation-failed')

    def test_failures_cannot_hide_in_success_output(self):
        for name, body in SUCCESS.items():
            for failure in ('Assert Fatal !', 'usertrap(): unexpected',
                            'linux syscall 40 not implemented', 'mmap error.'):
                with self.subTest(name=name, failure=failure):
                    self.assertEqual(validate(name, output(name, body + failure + '\n'))[0],
                                     'validation-failed')


def replay(archive):
    runs = {
        'riscv64': 'basic-docker-riscv-qemu-cbDQKcG4',
        'loongarch64': 'basic-docker-loongarch-qemu-0DDjB4jY',
    }
    for machine, run in runs.items():
        cases = archive / run / 'cases'
        results = json.loads((cases / 'results.json').read_text())
        counts = Counter()
        retained = 0
        for old in results:
            paths = list(cases.glob(f"{old['libc']}-*-{old['case']}.log"))
            if len(paths) != 1:
                raise AssertionError(f'expected exactly one log for {old}: {paths}')
            status = old['status']
            if old['exit'] == 0:
                status, _ = validate(old['case'], paths[0].read_bytes(), machine)
            if old['status'] == 'passed':
                if status != 'passed':
                    raise AssertionError(f'old passing identity regressed: {machine} {old}')
                retained += 1
            elif status == 'passed':
                raise AssertionError(f'old failing identity became false positive: {machine} {old}')
            if old['case'] == 'umount' and status != 'validation-failed':
                raise AssertionError(f'skipped umount was not rejected: {machine} {old}')
            counts[status] += 1
        expected = {'passed': 54, 'nonzero-exit': 8, 'validation-failed': 2}
        if dict(counts) != expected or retained != 54:
            raise AssertionError(f'unexpected archived baseline: {machine} {counts}')
        print(f'{machine}: 64 archived cases, retained={retained}, {dict(counts)}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--archive', type=Path, help='archived logs/run directory; does not run QEMU')
    args = parser.parse_args()
    result = unittest.TextTestRunner(verbosity=2).run(
        unittest.defaultTestLoader.loadTestsFromTestCase(EvidenceChecks))
    if not result.wasSuccessful():
        raise SystemExit(1)
    if args.archive:
        replay(args.archive)
