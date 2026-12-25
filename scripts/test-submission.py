#!/usr/bin/env python3
"""Reject incomplete or misplaced libctest evidence in a mixed platform log."""
import importlib.util
import json
from pathlib import Path
from subprocess import CompletedProcess, TimeoutExpired
import sys
import tempfile
from threading import Barrier
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts' / 'boot'))
import submission
import historical_scores as historical
import libcbench_validate as bench
import iozone_validate as iozone
import lmbench_validate as lmbench
from ltp_runtest import GROUP_BUDGET, batches, expected_tags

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


class ExtraSubmission(unittest.TestCase):
    @staticmethod
    def body(suite, libc, output, exit_code=0, trailer=''):
        path = f'/{libc}/{suite}_testcode.sh'
        return (f'contest: start {path}\n'
                f'#### OS COMP TEST GROUP START {suite}-{libc} ####\n'
                f'{output}'
                f'#### OS COMP TEST GROUP END {suite}-{libc} ####\n'
                f'{trailer}'
                f'contest: end {path} exit={exit_code}\n').encode()

    def test_ltp_preserves_native_timeouts_and_requires_actual_exits(self):
        data = self.body('ltp', 'musl', 'RUN LTP CASE getpid01\nSummary:\npassed 100\n'
                         'FAIL LTP CASE getpid01 : 0\nRUN LTP CASE times03\n'
                         'TIMEOUT LTP CASE times03\nFAIL LTP CASE times03 : 137\n')
        tags = ['getpid01', 'times03']
        result, body, spans = submission.parse_ltp_body(data, 'musl', tags)
        self.assertEqual(result['status'], 'completed-unscored')
        self.assertEqual(result['recorded_exits'], 2)
        self.assertEqual(result['timeouts'], 1)
        self.assertEqual(result['cases'][-1]['exit'], 137)
        self.assertIn(b'Summary:\npassed 100\n', body)
        self.assertEqual(submission.suite_scope_errors(data, spans), [])
        self.assertTrue(submission.suite_scope_errors(data + b'RUN LTP CASE orphan\n', spans))
        pending = data.split(b'FAIL LTP CASE times03 : 137\n')[0]
        result, _, _ = submission.parse_ltp_body(pending, 'musl', tags)
        self.assertEqual(result['recorded_exits'], 1)
        self.assertEqual(result['interrupted'], dict(name='times03', exit=None, timed_out=True))
        for changed in (data.replace(b'times03 : 137', b'times03 : 999'),
                        data.replace(b'FAIL LTP CASE times03 : 137\n', b''),
                        data.replace(b'GROUP END ltp-musl', b'GROUP END ltp-glibc'),
                        data.replace(b'end /musl/ltp_testcode.sh exit=0', b'timeout /musl/ltp_testcode.sh')):
            with self.subTest(changed=changed[-120:]):
                parsed, retained, _ = submission.parse_ltp_body(changed, 'musl', tags)
                self.assertEqual(parsed['status'], 'incomplete')
                self.assertIn(b'RUN LTP CASE times03\n', retained)

    def test_ltp_followup_preserves_original_order_and_budget(self):
        manifest = dict(selected=[], submission_extra=[], submission_syscalls=['clock01', 'write01'],
                        submission_followup=['read01', 'accept01'])
        listing = 'accept01 accept01\nclock01 clock01\nread01 read01\nwrite01 write01\n'
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'ltp.json'
            path.write_text(json.dumps(manifest))
            self.assertEqual(expected_tags(listing, path), ['clock01', 'write01', 'accept01', 'read01'])
        with self.assertRaisesRegex(ValueError, 'duplicate'):
            batches(dict(manifest, submission_followup=['clock01']))
        with self.assertRaisesRegex(ValueError, 'budget'):
            batches(dict(manifest, submission_syscalls=[f'case{i}' for i in range(850)]))
        with self.assertRaisesRegex(ValueError, 'budget'):
            batches(dict(manifest, submission_followup=[f'case{i}' for i in range(850)]))

    def test_ltp_followup_checks_the_declared_runtest_file(self):
        manifest = dict(selected=[], submission_extra=[], submission_syscalls=['read01'],
                        submission_followup=['write01'], submission_runtests={'net.ipv6_lib': ['in6_01']})
        listings = {'syscalls': 'in6_01 other\nwrite01 write01\nread01 read01\n',
                    'net.ipv6_lib': 'in6_01 in6_01\n'}
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'ltp.json'
            path.write_text(json.dumps(manifest))
            self.assertEqual(expected_tags(listings, path), ['read01', 'write01', 'in6_01'])
            for source in ('', 'in6_01 other', listings['net.ipv6_lib'] * 2):
                with self.subTest(source=source), self.assertRaises(ValueError):
                    expected_tags(dict(listings, **{'net.ipv6_lib': source}), path)
            with self.assertRaisesRegex(ValueError, 'missing'):
                expected_tags(listings['syscalls'], path)
        with self.assertRaisesRegex(ValueError, 'duplicate'):
            batches(dict(manifest, submission_runtests={'other': ['read01']}))
        with self.assertRaisesRegex(ValueError, 'source'):
            batches(dict(manifest, submission_runtests={'../elsewhere': ['in6_01']}))

    def test_ltp_selection_matches_kernel_and_launcher(self):
        fields = b'cases=1 selection=' + b'a' * 64
        boot = b'submission: ltp ' + fields + b'\n'
        banner = b'linux-ltp: musl ' + fields + b'\n'
        busybox = self.body('busybox', 'musl', boot.decode())
        body = self.body('ltp', 'musl', 'RUN LTP CASE getpid01\nFAIL LTP CASE getpid01 : 0\n')
        pos = body.index(b'####')

        def parse(header, prefix):
            data = header + busybox + body[:pos] + prefix + body[pos:]
            return submission.parse_ltp_body(data, 'musl', ['getpid01'])[0]['status']

        self.assertEqual(parse(boot, banner), 'completed-unscored')
        for header, prefix in ((boot, b''), (b'', banner), (boot + boot, banner),
                               (boot, banner + banner), (boot, banner.replace(b'musl', b'glibc')),
                               (boot, banner.replace(b'a' * 64, b'b' * 64)),
                               (boot.replace(b'cases=1', b'cases=2'), banner.replace(b'cases=1', b'cases=2'))):
            with self.subTest(header=header, prefix=prefix):
                self.assertEqual(parse(header, prefix), 'incomplete')

    @classmethod
    def cyclic(cls, libc, exit_code=0):
        lines = []
        for index, name in enumerate(submission.CYCLICTEST_CASES):
            if index == 2:
                lines.append('====== start hackbench ======')
            lines.append(f'====== cyclictest {name} begin ======')
            for thread in range(1 if index % 2 == 0 else 8):
                lines.append(f'T: {thread} ( {100 + thread}) P:99 I:{1000 + thread * 500} '
                             'C: 27 Min: 90 Act: 100 Avg: 110 Max: 230')
            lines.append(f'====== cyclictest {name} end: success ======')
        lines.extend(('Signal 2 caught', 'Time: 2.15', '====== kill hackbench: success ======', ''))
        trailer = (f'linux-cyclictest: {libc} shell-raw=0 timeout=0 script-drained={1 - exit_code} '
                   f'recovered={exit_code} cleanup=0\n')
        return cls.body('cyclictest', libc, '\n'.join(lines), exit_code, trailer)

    def test_cyclictest_keeps_failed_cases_separate_from_cleanup(self):
        original = self.cyclic('musl')
        result, _, spans = submission.parse_cyclictest_body(original, 'musl')
        self.assertEqual(result['errors'], [])
        self.assertEqual(result['cleanup']['cleanup'], 0)
        self.assertEqual(submission.suite_scope_errors(original, spans), [])
        self.assertTrue(submission.suite_scope_errors(original + b'====== start hackbench ======\n', spans))
        for changed in (self.cyclic('musl', 1),
                        original.replace(b'cleanup=0', b'cleanup=1'),
                        original.replace(b'P:99', b'P:0', 1),
                        original.replace(b'C: 27', b'C: 0', 1),
                        original.replace(b'Time: 2.15\n', b''),
                        original.replace(b'NO_STRESS_P1 end: success', b'NO_STRESS_P1 end: fail')):
            with self.subTest(changed=changed[-155:]):
                result, _, _ = submission.parse_cyclictest_body(changed, 'musl')
                self.assertTrue(result['complete_group'])
                self.assertTrue(result['errors'])

    def test_cyclictest_accepts_late_hackbench_time_before_cleanup(self):
        original = self.cyclic('musl')
        timing = b'Time: 2.15\n'
        lifecycle = b'linux-cyclictest: musl'
        without_timing = original.replace(timing, b'')
        late = without_timing.replace(lifecycle, timing + lifecycle)
        result, _, _ = submission.parse_cyclictest_body(late, 'musl')
        self.assertEqual(result['status'], 'passed')

        boundary = b'contest: end /musl/cyclictest_testcode.sh'
        after_cleanup = without_timing.replace(boundary, timing + boundary)
        duplicated = late.replace(boundary, timing + boundary)
        for changed in (after_cleanup, duplicated):
            with self.subTest(changed=changed[-155:]):
                result, _, _ = submission.parse_cyclictest_body(changed, 'musl')
                self.assertFalse(result['hackbench_sigint'])
                self.assertEqual(result['status'], 'failed')

    def test_full_release_order_and_accounted_cyclictest_failure(self):
        fixture = FullSubmission()
        fixture.setUp()
        data, paths = fixture.contract_transcript()
        before, summary = data.split(b'contest: complete')
        network = b''.join(self.body(suite, libc, '')
                           for suite in submission.NETWORK_SUITES for libc in submission.LIBCS)
        ltp = b''.join(self.body('ltp', libc, '') + f'contest: ltp {libc} ticks=500\n'.encode()
                       for libc in submission.LIBCS)
        lm = b''.join(LmbenchSubmission.body(libc) for libc in submission.LIBCS)
        cyclic = self.cyclic('musl', 1) + self.cyclic('glibc')
        summary = b'contest: complete' + summary.replace(
            b' nonzero=0', b' iperf-groups=2 netperf-groups=2 ltp-groups=2 lmbench-groups=2 '
            b'cyclictest-groups=2 nonzero=1')
        tail = b'submission: runner exit=1; powering off\n'
        complete = before + network + ltp + lm + cyclic + summary + tail
        opts = dict(lmbench=True, network=True, extra=True)
        self.assertEqual(submission.contest_contract_errors(complete, paths, **opts), [])
        past_deadline = f'ticks={GROUP_BUDGET * submission.TICKS_PER_SECOND + 1}'.encode()
        for changed in (before + network + lm + ltp + cyclic + summary + tail,
                        complete.replace(b'nonzero=1\n', b'nonzero=0\n'),
                        complete.replace(b'ticks=500', past_deadline, 1),
                        complete.replace(b'submission: runner exit=1', b'submission: runner exit=0'),
                        complete.replace(self.cyclic('glibc'), b'')):
            with self.subTest(changed=changed[-165:]):
                self.assertTrue(submission.contest_contract_errors(changed, paths, **opts))


