#!/usr/bin/env python3
"""Original libctest runner protocol and manifest rejection tests."""
import importlib.util
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts' / 'boot'))
spec = importlib.util.spec_from_file_location('libctest', ROOT / 'scripts' / 'boot' / 'libctest.py')
libctest = importlib.util.module_from_spec(spec)
spec.loader.exec_module(libctest)


class RunnerProtocol(unittest.TestCase):
    def transcript(self, mode='static', case='argv', body='Pass!\n', exit_code=1):
        return (f'linux_run /basic_prep /musl/runtest.exe -w entry-{mode}.exe {case}\n'
                f'========== START entry-{mode}.exe {case} ==========\n'
                f'{body}'
                f'========== END entry-{mode}.exe {case} ==========\n'
                f'linux-run: /basic_prep exit={exit_code}\n$ ').encode()

    def parse(self, data, mode='static', case='argv'):
        row = dict(ordinal=1, case=case, raw_command=f'./runtest.exe -w entry-{mode}.exe {case}',
                   entry=f'entry-{mode}.exe')
        return libctest.parse_transcript(data, 'riscv-qemu', 'musl', mode, row)

    def rejects(self, data):
        self.assertNotEqual(self.parse(data)['status'], 'passed')

    def test_original_success_returns_one(self):
        row = self.parse(self.transcript())
        self.assertEqual(row['status'], 'passed')
        self.assertEqual(row['runner_exit'], 1)
        self.assertIsNone(row['body_raw_exit'])
        self.assertEqual(row['reference_scoring'], 'not-run')

    def test_zero_exit_is_not_original_protocol(self):
        self.rejects(self.transcript(exit_code=0))

    def test_failed_body_retains_runner_exit_one(self):
        row = self.parse(self.transcript(body='FAIL argv [status 1]\n'))
        self.assertEqual(row['body_status'], 'failed')
        self.assertEqual(row['runner_judgement'], 'failed')
        self.assertEqual(row['runner_exit'], 1)
        self.assertEqual(row['failure_records'][0]['reason'], 'status 1')

    def test_setup_error_with_pass_is_not_complete_success(self):
        row = self.parse(self.transcript(body='src/common/setrlim.c:11: getrlimit 3: Function not implemented\nPass!\n'))
        self.assertEqual(row['body_status'], 'passed')
        self.assertEqual(row['status'], 'setup-blocked')
        self.assertEqual(row['common_blocker'], 'runner-setup-rlimit')
        self.assertEqual(len(row['setup_diagnostics']), 1)

    def test_setup_error_before_start_is_preserved(self):
        row = self.parse(b'src/common/setrlim.c:11: getrlimit 3: bad\n' + self.transcript())
        self.assertEqual(row['status'], 'setup-blocked')

    def test_sigtimedwait_is_shared_blocker(self):
        row = self.parse(self.transcript(body='linux syscall 137 not implemented\n'
                         'src/common/runtest.c:82: argv sigtimedwait failed: Function not implemented\n'
                         'FAIL argv [signal Killed]\n'))
        self.assertEqual(row['common_blocker'], 'runner-signal-wait')
        self.assertEqual(row['unimplemented_syscalls'], [137])
        self.assertEqual(row['body_status'], 'not-established')
        self.assertEqual(row['runner_judgement'], 'failed')

    def test_optional_libc_probe_is_observed_not_masked(self):
        row = self.parse(b'linux syscall 278 not implemented a0=0x123\n' + self.transcript())
        self.assertEqual(row['status'], 'passed')
        self.assertEqual(row['unimplemented_syscalls'], [278])

    def test_kernel_interleaving_does_not_hide_runner_diagnostic(self):
        row = self.parse(self.transcript(body='src/colinux syscall 99 not implemented\n'
                         'linux syscall 137 not implemented\n'
                         'mmon/runtest.c:82: argv sigtimedwait failed: Function not implemented\n'
                         'FAIL argv [signal Killed]\n'))
        self.assertEqual(row['common_blocker'], 'runner-signal-wait')
        self.assertEqual(row['body_status'], 'not-established')
        self.assertIn('mmon/runtest.c:82: argv sigtimedwait failed: Function not implemented',
                      [item['text'] for item in row['setup_diagnostics']])
        self.assertEqual(row['diagnostic_fragments'][0]['rawline'],
                         'src/colinux syscall 99 not implemented')

    def test_every_byte_kernel_interruption_of_source_errors_is_rejected(self):
        kernel = 'linux syscall 99 not implemented a0=0x123 a1=0x456\n'
        diagnostics = (
            'src/common/setrlim.c:11: getrlimit 3: Function not implemented\n',
            'src/common/setrlim.c:21: setrlimit(3, 102400): Function not implemented\n',
            'src/common/runtest.c:29: entry-dynamic.exe exec failed: No such file or directory\n',
            'src/common/runtest.c:82: argv sigtimedwait failed: Function not implemented\n',
            'src/functional/argv.c:10: wrong argument\n',
        )
        for diagnostic in diagnostics:
            for offset in range(1, len(diagnostic.rstrip('\n'))):
                with self.subTest(diagnostic=diagnostic, offset=offset):
                    interrupted = diagnostic[:offset] + kernel + diagnostic[offset:]
                    row = self.parse(self.transcript(body=interrupted + 'Pass!\n'))
                    self.assertNotEqual(row['status'], 'passed')
                    self.assertEqual(row['body_status'], 'not-established')
                    self.assertTrue(row['diagnostic_fragments'])
                    self.assertEqual(row['runner_judgement'], 'passed')
                    self.assertIn(diagnostic[:offset] + kernel.rstrip('\n'),
                                  [item['rawline'] for item in row['diagnostic_fragments']])

    def test_partial_or_malformed_source_prefix_is_not_ignored(self):
        diagnostics = ('src/common/setrlim.c:garbled: getrlimit 3: failed',
                       'src/common/setrlim.c:11', 'src/common/setr',
                       'src/functional/argv.c: wrong argument',
                       'src/functional/argv.c:10', 'src/functional/ar',
                       'functional/argv.c: wrong argument', 'src/',
                       'prefixsrc/common/setrlim.c:bad: getrlimit 3: failed',
                       'prefixsrc/functional/argv.c:10: wrong argument')
        for diagnostic in diagnostics:
            with self.subTest(diagnostic=diagnostic):
                row = self.parse(self.transcript(body=diagnostic + '\nPass!\n'))
                self.assertNotEqual(row['status'], 'passed')
                self.assertEqual(row['body_status'], 'not-established')
                self.assertEqual(row['diagnostic_fragments'][0]['rawline'], diagnostic)

    def test_setup_semantics_do_not_require_filename_or_line_number(self):
        diagnostics = ('getrlimit 3: Function not implemented',
                       'setrlimit(3, 102400): Invalid argument',
                       'entry-dynamic.exe exec failed: No such file or directory',
                       'argv sigtimedwait failed: Function not implemented',
                       'argv fork failed: Resource temporarily unavailable',
                       'argv waitpid failed: No child processes',
                       'argv kill failed: No such process',
                       'entry-dynamic.exe: error while loading shared libraries: libm.so.6')
        for diagnostic in diagnostics:
            with self.subTest(diagnostic=diagnostic):
                row = self.parse(self.transcript(body=diagnostic + '\nPass!\n'))
                self.assertEqual(row['status'], 'setup-blocked')
                self.assertEqual(row['body_status'], 'passed')
                self.assertEqual(row['setup_diagnostics'][0]['text'], diagnostic)

    def test_kernel_lines_at_diagnostic_boundaries_still_reject_error(self):
        kernel = 'linux syscall 99 not implemented a0=0x123\n'
        diagnostic = 'src/common/setrlim.c:11: getrlimit 3: Function not implemented\n'
        for body in (kernel + diagnostic, diagnostic + kernel):
            row = self.parse(self.transcript(body=body + 'Pass!\n'))
            self.assertEqual(row['status'], 'setup-blocked')
            self.assertEqual(row['body_status'], 'passed')
            self.assertEqual(row['diagnostic_fragments'], [])

    def test_standalone_optional_kernel_probes_keep_valid_protocol(self):
        body = 'linux syscall 99 not implemented a0=0x123 a1=0x456\nPass!\n'
        row = self.parse(self.transcript(body=body))
        self.assertEqual(row['status'], 'passed')
        self.assertEqual(row['diagnostic_fragments'], [])
        self.assertEqual(row['setup_diagnostics'], [])

    def test_body_source_error_blocks_pass(self):
        self.rejects(self.transcript(body='src/functional/argv.c:10: wrong argument\nPass!\n'))

    def test_crlf_is_valid(self):
        self.assertEqual(self.parse(self.transcript().replace(b'\n', b'\r\n'))['status'], 'passed')

    def test_isolated_cr_cannot_create_a_record(self):
        self.rejects(self.transcript().replace(b'Pass!', b'x\rPass!'))

    def test_prefix_or_suffix_cannot_create_pass(self):
        for replacement in (b'xPass!', b'Pass!x', b' Pass!', b'Pass! ', b'Pass!\t', b'Pass!\rPass!'):
            with self.subTest(replacement=replacement):
                self.rejects(self.transcript().replace(b'Pass!', replacement))

    def test_missing_or_duplicate_records(self):
        valid = self.transcript()
        for token in (b'Pass!\n', b'========== START entry-static.exe argv ==========\n',
                      b'========== END entry-static.exe argv ==========\n', b'linux-run: /basic_prep exit=1\n'):
            with self.subTest(token=token):
                self.rejects(valid.replace(token, b''))
                self.rejects(valid.replace(token, token * 2))

    def test_wrong_case_or_mode_marker(self):
        for token, replacement in ((b'START entry-static.exe argv', b'START entry-static.exe env'),
                                   (b'END entry-static.exe argv', b'END entry-dynamic.exe argv')):
            self.rejects(self.transcript().replace(token, replacement))

    def test_prefixed_duplicate_marker_is_rejected(self):
        self.rejects(self.transcript() + b'prefix========== START entry-static.exe argv ==========\n')

    def test_truncated_extra_marker_is_rejected(self):
        self.rejects(self.transcript() + b'===== START entry-static.exe argv ===\n')

    def test_pass_outside_group_is_rejected(self):
        valid = self.transcript(body='')
        self.rejects(b'Pass!\n' + valid)
        self.rejects(valid + b'Pass!\n')

    def test_contradictory_foreign_or_outside_failure(self):
        for extra in (b'FAIL argv [status 1]\n', b'FAIL env [status 1]\n', b'prefixFAIL argv [status 1]\n', b'FAIL'):
            with self.subTest(extra=extra):
                self.rejects(self.transcript() + extra)

    def test_malformed_and_foreign_parent_records(self):
        for replacement in (b'linux-run: /other exit=1', b'prefixlinux-run: /basic_prep exit=1',
                            b'linux-run: /basic_prep exit=1 extra', b'linux-run: /basic_prep exit=oops'):
            self.rejects(self.transcript().replace(b'linux-run: /basic_prep exit=1', replacement))

    def test_parent_before_end(self):
        valid = self.transcript()
        end = b'========== END entry-static.exe argv ==========\n'
        parent = b'linux-run: /basic_prep exit=1\n'
        self.rejects(valid.replace(end + parent, parent + end))

    def test_incomplete_parent(self):
        self.rejects(self.transcript().replace(b'exit=1\n$ ', b'exit=1'))

    def test_bare_cr_at_eof_is_not_a_crlf_terminator(self):
        for suffix in (b'\r', b'extra\r', b'\r\r'):
            with self.subTest(suffix=suffix):
                self.rejects(self.transcript() + suffix)

    def test_guest_fault_blocks_pass(self):
        for line in (b'panic: unexpected\n', b'BOOT-FAIL: missing cpu\n', b'usertrap(): cause=12\n'):
            self.rejects(line + self.transcript())

    def test_control_and_invalid_utf8(self):
        for byte in (b'\0', b'\xff', b'\r'):
            self.rejects(byte + self.transcript())

    def test_dynamic_startup_127_is_not_full_collection(self):
        row = self.parse(self.transcript(mode='dynamic', body='FAIL argv [status 127]\n'), mode='dynamic')
        self.assertEqual(row['status'], 'failed')
        self.assertEqual(row['common_blocker'], 'dynamic-entry-startup-127-unresolved')

    def test_ordinary_assert_failure_does_not_claim_common_blocker(self):
        row = self.parse(self.transcript(body='FAIL argv [status 1]\n'))
        self.assertIsNone(row['common_blocker'])

    def test_not_run_is_neither_pass_nor_failure(self):
        row = libctest.not_run('riscv-qemu', 'musl', 'static', {'case': 'env'}, 'runner-signal-wait')
        self.assertEqual(row['status'], 'not-run')
        self.assertEqual(row['body_status'], 'not-run')
        self.assertIsNone(row['runner_exit'])


