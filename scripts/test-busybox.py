#!/usr/bin/env python3
"""Host-only evidence/parser tests; never launches QEMU or executes image code."""
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent / 'boot'))
import busybox


RAW = (b'echo "#### independent command test"\n'
       b'printf "abc\\n"\nfalse\n'
       b'echo "bbbbbbb" >> test.txt\n'
       b'echo "aaaaaaa" >> test.txt\n'
       b'echo "bbbbbbb" >> test.txt\n')
ECHOES = ['echo "#### independent command test"', 'printf "abcn"', 'false',
          'echo "bbbbbbb" >> test.txt', 'echo "aaaaaaa" >> test.txt',
          'echo "bbbbbbb" >> test.txt']


def manifest():
    return dict(commands=busybox.manifest_rows(RAW, 6), files={
        'busybox_cmd.txt': {'sha256': hashlib.sha256(RAW).hexdigest()}})


def transcript(echoes=ECHOES, libc='musl', code=0):
    return (f'#### OS COMP TEST GROUP START busybox-{libc} ####\n' +
            ''.join(f'testcase busybox {line} success\n' for line in echoes) +
            f'#### OS COMP TEST GROUP END busybox-{libc} ####\n'
            f'linux-suite: {libc} exit={code}\n$ ').encode()


def parse(data):
    return busybox.parse_transcript(data, 'riscv-qemu', 'musl', manifest())


