#!/usr/bin/env python3
"""Reject incomplete or misplaced libctest evidence in a mixed platform log."""
import importlib.util
import json
from pathlib import Path
import sys
import tempfile
from threading import Barrier
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts' / 'boot'))
import submission
import libcbench_validate as bench
import iozone_validate as iozone

spec = importlib.util.spec_from_file_location('libctest_fixtures', ROOT / 'scripts' / 'test-libctest.py')
fixtures = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fixtures)
io_spec = importlib.util.spec_from_file_location('iozone_fixtures', ROOT / 'scripts' / 'test-iozone.py')
io_fixtures = importlib.util.module_from_spec(io_spec)
io_spec.loader.exec_module(io_fixtures)


class SubmissionScheduling(unittest.TestCase):
    def test_auto_checks_available_memory_and_parent_cgroup_limits(self):
        with tempfile.TemporaryDirectory() as work, patch.object(
                submission.os, 'sched_getaffinity', return_value={0, 1}):
            proc = Path(work) / 'proc'
            cgroups = Path(work) / 'cgroup'
            (proc / 'self').mkdir(parents=True)
            (cgroups / 'validation').mkdir(parents=True)
            (proc / 'self/cgroup').write_text('0::/validation\n')
            (proc / 'meminfo').write_text('MemAvailable: 8388608 kB\n')
            (cgroups / 'memory.current').write_text(str(1024**3))
            (cgroups / 'memory.max').write_text(str(6 * 1024**3))
            (cgroups / 'memory.high').write_text('max')
            (cgroups / 'cpu.max').write_text('max 100000')
            schedule = lambda: submission.submission_schedule('auto', proc, cgroups)['jobs']
            self.assertEqual(schedule(), 2)
            (cgroups / 'memory.high').write_text(str(4 * 1024**3))
            self.assertEqual(schedule(), 1)
            (cgroups / 'memory.high').write_text('max')
            (cgroups / 'cpu.max').write_text('100000 100000')
            self.assertEqual(schedule(), 1)
            (cgroups / 'cpu.max').write_text('max 100000')
            (proc / 'meminfo').write_text('MemAvailable: 2097152 kB\n')
            self.assertEqual(schedule(), 1)
            (proc / 'meminfo').unlink()
            self.assertEqual(schedule(), 1)

    def test_parallel_runs_both_profiles_and_preserves_failure(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            barrier = Barrier(2, timeout=5)

            def run(profile, disk, out, timeout):
                self.assertEqual(out, root / profile)
                self.assertEqual(disk, root / ('rv.img' if profile == 'riscv-qemu' else 'la.img'))
                self.assertEqual(timeout, 17)
                barrier.wait()
                if profile == 'riscv-qemu':
                    raise OSError('fixture failure')
                return False

            argv = ['submission.py', '--rv-disk', str(root / 'rv.img'),
                    '--la-disk', str(root / 'la.img'), '--logs', work,
                    '--timeout', '17', '--jobs', 'auto']
            with patch.object(submission.sys, 'argv', argv), patch.object(submission.os, 'chdir'), \
                    patch.object(submission, 'submission_schedule', return_value={'jobs': 2}), \
                    patch.object(submission, 'run', side_effect=run):
                self.assertEqual(submission.main(), 1)
            report = json.loads((root / 'schedule.json').read_text())
            self.assertEqual([(r['profile'], r['failed']) for r in report['profiles']],
                             [('riscv-qemu', True), ('loongarch-qemu', False)])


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
        for libc in ('musl', 'glibc'):
            data += LibcbenchProtocol.body(libc)
        for libc in ('musl', 'glibc'):
            data += IozoneSubmission.body(libc)
        data += b'contest: complete basic=64 busybox-groups=2 lua-groups=2 libctest-groups=2 libcbench-groups=2 iozone-groups=2 nonzero=0\n'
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


class LibcbenchProtocol(unittest.TestCase):
    @staticmethod
    def transcript(libc='musl'):
        lines = [f'linux-libcbench: begin {libc} script=libcbench_testcode.sh cwd=/{libc} path=/{libc} device=/dev/vda3 mount=/tmp',
                 f'linux-libcbench: prepare {libc} status=ok',
                 f'#### OS COMP TEST GROUP START libcbench-{libc} ####']
        for label in bench.LABELS:
            lines.extend((label, '  time: 0.001234567, virt: 0, res: 0, dirty: 0', ''))
        lines.extend((f'#### OS COMP TEST GROUP END libcbench-{libc} ####',
                      f'linux-libcbench: shell {libc} raw=0 exit=0',
                      f'linux-libcbench: lifecycle {libc} status=closed',
                      f'linux-libcbench: cleanup {libc} status=ok',
                      f'linux-libcbench: end {libc} status=0', ''))
        return '\n'.join(lines).encode()

    @staticmethod
    def body(libc='musl'):
        path = f'/{libc}/libcbench_testcode.sh'
        return f'contest: start {path}\n'.encode() + LibcbenchProtocol.transcript(libc) + f'contest: end {path} exit=0\n'.encode()

    def parse(self, data):
        return bench.parse_transcript(data, 'riscv-qemu', 'musl', dict(labels=bench.LABELS))

    def test_complete_output_does_not_claim_work_volume_or_smaps(self):
        row = self.parse(self.transcript())
        self.assertEqual(row['errors'], [])
        self.assertEqual(len(row['rows']), 27)
        self.assertEqual(row['workload_semantics'], 'requires-separate-diagnostic-evidence')
        self.assertEqual(row['memory_statistics'], 'unavailable-smaps-unsupported')
        data=self.body()
        result,_,spans=submission.parse_suite_body(data,'riscv-qemu','libcbench','musl',dict(labels=bench.LABELS))
        self.assertEqual(result['errors'], [])
        self.assertEqual(submission.suite_scope_errors(data,spans), [])

    def test_incomplete_reordered_duplicate_and_foreign_output_rejected(self):
        data=self.transcript()
        a,b=[label.encode() for label in bench.LABELS[:2]]
        for changed in (data.replace(a,b),data.replace(a,b'prefix '+a),
                        data.replace(a+b'\n',b''),data.replace(a,a+b'\n'+a),
                        data.replace(b'START libcbench-musl',b'START libcbench-glibc'),
                        data.replace(b'0.001234567',b'0.000000000',1),
                        data.replace(b'0.001234567',b'nan',1),
                        data.replace(b'status=closed',b'status=deferred'),
                        data.replace(b'cleanup musl status=ok',b'cleanup musl status=failed'),
                        data.replace(b'raw=0 exit=0',b'raw=256 exit=1'),
                        data+b'linux-libcbench: end musl status=0\n',data[:-1]):
            with self.subTest(changed=changed[-120:]):
                self.assertTrue(self.parse(changed)['errors'])

    def test_default_contract_requires_both_bench_groups_and_summary(self):
        fixture=FullSubmission();fixture.setUp()
        data,paths=fixture.contract_transcript()
        self.assertEqual(submission.contest_contract_errors(data,paths), [])
        first,second=self.body('musl'),self.body('glibc')
        for changed in (data.replace(first,b''),data.replace(first,first+first),
                        data.replace(first+second,second+first),
                        data.replace(b'libcbench-groups=2',b'libcbench-groups=1')):
            self.assertTrue(submission.contest_contract_errors(changed,paths))

    def test_mixed_scope_rejects_strays_and_wrong_owners(self):
        data=self.body()
        _,_,spans=submission.parse_suite_body(data,'riscv-qemu','libcbench','musl',dict(labels=bench.LABELS))
        for stray in (b'b_stdio_putcgetc (0)\n',b'  time: 0.100000000, virt: 0, res: 0, dirty: 0\n',
                      b'linux-libcbench: end musl status=0\n',b'prefix b_malloc_sparse (0)\n',
                      b'prefix   time: 0.100000000, virt: 0, res: 0, dirty: 0\n'):
            self.assertTrue(submission.suite_scope_errors(data+stray,spans))
        self.assertTrue(submission.suite_scope_errors(data,[('lua','musl',a,b) for _,_,a,b in spans]))
        self.assertTrue(submission.suite_scope_errors(data,[('libcbench','glibc',a,b) for _,_,a,b in spans]))


class IozoneSubmission(unittest.TestCase):
    @staticmethod
    def body(libc='musl'):
        path = f'/{libc}/iozone_testcode.sh'
        return (f'contest: start {path}\n'.encode() + io_fixtures.IozoneProtocol.transcript(libc) +
                f'contest: end {path} exit=0\n'.encode())

    def test_complete_contract_requires_both_iozone_groups_in_order(self):
        fixture = FullSubmission(); fixture.setUp()
        data, paths = fixture.contract_transcript()
        self.assertEqual(submission.contest_contract_errors(data, paths), [])
        first, second = self.body('musl'), self.body('glibc')
        for changed in (data.replace(first, b''), data.replace(first, first + first),
                        data.replace(first + second, second + first),
                        data.replace(b'iozone-groups=2', b'iozone-groups=1'),
                        data.replace(b'GROUP END iozone-musl', b'GROUP END iozone-glibc')):
            self.assertTrue(submission.contest_contract_errors(changed, paths))

    def test_unsupported_survives_successful_launcher_and_scope_validation(self):
        for libc in ('musl', 'glibc'):
            data = self.body(libc)
            result, _, spans = submission.parse_suite_body(data, 'riscv-qemu', 'iozone', libc,
                                                           dict(commands=iozone.COMMANDS))
            self.assertEqual(result['harness_status'], 'passed')
            self.assertEqual(result['launcher_exit'], 0)
            self.assertEqual(result['status'], 'unsupported')
            self.assertEqual(result['supported_output_completed'], 7)
            self.assertEqual(submission.suite_scope_errors(data, spans), [])


if __name__ == '__main__':
    unittest.main()