class OriginalManifest(unittest.TestCase):
    def manifest(self, mode='static'):
        return ''.join(f'./runtest.exe -w entry-{mode}.exe {name}\n' for name in libctest.CASES).encode()

    def test_identity_and_order(self):
        for mode in libctest.MODES:
            rows = libctest.manifest_rows(self.manifest(mode), mode)
            self.assertEqual(tuple(row['case'] for row in rows), libctest.CASES)
            self.assertEqual([row['ordinal'] for row in rows], [1, 2, 3, 4, 5])

    def test_original_ordinal_counts_unselected_cases(self):
        text = self.manifest().replace(b'entry-static.exe clock_gettime', b'entry-static.exe basename\n./runtest.exe -w entry-static.exe clock_gettime')
        self.assertEqual(libctest.manifest_rows(text, 'static')[1]['ordinal'], 3)

    def test_missing_duplicate_or_reordered_selected(self):
        lines = self.manifest().splitlines(keepends=True)
        for data in (b''.join(lines[1:]), b''.join(lines + lines[:1]), b''.join(lines[::-1])):
            with self.assertRaises(ValueError):
                libctest.manifest_rows(data, 'static')

    def test_malformed_line_or_bad_bytes(self):
        valid = self.manifest()
        for data in (valid[:-1], valid.replace(b'\n', b'\r\n'), valid + b'\0\n',
                     valid.replace(b'-w entry-static', b'-w entry-dynamic'),
                     valid.replace(b' argv\n', b' argv extra\n'), b'echo PASS\n' + valid):
            with self.subTest(data=data), self.assertRaises(ValueError):
                libctest.manifest_rows(data, 'static')


if __name__ == '__main__':
    unittest.main()