class EvidenceTests(unittest.TestCase):
    def test_current_runner_requires_separate_semantic_evidence(self):
        missing = busybox.parse_transcript(transcript(), 'riscv-qemu', 'musl',
                                           manifest(), require_semantics=True)
        self.assertEqual(missing['status'], 'failed')
        marker = b'linux-suite: musl semantics false=1 append=pass background=pass reap=pass\n'
        good = transcript().replace(b'linux-suite: musl exit=', marker+b'linux-suite: musl exit=')
        result = busybox.parse_transcript(good, 'riscv-qemu', 'musl', manifest(),
                                          require_semantics=True)
        self.assertEqual(result['status'], 'wrapper-passed')
        self.assertEqual(result['supplemental_semantics'], 'passed')
        self.assertIsNone(result['commands'][2]['raw_exit'])
        for bad in (good.replace(marker, marker+marker),
                    good.replace(marker, marker.replace(b'false=1',b'false=0')),
                    marker+transcript(), transcript()+marker):
            with self.subTest(bad=bad):
                result=busybox.parse_transcript(bad,'riscv-qemu','musl',manifest(),
                                                require_semantics=True)
                self.assertEqual(result['status'],'failed')

    def test_complete_repeated_commands_have_distinct_ordinals(self):
        for data in (transcript(), transcript().replace(b'\n', b'\r\n')):
            with self.subTest(data=data):
                result = parse(data)
                self.assertEqual(result['status'], 'wrapper-passed')
                self.assertEqual([r['ordinal'] for r in result['commands']], list(range(1, 7)))
                self.assertEqual(result['commands'][3]['raw_command'],
                                 result['commands'][5]['raw_command'])

    def test_wrapper_success_does_not_invent_exit_or_semantic_success(self):
        result = parse(transcript())
        false = result['commands'][2]
        self.assertEqual(false['wrapper_status'], 'success')
        self.assertIsNone(false['raw_exit'])
        self.assertEqual(false['raw_exit_status'], 'unknown')
        self.assertEqual(false['semantic_status'], 'not-checked')
        self.assertEqual(result['shell_exit'], 0)
        self.assertEqual(result['supplemental_semantics'], 'not-run')
        self.assertEqual(result['reference_scoring'], 'not-run')

    def test_real_clear_and_printf_reports_follow_unterminated_stdout(self):
        raw = b'clear\nprintf "abc\\n"\n'
        expected = ['clear', 'printf "abcn"']
        inputs = dict(commands=busybox.manifest_rows(raw, 2), files={
            'busybox_cmd.txt': {'sha256': hashlib.sha256(raw).hexdigest()}})
        data = transcript(expected).replace(b'testcase busybox clear',
                                            b'\x1b[H\x1b[Jtestcase busybox clear')
        data = data.replace(b'testcase busybox printf', b'abcntestcase busybox printf')
        for serial in (data, data.replace(b'\n', b'\r\n')):
            with self.subTest(serial=serial):
                result = busybox.parse_transcript(serial, 'riscv-qemu', 'musl', inputs)
                self.assertEqual(result['status'], 'wrapper-passed')
                clear, printf = result['observed_records']
                self.assertEqual([clear['command'], printf['command']], expected)
                self.assertEqual((clear['line'], clear['column'], clear['prefix']),
                                 (2, 7, '\x1b[H\x1b[J'))
                self.assertEqual((printf['line'], printf['column'], printf['prefix']),
                                 (3, 5, 'abcn'))
                original = serial.decode().split('\n')
                self.assertEqual(clear['rawline'], original[1])
                self.assertEqual(printf['rawline'], original[2])
                self.assertEqual(clear['raw_record'], 'testcase busybox clear success')
                self.assertTrue(clear['well_formed'] and printf['well_formed'])

    def test_arbitrary_stdout_prefix_does_not_require_a_command_exception(self):
        prefix = b'output without a trailing newline: '
        data = transcript().replace(b'testcase busybox false',
                                    prefix + b'testcase busybox false')
        result = parse(data)
        self.assertEqual(result['status'], 'wrapper-passed')
        observed = result['commands'][2]['observed']
        self.assertEqual(observed['prefix'], prefix.decode())
        self.assertEqual(observed['column'], len(prefix) + 1)

    def test_multiple_tokens_on_one_physical_line_are_all_retained_and_fail(self):
        record = b'testcase busybox false success'
        for separator in (b'', b' ', b'\x1b[H'):
            with self.subTest(separator=separator):
                physical = b'prefix' + record + separator + record
                data = transcript().replace(record, physical)
                result = parse(data)
                self.assertEqual(result['status'], 'failed')
                self.assertEqual(len(result['observed_records']), 7)
                first, second = result['observed_records'][2:4]
                self.assertEqual(first['line'], second['line'])
                self.assertEqual(first['rawline'], physical.decode())
                self.assertEqual(second['rawline'], physical.decode())
                self.assertEqual(second['prefix'], (b'prefix' + record + separator).decode())
                self.assertFalse(first['well_formed'])
                self.assertEqual(second['command'], 'false')
                self.assertTrue(any('another testcase token' in e for e in result['errors']))

    def test_prefixed_record_tail_remains_strict(self):
        record = b'testcase busybox false success'
        for tail in (b' trailing', b'\x1b[0m', b'fully', b' success'):
            with self.subTest(tail=tail):
                physical = b'stdout' + record + tail
                result = parse(transcript().replace(record, physical))
                self.assertEqual(result['status'], 'failed')
                self.assertEqual(len(result['observed_records']), 6)
                observed = result['observed_records'][2]
                self.assertEqual(observed['rawline'], physical.decode())
                self.assertEqual(observed['raw_record'], (record + tail).decode())

    def test_prefixed_malformed_token_is_not_discarded(self):
        record = b'testcase busybox false success'
        replacement = b'stdouttestcase wrong-format false success'
        result = parse(transcript().replace(record, replacement))
        self.assertEqual(result['status'], 'failed')
        self.assertEqual(len(result['observed_records']), 6)
        self.assertEqual(result['commands'][2]['status'], 'malformed')
        observed = result['observed_records'][2]
        self.assertIsNone(observed['command'])
        self.assertEqual(observed['prefix'], 'stdout')
        self.assertEqual(observed['rawline'], replacement.decode())

    def test_prefix_capture_cannot_repair_a_missing_record(self):
        data = transcript(ECHOES[:1] + ECHOES[2:]).replace(
            b'testcase busybox false', b'prefix testcase busybox false')
        result = parse(data)
        self.assertEqual(len(result['observed_records']), 5)
        self.assertEqual(result['commands'][1]['status'], 'identity-mismatch')
        self.assertEqual(result['commands'][-1]['status'], 'missing')
        self.assertEqual(result['status'], 'failed')

    def test_fault_in_same_line_prefix_still_fails(self):
        data = transcript().replace(b'testcase busybox false',
                                    b'\x1b[Hpanic: failure testcase busybox false')
        result = parse(data)
        self.assertEqual(len(result['observed_records']), 6)
        self.assertEqual(result['status'], 'failed')
        self.assertTrue(any('guest fault' in e for e in result['errors']))

    def test_wrapper_failure_is_not_hidden_by_shell_exit_zero(self):
        result = parse(transcript().replace(b'false success', b'false fail'))
        self.assertEqual(result['status'], 'failed')
        self.assertEqual(result['commands'][2]['status'], 'wrapper-fail')

    def test_missing_record_is_not_reassigned(self):
        result = parse(transcript(ECHOES[:2] + ECHOES[3:]))
        self.assertEqual(result['status'], 'failed')
        self.assertEqual(result['commands'][2]['status'], 'identity-mismatch')
        self.assertEqual(result['commands'][-1]['status'], 'missing')
        self.assertEqual(len(result['observed_records']), 5)

    def test_reorder_fails_even_when_all_identities_exist(self):
        rows = list(ECHOES)
        rows[1], rows[2] = rows[2], rows[1]
        self.assertEqual(parse(transcript(rows))['status'], 'failed')

    def test_extra_duplicate_cannot_pass(self):
        result = parse(transcript(ECHOES + [ECHOES[-1]]))
        self.assertEqual(result['status'], 'failed')
        self.assertEqual(len(result['observed_records']), 7)

    def test_raw_backslash_identity_is_not_the_read_value(self):
        rows = list(ECHOES)
        rows[1] = 'printf "abc\\n"'
        self.assertEqual(parse(transcript(rows))['status'], 'failed')

    def test_missing_misplaced_duplicate_and_wrong_group_markers(self):
        data = transcript()
        start, rest = data.split(b'\n', 1)
        end = b'#### OS COMP TEST GROUP END busybox-musl ####\n'
        for bad in (rest, data.replace(end, b''), start + b'\n' + data,
                    end + data, data.replace(b'busybox-musl', b'busybox-glibc')):
            with self.subTest(data=bad):
                self.assertEqual(parse(bad)['status'], 'failed')

    def test_records_outside_group_fail(self):
        data = b'testcase busybox true success\n' + transcript()
        result = parse(data)
        self.assertEqual(result['status'], 'failed')
        self.assertFalse(result['observed_records'][0]['inside_group'])

    def test_malformed_record_is_not_ignored(self):
        bad = transcript().replace(b'testcase busybox false success',
                                   b'testcase busybox false success trailing')
        self.assertEqual(parse(bad)['status'], 'failed')

    def test_launcher_status_missing_duplicate_wrong_and_nonzero(self):
        data = transcript()
        trailer = b'linux-suite: musl exit=0\n'
        for bad in (data.replace(trailer, b''), data + trailer,
                    data.replace(trailer, b'linux-suite: glibc exit=0\n'),
                    transcript(code=127), transcript(code=-1),
                    trailer + data.replace(trailer, b'')):
            with self.subTest(data=bad):
                self.assertEqual(parse(bad)['status'], 'failed')

    def test_exec_failure_and_guest_faults_are_not_hidden(self):
        for line in (b'linux-suite: musl exec failed', b'usertrap(): unexpected scause',
                     b'usertrap: ecode=3', b'panic: failed', b'BOOT-FAIL: failed'):
            with self.subTest(line=line):
                self.assertEqual(parse(line + b'\n' + transcript())['status'], 'failed')

    def test_enosys_is_evidence_not_automatically_a_failure(self):
        data = b'linux syscall 79 not implemented a0=0\n' + transcript()
        result = parse(data)
        self.assertEqual(result['status'], 'wrapper-passed')
        self.assertEqual(result['unimplemented_syscalls'], [79])


