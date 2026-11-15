#!/usr/bin/env python3
"""Reject incomplete or misplaced libctest evidence in a mixed platform log."""
import importlib.util
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts' / 'boot'))
import submission

spec = importlib.util.spec_from_file_location('libctest_fixtures', ROOT / 'scripts' / 'test-libctest.py')
fixtures = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fixtures)


class FullSubmission(unittest.TestCase):
    def setUp(self):
        self.fixture = fixtures.FullSuiteProtocol()

    def libctest_body(self, libc='musl', *, exit_code=0):
        path = f'/{libc}/libctest_testcode.sh'
        return (f'contest: start {path}\n'.encode() +
                self.fixture.transcript(libc=libc, native=False) +
                f'contest: end {path} exit={exit_code}\n'.encode())

    def parse_body(self, data, libc='musl'):
        return submission.parse_suite_body(data, 'riscv-qemu', 'libctest', libc,
                                           self.fixture.manifest())

    def contract_transcript(self):
        paths, lines = [], []
        for libc in ('musl', 'glibc'):
            lines.append(f'#### OS COMP TEST GROUP START basic-{libc} ####\n')
            for ordinal in range(32):
                path = f'/{libc}/basic/case{ordinal}'
                paths.append(path)
                lines.extend((f'contest: start {path}\n', f'contest: end {path} exit=0\n'))
            lines.append(f'#### OS COMP TEST GROUP END basic-{libc} ####\n')
        data = ''.join(lines).encode()
        for suite in ('busybox', 'lua'):
            for libc in ('musl', 'glibc'):
                path = f'/{libc}/{suite}_testcode.sh'
                data += (f'contest: start {path}\n'
                         f'#### OS COMP TEST GROUP START {suite}-{libc} ####\n'
                         f'#### OS COMP TEST GROUP END {suite}-{libc} ####\n'
                         f'contest: end {path} exit=0\n').encode()
        data += self.libctest_body('musl') + self.libctest_body('glibc')
        data += b'contest: complete basic=64 busybox-groups=2 lua-groups=2 libctest-groups=2 nonzero=0\n'
        return data, paths

    def test_complete_libctest_body_requires_no_native_diagnostic_parent(self):
        for libc in ('musl', 'glibc'):
            result, raw, spans = self.parse_body(self.libctest_body(libc), libc)
            self.assertEqual(result['status'], 'passed')
            self.assertEqual(result['launcher_exit'], 0)
            self.assertEqual(len(result['rows']), 2)
            self.assertEqual(submission.suite_scope_errors(self.libctest_body(libc), spans), [])
            self.assertNotIn(b'linux-run:', raw)

    def test_launcher_zero_does_not_override_original_body_failure(self):
        data = self.libctest_body().replace(b'Pass!', b'FAIL argv [status 1]', 1)
        result, _, _ = self.parse_body(data)
        self.assertEqual(result['launcher_exit'], 0)
        self.assertEqual(result['rows'][0]['status'], 'failed')
        self.assertNotEqual(result['status'], 'passed')

    def test_launcher_exit_and_duplicate_or_incomplete_bodies_fail(self):
        data = self.libctest_body()
        for changed in (self.libctest_body(exit_code=1), data+data,
                        data.replace(b'contest: end /musl/libctest_testcode.sh exit=0\n', b'')):
            result, _, _ = self.parse_body(changed)
            self.assertNotEqual(result['status'], 'passed')

    def test_complete_platform_contract_includes_both_libctest_groups(self):
        data, paths = self.contract_transcript()
        self.assertEqual(submission.contest_contract_errors(data, paths), [])
        first, second = self.libctest_body('musl'), self.libctest_body('glibc')
        for changed in (data.replace(first, b''), data.replace(first, first+first),
                        data.replace(first+second, second+first),
                        data.replace(b'libctest-groups=2 ', b''),
                        data.replace(b'libctest-groups=2', b'libctest-groups=1'),
                        data.replace(b'GROUP START libctest-musl', b'GROUP START libctest-glibc'),
                        data.replace(b'contest: end /musl/libctest_testcode.sh exit=0',
                                     b'prefix contest: end /musl/libctest_testcode.sh exit=0')):
            self.assertTrue(submission.contest_contract_errors(changed, paths))

    def test_record_scope_rejects_strays_overlap_and_wrong_owner(self):
        data = self.libctest_body()
        _, _, spans = self.parse_body(data)
        self.assertEqual(submission.suite_scope_errors(data, spans), [])
        self.assertTrue(submission.suite_scope_errors(data, spans+spans))
        wrong = [('lua', 'musl', left, right) for _, _, left, right in spans]
        self.assertTrue(submission.suite_scope_errors(data, wrong))
        wrong_libc = [('libctest', 'glibc', left, right) for _, _, left, right in spans]
        self.assertTrue(submission.suite_scope_errors(data, wrong_libc))
        for stray in (b'Pass!\n', b'FAIL argv [status 1]\n',
                      b'========== START entry-static.exe argv ==========\n',
                      b'linux-libctest: suite-end musl suite all status=0\n'):
            self.assertTrue(submission.suite_scope_errors(data+stray, spans))


if __name__ == '__main__':
    unittest.main()
