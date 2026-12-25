#!/usr/bin/env python3
"""Host-only checks for Lua evidence rejection; no image code or QEMU execution."""
import hashlib
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent / 'boot'))
import lua

NAMES = ['date.lua', 'file_io.lua', 'max_min.lua', 'random.lua', 'remove.lua',
         'round_num.lua', 'sin30.lua', 'sort.lua', 'strings.lua']
PASS = b'linux-lua: musl semantics PASS date file maxmin random round sin sort strings exit\n'
START = b'#### OS COMP TEST GROUP START lua-musl ####\n'
END = b'#### OS COMP TEST GROUP END lua-musl ####\n'
TRAILER = b'linux-lua: musl exit=0\n'
PARENT = b'linux-run: /linux_lua exit=0\n'


def script(libc='musl'):
    return (f'./busybox echo "#### OS COMP TEST GROUP START lua-{libc} ####"\n' +
            ''.join('./test.sh ' + name + '\n' for name in NAMES) +
            f'./busybox echo "#### OS COMP TEST GROUP END lua-{libc} ####"\n').encode()


def manifest():
    return dict(commands=[dict(ordinal=i, script=name, raw_command='./test.sh ' + name,
                               script_sha256='script-' + name)
                          for i, name in enumerate(NAMES, 1)],
                files={'lua_testcode.sh': {'sha256': hashlib.sha256(script()).hexdigest()}})


def transcript():
    records = ''.join(f'testcase lua {name} success\n' for name in NAMES).encode()
    return START + records + END + PASS + TRAILER + PARENT + b'$ '


def parse(data):
    return lua.parse_transcript(data, 'riscv-qemu', 'musl', manifest(),
                                require_semantics=True, require_parent_exit=True)


class EvidenceTests(unittest.TestCase):
    def test_complete_lf_and_crlf_keep_raw_exit_unknown(self):
        for data in (transcript(), transcript().replace(b'\n', b'\r\n')):
            with self.subTest(data=data):
                result = parse(data)
                self.assertEqual(result['status'], 'wrapper-passed')
                self.assertEqual(result['shell_exit'], 0)
                self.assertEqual(result['launcher_exit'], 0)
                self.assertEqual(result['supplemental_semantics'], 'passed')
                self.assertEqual([r['script'] for r in result['commands']], NAMES)
                for row in result['commands']:
                    self.assertIsNone(row['raw_exit'])
                    self.assertEqual(row['raw_exit_status'], 'unknown')
                    self.assertEqual(row['semantic_status'], 'not-checked')

    def test_baseline_outer_success_with_nine_exec_errors_is_not_pass(self):
        for error in (b'./lua_testcode.sh: line 3: ./test.sh: not found\n',
                      b"sh: can't execute './test.sh': No such file or directory\n"):
            result = parse(START + error * 9 + END + PASS + TRAILER + PARENT)
            self.assertEqual(result['status'], 'failed')
            self.assertEqual(len(result['observed_records']), 0)
            self.assertTrue(all(r['status'] == 'missing' for r in result['commands']))

    def test_missing_duplicate_reordered_and_foreign_scripts_fail(self):
        first = b'testcase lua date.lua success\n'
        second = b'testcase lua file_io.lua success\n'
        changes = [transcript().replace(first, b''),
                   transcript().replace(first, first + first),
                   transcript().replace(first + second, second + first),
                   transcript().replace(first, b'testcase lua other.lua success\n'),
                   transcript().replace(first, b'testcase busybox echo success\n')]
        for data in changes:
            with self.subTest(data=data):
                self.assertEqual(parse(data)['status'], 'failed')

    def test_failed_record_cannot_be_repaired_by_shell_or_supplement_success(self):
        data = transcript().replace(b'testcase lua sort.lua success',
                                    b'testcase lua sort.lua fail')
        result = parse(data)
        self.assertEqual(result['status'], 'failed')
        self.assertEqual(result['commands'][7]['wrapper_status'], 'fail')
        self.assertEqual(result['shell_exit'], 0)

    def test_prefix_preserved_without_rewriting_record_identity(self):
        token = b'testcase lua date.lua success'
        data = transcript().replace(token, b'output without newline: ' + token)
        result = parse(data)
        self.assertEqual(result['status'], 'wrapper-passed')
        self.assertEqual(result['observed_records'][0]['prefix'], 'output without newline: ')
        self.assertEqual(result['observed_records'][0]['column'], 25)

    def test_multiple_tokens_on_one_physical_line_are_not_merged(self):
        token = b'testcase lua date.lua success'
        for separator in (b'', b' ', b'\x1b[H'):
            data = transcript().replace(token, token + separator + token)
            result = parse(data)
            self.assertEqual(result['status'], 'failed')
            self.assertEqual(len(result['observed_records']), 10)
            self.assertEqual(result['observed_records'][0]['line'],
                             result['observed_records'][1]['line'])

    def test_stray_records_before_and_after_group_fail(self):
        token = b'testcase lua date.lua success\n'
        for data in (token + transcript(), transcript() + token,
                     transcript().replace(END, END + token)):
            self.assertEqual(parse(data)['status'], 'failed')

    def test_group_markers_must_be_unique_exact_and_ordered(self):
        for data in (transcript().replace(START, b''), transcript().replace(END, b''),
                     START + transcript(), transcript() + END,
                     transcript().replace(START, b'TEMP\n').replace(END, START)
                                 .replace(b'TEMP\n', END),
                     transcript().replace(b'lua-musl ####', b'lua-glibc ####'),
                     transcript().replace(START, b'prefix' + START)):
            with self.subTest(data=data):
                self.assertEqual(parse(data)['status'], 'failed')

    def test_supplement_must_be_unique_after_end_before_trailer(self):
        missing = transcript().replace(PASS, b'')
        for data in (missing, PASS + missing, missing + PASS,
                     transcript().replace(PASS, PASS + PASS),
                     transcript().replace(PASS, PASS.replace(b'PASS', b'FAIL stage=date')),
                     transcript().replace(PASS, PASS.replace(b' exit\n', b'\n'))):
            self.assertEqual(parse(data)['status'], 'failed')

    def test_shell_and_actual_launcher_status_are_independent(self):
        for data in (transcript().replace(TRAILER, b'linux-lua: musl exit=7\n'),
                     transcript().replace(PARENT, b'linux-run: /linux_lua exit=1\n'),
                     transcript().replace(PASS, b'linux-lua: musl semantics FAIL stage=exit\n')
                                 .replace(PARENT, b'linux-run: /linux_lua exit=1\n')):
            self.assertEqual(parse(data)['status'], 'failed')

    def test_trailers_and_real_exit_are_complete_unique_ordered(self):
        for data in (transcript().replace(TRAILER, b''), transcript().replace(PARENT, b''),
                     transcript().replace(TRAILER, TRAILER + TRAILER),
                     transcript().replace(PARENT, PARENT + PARENT),
                     transcript().replace(TRAILER + PARENT, PARENT + TRAILER),
                     transcript().replace(PARENT + b'$ ', PARENT.rstrip(b'\n'))):
            self.assertEqual(parse(data)['status'], 'failed')

    def test_platform_body_does_not_require_native_diagnostic_parent(self):
        data = transcript().replace(PARENT, b'')
        result = lua.parse_transcript(data, 'loongarch-qemu', 'musl', manifest(),
                                      require_semantics=True)
        self.assertEqual(result['status'], 'wrapper-passed')
        self.assertIsNone(result['launcher_exit'])

    def test_fault_or_failure_marker_cannot_hide_among_successes(self):
        for fault in (b'panic: bad\n', b'BOOT-FAIL: bad\n', b'usertrap(): unexpected\n',
                      b'linux-lua: musl exec failed\n'):
            self.assertEqual(parse(transcript().replace(END, fault + END))['status'], 'failed')

    def test_scope_rejects_stray_and_overlapping_platform_tokens(self):
        data = b'before\n' + transcript() + b'after\n'
        span = (7, 7 + len(transcript()))
        self.assertEqual(lua.scope_errors(data, [span]), [])
        for spans in ([], [span, span], [(-1, len(data) + 1)]):
            self.assertTrue(lua.scope_errors(data, spans))
        self.assertTrue(lua.scope_errors(data + b'testcase lua date.lua success\n', [span]))