class InputTests(unittest.TestCase):
    def test_read_default_ifs_and_escapes(self):
        self.assertEqual(busybox.read_value(' \t date \t'), 'date')
        self.assertEqual(busybox.read_value('printf "abc\\n"'), 'printf "abcn"')
        self.assertEqual(busybox.read_value('\\ date\\ '), ' date ')
        self.assertEqual(busybox.read_value('echo a\\\\b'), 'echo a\\b')
        with self.assertRaises(ValueError):
            busybox.read_value('echo continuation\\')

    def test_unexpected_manifest_shape_fails(self):
        for data in (RAW, b'true', b'true\r\n', b'\0\n', b'\n', b'\xff\n'):
            with self.subTest(data=data), self.assertRaises(ValueError):
                busybox.manifest_rows(data)

    def test_debugfs_missing_file_can_exit_zero(self):
        with tempfile.TemporaryDirectory() as tmp:
            response = subprocess.CompletedProcess([], 0, b'', b'File not found')
            with patch.object(busybox.subprocess, 'run', return_value=response) as run:
                with self.assertRaises(ValueError):
                    busybox.image_cat(Path('disk'), '/musl/busybox', Path(tmp) / 'error.log')
                self.assertNotIn('-w', run.call_args.args[0])

    def test_extract_preserves_exact_inputs_and_checks_architecture(self):
        wrapper = (b'#!/busybox sh\n'
                   b'echo "#### OS COMP TEST GROUP START busybox-musl ####"\n'
                   b'echo "#### OS COMP TEST GROUP END busybox-musl ####"\n')
        elf = bytearray(64)
        elf[:6] = b'\x7fELF\x02\x01'
        struct.pack_into('<H', elf, 18, 243)
        data = {'busybox': bytes(elf), 'busybox_cmd.txt': b'true\n' * 55,
                'busybox_testcode.sh': wrapper}
        def cat(disk, path, diagnostics):
            return data[path.rsplit('/', 1)[-1]]
        with tempfile.TemporaryDirectory() as tmp, patch.object(busybox, 'image_cat', cat):
            out = Path(tmp) / 'inputs'
            extracted = busybox.extract_inputs('riscv-qemu', Path('disk'), out, ('musl',))
            self.assertEqual((out / 'musl/busybox_testcode.sh').read_bytes(), wrapper)
            self.assertEqual(extracted['musl']['files']['busybox']['elf_machine'], 243)
            self.assertEqual(len(extracted['musl']['commands']), 55)
            with self.assertRaises(ValueError):
                busybox.extract_inputs('loongarch-qemu', Path('disk'), out, ('musl',))


