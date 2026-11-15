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


class LauncherProtocol(unittest.TestCase):
    def transcript(self, profile='riscv-qemu', libc='musl', mode='static', case='argv',
                   body='Pass!\n', borrowed=False):
        identity = f'{libc} {mode} {case}'
        alias = libctest.ALIASES[profile] if (libc, mode) == ('musl', 'dynamic') else 'none'
        if alias == 'none':
            objects = ('dir=none dir_dev=0 dir_ino=0 dir_type=0 '
                       'link=none link_dev=0 link_ino=0 link_type=0 target=none')
        else:
            owner = 'borrowed' if borrowed else 'new'
            objects = (f'dir={owner} dir_dev=1 dir_ino=7 dir_type=16384 '
                       f'link={owner} link_dev=1 link_ino=8 link_type=40960 target=/musl/lib/libc.so')
        return (f'linux_run /linux_libctest {identity}\n'
                f'linux-libctest: begin {identity} env={libctest.launch_environment(libc, mode)} alias={alias}\n'
                f'linux-libctest: prepare {identity} status=ok {objects} tmp=new tmp_dev=1 tmp_ino=9 tmp_type=16384\n'
                f'linux-libctest: lifetime {identity} writer=4 cloexec=0\n'
                f'========== START entry-{mode}.exe {case} ==========\n{body}'
                f'========== END entry-{mode}.exe {case} ==========\n'
                f'linux-libctest: runner {identity} raw=256 exit=1\n'
                f'linux-libctest: cleanup {identity} status=ok children=closed\n'
                f'linux-libctest: end {identity} status=0\n'
                'linux-run: /linux_libctest exit=0\n$ ').encode()

    def parse(self, data, profile='riscv-qemu', libc='musl', mode='static', case='argv'):
        row = dict(ordinal=1, case=case, raw_command=f'./runtest.exe -w entry-{mode}.exe {case}',
                   entry=f'entry-{mode}.exe')
        return libctest.parse_transcript(data, profile, libc, mode, row, launcher=True)

    def rejects(self, data, **identity):
        result = self.parse(data, **identity)
        self.assertNotEqual(result['status'], 'passed')
        return result

    def test_all_selected_identities_and_environments(self):
        for profile in libctest.ALIASES:
            for libc in libctest.LIBCS:
                for mode in libctest.MODES:
                    for case in libctest.CASES:
                        identity = dict(profile=profile, libc=libc, mode=mode, case=case)
                        with self.subTest(**identity):
                            result = self.parse(self.transcript(**identity), **identity)
                            self.assertEqual(result['status'], 'passed')
                            self.assertEqual(result['runner_exit'], 1)
                            self.assertEqual(result['runner_raw_status'], 256)
                            self.assertEqual(result['launcher_exit'], 0)
                            self.assertIsNone(result['body_raw_exit'])

    def test_borrowed_alias_is_valid(self):
        result = self.parse(self.transcript(mode='dynamic', borrowed=True), mode='dynamic')
        self.assertEqual(result['status'], 'passed')

    def test_original_body_failure_stays_failed_with_successful_cleanup(self):
        result = self.parse(self.transcript(body='FAIL argv [status 1]\n'))
        self.assertEqual(result['status'], 'failed')
        self.assertEqual(result['body_status'], 'failed')
        self.assertEqual(result['runner_exit'], 1)
        self.assertEqual(result['launcher_exit'], 0)

    def test_setup_failure_never_becomes_pass(self):
        result = self.parse(self.transcript(body='getrlimit 3: Function not implemented\nPass!\n'))
        self.assertEqual(result['status'], 'setup-blocked')

    def test_each_lifecycle_record_must_be_unique_and_complete(self):
        valid = self.transcript()
        for line in valid.splitlines(keepends=True):
            if line.startswith(b'linux-libctest: '):
                with self.subTest(line=line):
                    self.rejects(valid.replace(line, b''))
                    self.rejects(valid.replace(line, line * 2))
                    self.rejects(valid.replace(line, b'prefix' + line))
                    self.rejects(valid.replace(line, line.rstrip(b'\n') + b' extra\n'))

    def test_wrong_identity_or_foreign_records_are_rejected(self):
        valid = self.transcript()
        for replacement in (b'glibc static argv', b'musl dynamic argv', b'musl static env'):
            self.rejects(valid.replace(b'begin musl static argv', b'begin ' + replacement))
        self.rejects(valid + b'linux-libctest: end musl static env status=0\n')

    def test_glibc_dynamic_library_environment_is_required(self):
        valid = self.transcript(libc='glibc', mode='dynamic')
        for value in (b'empty', b'LD_LIBRARY_PATH=/musl/lib', b'LD_LIBRARY_PATH=/glibc/lib:'):
            self.rejects(valid.replace(b'LD_LIBRARY_PATH=/glibc/lib', value), libc='glibc', mode='dynamic')

    def test_musl_interpreter_path_is_architecture_specific(self):
        for profile in libctest.ALIASES:
            valid = self.transcript(profile=profile, mode='dynamic')
            for value in (b'none', b'/lib/ld-musl-riscv64.so.1', b'/lib64/not-this-interpreter'):
                self.rejects(valid.replace(libctest.ALIASES[profile].encode(), value),
                             profile=profile, mode='dynamic')

    def test_invalid_ownership_identity_type_or_target(self):
        valid = self.transcript(mode='dynamic')
        for before, after in ((b'dir=new', b'dir=none'), (b'link=new', b'link=none'),
                              (b'link=new', b'link=borrowed'), (b'dir_ino=7', b'dir_ino=0'),
                              (b'link_ino=8', b'link_ino=0'), (b'dir_type=16384', b'dir_type=40960'),
                              (b'link_type=40960', b'link_type=32768'),
                              (b'target=/musl/lib/libc.so', b'target=/glibc/lib/libc.so')):
            with self.subTest(before=before, after=after):
                self.rejects(valid.replace(before, after), mode='dynamic')

    def test_alias_free_launch_cannot_claim_created_objects(self):
        valid = self.transcript()
        for before, after in ((b'dir=none', b'dir=new'), (b'link=none', b'link=borrowed'),
                              (b'dir_ino=0', b'dir_ino=7'), (b'target=none', b'target=/musl/lib/libc.so')):
            self.rejects(valid.replace(before, after))

    def test_temporary_directory_is_real_and_identity_bound(self):
        valid = self.transcript()
        self.assertEqual(self.parse(valid.replace(b'tmp=new', b'tmp=borrowed'))['status'], 'passed')
        for before, after in ((b'tmp=new', b'tmp=none'), (b'tmp_ino=9', b'tmp_ino=0'),
                              (b'tmp_type=16384', b'tmp_type=40960'), (b'tmp_type=16384', b'tmp_type=32768')):
            self.rejects(valid.replace(before, after))

    def test_real_non_cloexec_inherited_writer_is_required(self):
        valid = self.transcript()
        for before, after in ((b'writer=4', b'writer=-1'), (b'writer=4', b'writer=0'),
                              (b'writer=4', b'writer=2'), (b'writer=4', b'writer=2147483648'),
                              (b'cloexec=0', b'cloexec=1'), (b'cloexec=0', b'cloexec=-1')):
            self.rejects(valid.replace(before, after))

    def test_raw_and_decoded_status_must_both_match_original_runner(self):
        valid = self.transcript()
        for value in (b'raw=0 exit=0', b'raw=512 exit=2', b'raw=11 exit=139',
                      b'raw=256 exit=0', b'raw=-1 exit=255', b'raw=65792 exit=1'):
            self.rejects(valid.replace(b'raw=256 exit=1', value))

    def test_cleanup_and_pipe_eof_cannot_be_skipped(self):
        valid = self.transcript()
        for value in (b'status=deferred children=deferred', b'status=failed children=closed',
                      b'status=ok children=not-started', b'status=ok children=deferred'):
            self.rejects(valid.replace(b'status=ok children=closed', value))

    def test_end_and_native_parent_status_must_be_zero(self):
        self.rejects(self.transcript().replace(b'argv status=0', b'argv status=1'))
        self.rejects(self.transcript().replace(b'/linux_libctest exit=0', b'/linux_libctest exit=1'))

    def test_record_order_is_bound_to_original_start_end(self):
        valid = self.transcript()
        lines = valid.splitlines(keepends=True)
        for left, right in ((1, 2), (2, 3), (3, 4), (6, 7), (7, 8), (8, 9), (9, 10)):
            changed = list(lines)
            changed[left], changed[right] = changed[right], changed[left]
            self.rejects(b''.join(changed))

    def test_launcher_error_with_pass_is_still_failure(self):
        valid = self.transcript()
        error = b'linux-libctest: error musl static argv stage=cleanup-identity rc=-17\n'
        result = self.rejects(valid.replace(b'linux-libctest: cleanup', error + b'linux-libctest: cleanup'))
        self.assertTrue(result['setup_diagnostics'])

    def test_launcher_fragments_and_control_characters_are_rejected(self):
        valid = self.transcript()
        for suffix in (b'linux-libctest\n', b'linux-libctest: end\n', b'linux-libctest: end\r', b'\r'):
            self.rejects(valid + suffix)
        line = b'linux-libctest: cleanup musl static argv status=ok children=closed'
        for offset in range(1, len(line)):
            interrupted = line[:offset] + b'linux syscall 99 not implemented\n' + line[offset:]
            self.rejects(valid.replace(line, interrupted))

    def test_baseline_rejects_optional_launcher_protocol(self):
        data = self.transcript()
        result = RunnerProtocol().parse(data)
        self.assertNotEqual(result['status'], 'passed')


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