class LmbenchSubmission(unittest.TestCase):
    @staticmethod
    def body(libc):
        path = f'/{libc}/lmbench_testcode.sh'
        lines = [f'contest: start {path}', f'linux-lmbench: {libc} begin=0',
                 f'linux-lmbench: {libc} prepare=0',
                 f'#### OS COMP TEST GROUP START lmbench-{libc} ####', 'latency measurements']
        for label in lmbench.LATENCIES:
            if label == 'Protection fault':
                lines.extend(('usertrap(): unexpected scause 0xf pid=68',
                              '            sepc=0x10018 stval=0x800000'))
            lines.append(f'{label}: 18.0 microseconds')
        lines.extend(('File /var/tmp/XXX write bandwidth: 999 KB/sec',
                      'Pagefaults on /var/tmp/XXX: 16.0 microseconds',
                      '0.524288 23.0', 'file system latency'))
        lines.extend(f'{size}k\t1\t2\t3' for size in lmbench.FS_SIZES)
        lines.extend(('Bandwidth measurements', 'Pipe bandwidth: 8.0 MB/sec'))
        lines.extend(['0.524288 24.0'] * 4)
        lines.extend(('context switch overhead', '"size=32k ovr=8.0'))
        lines.extend(f'{n} 9.0' for n in lmbench.CONTEXTS)
        lines.extend((f'#### OS COMP TEST GROUP END lmbench-{libc} ####',
                      f'linux-lmbench: {libc} shell-raw=0',
                      f'linux-lmbench: {libc} descendants-closed=1',
                      f'linux-lmbench: {libc} cleanup=0',
                      f'contest: end {path} exit=0', f'contest: lmbench {libc} ticks=24999', ''))
        return '\n'.join(lines).encode()

    def test_opt_in_requires_two_groups_and_shutdown_in_order(self):
        fixture = FullSubmission()
        fixture.setUp()
        default, paths = fixture.contract_transcript()
        first, second = self.body('musl'), self.body('glibc')
        before, summary = default.split(b'contest: complete')
        summary = b'contest: complete' + summary.replace(b' nonzero', b' lmbench-groups=2 nonzero')
        data = before + first + second + summary + b'submission: runner exit=0; powering off\n'
        self.assertEqual(submission.contest_contract_errors(default, paths), [])
        self.assertTrue(submission.contest_contract_errors(data, paths))
        self.assertEqual(submission.contest_contract_errors(data, paths, lmbench=True), [])
        for changed in (default, data.replace(first, b''), data.replace(first, first+first),
                        data.replace(first+second, second+first),
                        data.replace(b'contest: lmbench musl ticks=24999\n', b''),
                        data.replace(b'contest: lmbench musl', b'prefix contest: lmbench musl'),
                        data.replace(b'ticks=24999', b'ticks=36001', 1),
                        data.replace(b'lmbench-groups=2 ', b''),
                        data.replace(b'submission: runner exit=0', b'submission: runner exit=2')):
            with self.subTest(changed=changed[-150:]):
                self.assertTrue(submission.contest_contract_errors(changed, paths, lmbench=True))

    def test_lifecycle_scope_and_coverage(self):
        data = self.body('musl')
        manifest = dict(commands=[['./lmbench_all', str(i)] for i in range(1, 25)])

        def parse(raw):
            return submission.parse_suite_body(raw, 'riscv-qemu', 'lmbench', 'musl', manifest)

        result, _, spans = parse(data)
        self.assertEqual(result['errors'], [])
        self.assertEqual(len(result['rows']), 24)
        self.assertEqual(len(result['score_fields']), 36)
        self.assertEqual(result['rows'][-1]['argv'], manifest['commands'][-1])
        self.assertEqual(result['protection_fault_lines'], 2)
        self.assertEqual(result['online_score'], 'not-measured')
        self.assertEqual(submission.suite_scope_errors(data, spans), [])
        self.assertTrue(submission.suite_scope_errors(data+b'linux-lmbench: glibc cleanup=0\n', spans))
        self.assertTrue(submission.suite_scope_errors(data, [('iozone', 'musl', *spans[0][2:])]))
        self.assertTrue(submission.suite_scope_errors(data, [('lmbench', 'glibc', *spans[0][2:])]))
        for changed in (data.replace(b'cleanup=0', b'cleanup=1'),
                        data.replace(b'linux-lmbench: musl cleanup=0\n', b''),
                        data.replace(b'descendants-closed=1', b'descendants-closed=0'),
                        data.replace(b'exit=0\n', b'exit=1\n'),
                        data.replace(b'96 9.0\n', b''), data.replace(b'96 9.0\n', b'96 0.0\n'),
                        data.replace(b'96 9.0\n', b'96 9.0\nextra\n')):
            with self.subTest(changed=changed[-150:]):
                self.assertTrue(parse(changed)[0]['errors'])

    def test_observation_limit_does_not_extend_acceptance_budget(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            for mode, limit, elapsed in ((False, 4200, 10), (True, 11400, 4200),
                                         (True, 11400, 4201)):
                with patch.object(submission.time, 'monotonic', side_effect=(0, elapsed)), \
                        patch.object(submission.subprocess, 'run',
                                     return_value=CompletedProcess(['qemu'], 0)) as run:
                    errors = submission.run_guest(['qemu'], out, 4200, mode)
                self.assertEqual(run.call_args.kwargs['timeout'], limit)
                self.assertEqual(bool(errors), elapsed > 4200)
                report = json.loads((out/'qemu-runtime.json').read_text())
                self.assertEqual(report['qemu_exit'], 0)
                self.assertEqual(report['within_budget'], elapsed <= 4200)
            with patch.object(submission.subprocess, 'run', side_effect=TimeoutExpired(['qemu'], 11400)):
                errors = submission.run_guest(['qemu'], out, 4200, True)
            self.assertIn('QEMU did not shut down before timeout', errors)


class HistoricalScoreTests(unittest.TestCase):
    def test_ltp_pools_architectures_before_capping_each_libc(self):
        cells = {name: dict(status='scored', points=n) for name, n in
                 zip(('glibc-la', 'glibc-rv', 'musl-la', 'musl-rv'), (9000, 3000, 0, 5000))}
        self.assertAlmostEqual(historical.summarize({'ltp': cells})['ltp'], 870.181344747122)
        self.assertEqual(historical.fold_ltp(0), 0)
        self.assertEqual(historical.fold_ltp(10027), 500)

    def test_missing_groups_are_not_zero_or_full_credit(self):
        cells = {'glibc-la': dict(status='missing-group'),
                 'musl-rv': dict(status='scored', points=0),
                 'musl-la': dict(status='scored', points=217),
                 'glibc-rv': dict(status='scored', points=185)}
        scores = historical.summarize({'libctest': cells, 'ltp': cells, 'basic': cells})
        self.assertEqual(scores, {'libctest': 217, 'ltp': None, 'basic': None})


if __name__ == '__main__':
    unittest.main()