class RunnerTests(unittest.TestCase):
    def test_timeout_keeps_partial_evidence_and_closes_vm(self):
        instances = []
        class FakeGuest:
            def __init__(self, command, log):
                self.data = bytearray(b'boot\n$ ')
                self.closed = False
                instances.append(self)
            def expect(self, token, *args):
                if token != b'$ ':
                    self.data.extend(b'#### OS COMP TEST GROUP START busybox-musl ####\n')
                    self.data.extend(b'testcase busybox echo "#### independent command test" success\n')
                    raise RuntimeError('timeout while shell was still running')
            def send(self, invocation):
                self.invocation = invocation
            def close(self):
                self.closed = True
        with tempfile.TemporaryDirectory() as tmp, \
             patch.object(busybox, 'Guest', FakeGuest), \
             patch.object(busybox, 'command', return_value=['fake-qemu']):
            result = busybox.run_group('riscv-qemu', Path('disk'), Path(tmp),
                                       'musl', manifest(), 1)
            self.assertEqual(result['status'], 'failed')
            self.assertEqual(len(result['observed_records']), 1)
            self.assertIsNone(result['shell_exit'])
            self.assertTrue(instances[0].closed)
            self.assertEqual(instances[0].invocation, 'linux_suite musl')
            self.assertIn('timeout', result['runner_error'])
            self.assertEqual(json.loads((Path(tmp) / 'results.json').read_text()), result)


if __name__ == '__main__':
    unittest.main()