class FullSuiteProtocol(unittest.TestCase):
    def manifest(self):
        return {'commands': {mode: libctest.manifest_rows(
            f'./runtest.exe -w entry-{mode}.exe argv\n'.encode(), mode, full=True)
            for mode in libctest.MODES}}

    def transcript(self, *, native=True, libc='musl'):
        alias = '/lib/ld-musl-riscv64-sf.so.1' if libc == 'musl' else 'none'
        objects = ('dir=new dir_dev=1 dir_ino=11 dir_type=16384 '
                   'link=new link_dev=1 link_ino=12 link_type=40960 target=/musl/lib/libc.so'
                   if libc == 'musl' else
                   'dir=none dir_dev=0 dir_ino=0 dir_type=0 '
                   'link=none link_dev=0 link_ino=0 link_type=0 target=none')
        begin = (f'linux-libctest: suite-begin {libc} suite all script=libctest_testcode.sh '
                 f'path=/{libc}/bin:/{libc} library_path=/{libc}/lib alias={alias} '
                 f'dispatcher=/{libc}/busybox applet=ash\n'
                 f'linux-libctest: prepare {libc} suite all status=ok {objects} '
                 'tmp=new tmp_dev=1 tmp_ino=13 tmp_type=16384\n'
                 f'linux-libctest: suite-interpreter {libc} suite all status=ok path=/bin/sh target=/{libc}/busybox '
                 'dir=new dir_dev=1 dir_ino=14 dir_type=16384 link=new link_dev=1 link_ino=15 link_type=40960\n'
                 f'#### OS COMP TEST GROUP START libctest-{libc} ####\n')
        bodies = ''.join(f'========== START entry-{mode}.exe argv ==========\nPass!\n'
                         f'========== END entry-{mode}.exe argv ==========\n'
                         for mode in libctest.MODES)
        trailer = (f'#### OS COMP TEST GROUP END libctest-{libc} ####\n'
                   f'linux-libctest: suite-shell {libc} suite all raw=0 exit=0\n'
                   f'linux-libctest: suite-lifecycle {libc} suite all status=closed\n'
                   f'linux-libctest: suite-cleanup {libc} suite all status=ok\n'
                   f'linux-libctest: suite-end {libc} suite all status=0\n')
        return (begin+bodies+trailer+('linux-run: /linux_libctest exit=0\n$ ' if native else '')).encode()

    def parse(self, data, *, native=True, libc='musl'):
        return libctest.parse_suite_transcript(data, 'riscv-qemu', libc, self.manifest(),
                                               require_native=native)

    def test_complete_original_script_has_no_invented_case_exit(self):
        for libc in libctest.LIBCS:
            for native in (True, False):
                for newline in (b'\n', b'\r\n'):
                    result = self.parse(self.transcript(libc=libc, native=native).replace(b'\n', newline),
                                        libc=libc, native=native)
                    self.assertEqual(result['errors'], [])
                    self.assertEqual(result['status'], 'passed')
                    self.assertEqual(len(result['rows']), 2)
                    self.assertTrue(all(row['runner_exit'] is None for row in result['rows']))
                    self.assertTrue(all(row['native_exit_collection'] == 'not-collected-in-original-script'
                                        for row in result['rows']))

    def test_full_manifest_retains_unselected_original_cases(self):
        data = b'./runtest.exe -w entry-static.exe basename\n./runtest.exe -w entry-static.exe argv\n'
        self.assertEqual([row['case'] for row in libctest.manifest_rows(data, 'static', full=True)],
                         ['basename', 'argv'])
        with self.assertRaises(ValueError):
            libctest.manifest_rows(data+data, 'static', full=True)

    def test_shell_and_launcher_zero_do_not_override_body_failure(self):
        result = self.parse(self.transcript().replace(b'Pass!', b'FAIL argv [timed out]', 1))
        self.assertEqual(result['shell_exit'], 0)
        self.assertEqual(result['launcher_exit'], 0)
        self.assertEqual(result['rows'][0]['status'], 'failed')
        self.assertEqual(result['status'], 'not-passed')
        self.assertEqual(result['harness_status'], 'passed')
        self.assertEqual(result['functional_status'], 'not-passed')
        self.assertEqual(result['case_status_counts'], {'failed': 1, 'passed': 1})

    def test_setup_diagnostic_with_pass_is_still_blocked(self):
        result = self.parse(self.transcript().replace(b'Pass!', b'src/common/setrlim.c:11: getrlimit failed\nPass!', 1))
        self.assertEqual(result['rows'][0]['status'], 'setup-blocked')
        self.assertNotEqual(result['status'], 'passed')

    def test_binary_body_error_is_case_failure_without_inventing_harness_failure(self):
        raw = self.transcript().replace(b'Pass!', b"src/functional/socket.c:31: got '\x00'\nFAIL argv [status 1]", 1)
        result = self.parse(raw)
        self.assertEqual(result['rows'][0]['status'], 'failed')
        self.assertEqual(result['harness_status'], 'passed')
        self.assertEqual(result['status'], 'not-passed')
        self.assertTrue(result['rows'][0]['protocol_errors'])
        self.assertIn(b'\x00', raw)

    def test_binary_control_record_or_outside_byte_is_still_harness_failure(self):
        data = self.transcript()
        for changed in (b'\x00\n'+data,
                        data.replace(b'========== START entry-static', b'\x00========== START entry-static'),
                        data.replace(b'========== END entry-static', b'========== END entry-static\x00'),
                        data.replace(b'Pass!', b'Pass!\x00', 1),
                        data.replace(b'Pass!', b'FAIL argv [status 1]\x00', 1),
                        data.replace(b'suite-end musl', b'suite-end\x00 musl')):
            result = self.parse(changed)
            self.assertEqual(result['harness_status'], 'failed')
            self.assertNotEqual(result['status'], 'passed')

    def test_incomplete_case_and_missing_cases_remain_distinct(self):
        data = self.transcript().split(b'Pass!', 1)[0]
        result = self.parse(data)
        self.assertEqual([row['status'] for row in result['rows']], ['incomplete', 'not-run'])
        self.assertTrue(result['errors'])

    def test_duplicate_missing_reordered_and_foreign_cases_fail(self):
        data = self.transcript()
        block = (b'========== START entry-static.exe argv ==========\nPass!\n'
                 b'========== END entry-static.exe argv ==========\n')
        dynamic = block.replace(b'entry-static', b'entry-dynamic')
        for changed in (data.replace(block, b''), data.replace(block, block+block),
                        data.replace(block+dynamic, dynamic+block),
                        data.replace(b'entry-static.exe argv', b'entry-static.exe other')):
            self.assertNotEqual(self.parse(changed)['status'], 'passed')

    def test_malformed_prefixed_and_outside_judgements_fail(self):
        data = self.transcript()
        for changed in (b'Pass!\n'+data, data+b'Pass!\n', data.replace(b'Pass!', b'prefix Pass!', 1),
                        data.replace(b'========== START entry-static', b'prefix ========== START entry-static'),
                        data.replace(b'Pass!\n', b'Pass!\nFAIL argv [status 1]\n', 1),
                        data.replace(b'Pass!', b'Pass!\rbroken', 1)):
            self.assertNotEqual(self.parse(changed)['status'], 'passed')

    def test_full_lifecycle_cannot_use_inherited_pipe_or_unknown_state(self):
        for old, new in ((b'status=closed', b'status=deferred'),
                         (b'suite-cleanup musl suite all status=ok', b'suite-cleanup musl suite all status=deferred'),
                         (b'raw=0 exit=0', b'raw=256 exit=1'),
                         (b'tmp_type=16384', b'tmp_type=32768'),
                         (b'path=/bin/sh target=/musl/busybox', b'path=/bin/sh target=/glibc/busybox'),
                         (b'link_ino=15', b'link_ino=0'),
                         (b'link=new link_dev=1 link_ino=12', b'link=borrowed link_dev=1 link_ino=12'),
                         (b'link=new link_dev=1 link_ino=15', b'link=borrowed link_dev=1 link_ino=15'),
                         (b'alias=/lib/ld-musl-riscv64-sf.so.1', b'alias=/wrong'),
                         (b'library_path=/musl/lib', b'library_path=/glibc/lib')):
            self.assertNotEqual(self.parse(self.transcript().replace(old, new))['status'], 'passed')

    def test_actual_same_libc_dispatcher_and_ash_are_required(self):
        data = self.transcript()
        for old, new in ((b'dispatcher=/musl/busybox', b'dispatcher=/glibc/busybox'),
                         (b'applet=ash', b'applet=sh'), (b'applet=ash', b'applet=hush')):
            self.assertNotEqual(self.parse(data.replace(old, new))['status'], 'passed')

    def test_missing_duplicate_and_reordered_lifecycle_records_fail(self):
        data = self.transcript()
        stage = b'linux-libctest: suite-lifecycle musl suite all status=closed\n'
        shell = b'linux-libctest: suite-shell musl suite all raw=0 exit=0\n'
        for changed in (data.replace(stage, b''), data.replace(stage, stage+stage),
                        data.replace(shell+stage, stage+shell),
                        data.replace(b'linux-run: /linux_libctest exit=0', b'linux-run: /linux_libctest exit=1')):
            self.assertNotEqual(self.parse(changed)['status'], 'passed')


if __name__ == '__main__':
    unittest.main()