class InputTests(unittest.TestCase):
    def test_manifest_preserves_order_and_rejects_changed_identity(self):
        for libc in ('musl', 'glibc'):
            rows = lua.manifest_rows(script(libc), libc)
            self.assertEqual([r['script'] for r in rows], NAMES)
        for data in (script().replace(b'date.lua', b'other.lua'),
                     script().replace(b'./test.sh date.lua\n', b''),
                     script().replace(b'date.lua\n', b'date.lua && true\n'),
                     script().replace(b'\n', b'\r\n'), script().rstrip(b'\n')):
            with self.subTest(data=data):
                with self.assertRaises(ValueError):
                    lua.manifest_rows(data, 'musl')

    def test_extract_binds_all_scripts_and_checks_both_elf_architectures(self):
        def read(disk, path, diagnostic):
            name = Path(path).name
            if name in ('lua', 'busybox'):
                elf = bytearray(64)
                elf[:6] = b'\x7fELF\x02\x01'
                struct.pack_into('<HH', elf, 16, 2, 243)
                return bytes(elf)
            return script() if name == 'lua_testcode.sh' else b'return 0\n'
        with tempfile.TemporaryDirectory() as directory, patch.object(lua, 'image_cat', read):
            out = Path(directory)
            result = lua.extract_inputs('riscv-qemu', Path('/unused.img'), out, ('musl',))
            self.assertEqual(len(result['musl']['files']), 13)
            self.assertEqual(len(result['musl']['commands']), 9)
            self.assertTrue((out / 'musl' / 'strings.lua').exists())
            with self.assertRaises(ValueError):
                lua.extract_inputs('loongarch-qemu', Path('/unused.img'), out, ('musl',))


class RunnerTests(unittest.TestCase):
    def test_timeout_keeps_partial_evidence_and_closes_vm(self):
        class TimedOut:
            closed = False
            def __init__(self, command, log):
                self.data = bytearray(START)
            def expect(self, token, *args):
                raise RuntimeError('timeout during boot')
            def close(self):
                self.closed = True
                TimedOut.closed = True
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / 'build/riscv-qemu').mkdir(parents=True)
            (root / 'build/riscv-qemu/run.conf').write_text('FS_IMAGE=native.img\n')
            (root / 'native.img').write_bytes(b'unchanged native source')
            with patch.object(lua, 'ROOT', root), patch.object(lua, 'command', return_value=['qemu']), \
                    patch.object(lua, 'Guest', TimedOut):
                result = lua.run_group('riscv-qemu', Path('/unused.img'), root / 'out',
                                       'musl', manifest(), 1)
            self.assertEqual(result['status'], 'failed')
            self.assertIn('timeout', result['runner_error'])
            self.assertTrue(TimedOut.closed)
            self.assertTrue(result['native_source_unchanged'])
            self.assertEqual((root / 'out/suite.log').read_bytes(), START)
            self.assertEqual(json.loads((root / 'out/results.json').read_text())['status'], 'failed')


if __name__ == '__main__':
    unittest.main()
