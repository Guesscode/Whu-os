#!/usr/bin/env python3
"""Check basic result evidence; optionally replay the archived dual-entry runs."""
import argparse
from collections import Counter
import json
from pathlib import Path
import unittest

from basic_validate import validate


SUCCESS = {
    'mmap': 'file len: 27\nmmap content:   Hello, mmap successfully!\n',
    'munmap': 'file len: 27\nmunmap return: 0\nmunmap successfully!\n',
    'mount': 'Mounting dev:/dev/vda2 to ./mnt\nmount return: 0\n'
             'mount successfully\numount return: 0\n',
    'umount': 'Mounting dev:/dev/vda2 to ./mnt\nmount return: 0\n'
              'umount success.\nreturn: 0\n',
}


def output(name, body):
    return (f'========== START test_{name} ==========\n{body}'
            f'========== END test_{name} ==========\n').encode()


class EvidenceChecks(unittest.TestCase):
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
