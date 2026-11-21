#!/usr/bin/env python3
"""Corrupt an original-format transcript to test the iozone evidence boundary."""
from pathlib import Path
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent / 'boot'))
import iozone_validate as io
import submission


class IozoneProtocol(unittest.TestCase):
    @staticmethod
    def transcript(libc='musl'):
        lines = [f'linux-iozone: begin {libc} script=iozone_testcode.sh cwd=/{libc} device=/dev/vda3',
                 f'linux-iozone: prepare {libc} status=ok',
                 f'#### OS COMP TEST GROUP START iozone-{libc} ####']
        for i, cmd in enumerate(io.COMMANDS):
            lines.extend([io.HEADINGS[i], 'Iozone: Performance Test of File I/O',
                          'Version $Revision: 3.506 $', 'Compiled for 64 bit mode.',
                          'Build: linux', *io.CONTRIBUTORS,
                          'Run began: Sat Nov 21 09:44:03 2026'])
            if i == 7:
                lines.append('Selected test not available on the version.')
            if i == 0:
                lines.append('Auto Mode')
            lines.extend(['Record Size 1 kB', f'File size set to {1024 if i else 4096} kB',
                          'Command line used: ' + cmd, 'Output is in kBytes/sec',
                          'Time Resolution = 0.000025 seconds.',
                          'Processor cache size set to 1024 kBytes.',
                          'Processor cache line size set to 32 bytes.',
                          'File stride size set to 17 * record size.'])
            if not i:
                lines.extend(['random random bkwd record stride',
                              'kB reclen write rewrite read reread read write read rewrite read fwrite frewrite fread freread',
                              '4096 1 ' + ' '.join(['1000'] * 13)])
            else:
                lines.extend(['Throughput test with 4 processes',
                              'Each process writes a 1024 kByte file in 1 kByte records'])
                for label in io.LABELS[i]:
                    lines.extend([f'Children see throughput for  4 {label} = 1000.00 kB/sec',
                                  f'Parent sees throughput for  4 {label} = 999.00 kB/sec',
                                  'Min throughput per process = 0.00 kB/sec',
                                  'Max throughput per process = 1000.00 kB/sec',
                                  'Avg throughput per process = 250.00 kB/sec',
                                  'Min xfer = 0.00 kB'])
            lines.append('iozone test complete.')
        lines.extend([f'#### OS COMP TEST GROUP END iozone-{libc} ####',
                      f'linux-iozone: shell {libc} raw=0 exit=0',
                      f'linux-iozone: lifecycle {libc} status=closed',
                      f'linux-iozone: cleanup {libc} status=ok',
                      f'linux-iozone: end {libc} status=0', ''])
        return '\n'.join(lines).encode()

    @staticmethod
    def parse(data, libc='musl'):
        return io.parse_transcript(data, 'riscv-qemu', libc, dict(commands=io.COMMANDS))

    def test_original_fallback_and_zero_stonewall_minima_are_not_full_pass(self):
        for libc in ('musl', 'glibc'):
            result = self.parse(self.transcript(libc), libc)
            self.assertEqual(result['errors'], [])
            self.assertEqual(result['harness_status'], 'passed')
            self.assertEqual(result['status'], 'unsupported')
            self.assertEqual(result['supported_output_completed'], 7)
            self.assertEqual(result['unsupported'], 1)
            self.assertEqual(result['rows'][-1]['status'], 'unsupported')
            self.assertEqual(result['workload_semantics'], 'stonewall-no-per-worker-byte-proof')

    def test_missing_reordered_or_duplicate_calls_and_changed_workload_fail(self):
        data = self.transcript()
        first, second = [cmd.encode() for cmd in io.COMMANDS[:2]]
        for changed in (data.replace(first, second, 1), data.replace(first, b'', 1),
                        data.replace(first, first + b'\nCommand line used: ' + first, 1),
                        data.replace(b'-s 4m', b'-s 1m'), data.replace(b'-t 4', b'-t 1'),
                        data.replace(b'-r 1k', b'-r 4k'), data.replace(b'-s 1m', b'-s 1m -x'),
                        data.replace(b'4 readers', b'3 readers'),
                        data.replace(b'4 readers', b'4 writers'),
                        data.replace(b'iozone test complete.\n', b'', 1)):
            with self.subTest(changed=changed[:200]):
                self.assertTrue(self.parse(changed)['errors'])

    def test_faults_false_success_foreign_and_truncated_output_fail(self):
        data = self.transcript()
        for old, new in [(b'status=closed', b'status=deferred'),
                         (b'cleanup musl status=ok', b'cleanup musl status=failed'),
                         (b'raw=0 exit=0', b'raw=256 exit=1'),
                         (b'prepare musl status=ok', b'prepare glibc status=ok'),
                         (b'START iozone-musl', b'START iozone-glibc'),
                         (b'Selected test not available on the version.', b''),
                         (b'Parent sees throughput', b'panic: Parent sees throughput'),
                         (b'= 1000.00 kB/sec', b'= 0.00 kB/sec'),
                         (b'= 1000.00 kB/sec', b'= nan kB/sec'),
                         (b'4096 1 1000', b'4096 1 0'),
                         (b'iozone test complete.', b'Error writing file')]:
            with self.subTest(old=old, new=new):
                self.assertTrue(self.parse(data.replace(old, new, 1))['errors'])
        for changed in (data[:-1], data + data, data + b'extra output\n',
                        data.replace(b'iozone test complete.', b'iozone test complete.\nusertrap(): fault', 1)):
            self.assertTrue(self.parse(changed)['errors'])

    def test_interpreter_bounds_and_uniqueness(self):
        data = bytearray(160)
        data[:6] = b'\x7fELF\x02\x01'
        struct.pack_into('<Q', data, 32, 64)
        struct.pack_into('<HH', data, 54, 56, 1)
        struct.pack_into('<I', data, 64, 3)
        struct.pack_into('<Q', data, 72, 128)
        struct.pack_into('<Q', data, 96, 8)
        data[128:136] = b'/loader\0'
        self.assertEqual(io.interpreter(data), '/loader')
        for damaged in (data[:100], data[:135], bytearray(64)):
            with self.assertRaises(ValueError):
                io.interpreter(damaged)
        struct.pack_into('<HH', data, 54, 56, 0)
        with self.assertRaises(ValueError):
            io.interpreter(data)

    def test_mixed_log_launcher_exit_scope_and_stray_records(self):
        path = '/musl/iozone_testcode.sh'
        data = (f'contest: start {path}\n'.encode() + self.transcript() +
                f'contest: end {path} exit=0\n'.encode())
        def parse(raw):
            return submission.parse_suite_body(raw, 'riscv-qemu', 'iozone', 'musl', dict(commands=io.COMMANDS))
        result, _, spans = parse(data)
        self.assertEqual(result['status'], 'unsupported')
        self.assertEqual(result['launcher_exit'], 0)
        self.assertEqual(submission.suite_scope_errors(data, spans), [])
        for damaged in (data + data, data[:-1], data.replace(b'exit=0\n', b'exit=1\n')):
            self.assertTrue(parse(damaged)[0]['errors'])
        for stray in (b'linux-iozone: end musl status=0\n', b'Command line used: ./iozone\n',
                      b'Children see throughput for 4 readers = 1.00 kB/sec\n',
                      b'prefix iozone test complete.\n', b'Parent sees throughput for 4 readers\n',
                      b'Selected test not available on the version.\n'):
            self.assertTrue(submission.suite_scope_errors(data + stray, spans))
        for suite, libc in [('lua', 'musl'), ('iozone', 'glibc')]:
            self.assertTrue(submission.suite_scope_errors(data, [(suite, libc, a, b) for _, _, a, b in spans]))


if __name__ == '__main__':
    unittest.main()
