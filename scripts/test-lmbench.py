#!/usr/bin/env python3
"""Ensure LM0 replay cannot turn zero exits or truncated scope into PASS."""
import contextlib
import io
import json
from pathlib import Path
import shlex
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0,str(Path(__file__).resolve().parent/'boot'))
import lmbench


class Replay(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.work = Path(self.tmp.name)
        self.save('source.json',dict(sha256='test-source'))
        manifest = []
        raw = '''LM0-EXEC tid=10 path=./lmbench_all
LM0-SELECT tid=10 nfds=4 result=-95
LM0-EXIT tid=10 status=0 fatal=0
LM0-EXEC tid=11 path=./lmbench_all
LM0-EXEC tid=12 path=./lmbench_all
LM0-EXIT tid=12 status=1 fatal=0
LM0-EXEC tid=13 path=./lmbench_all
LM0-EXIT tid=13 status=0 fatal=0
'''
        for profile in lmbench.PROFILES:
            self.save(f'runs/original-script/{profile}/images.json',dict(before='test-disk',after='test-disk',readonly=True))
            for libc in lmbench.LIBCS:
                manifest.append(dict(profile=profile,libc=libc,
                    commands=[['./lmbench_all','synthetic-'+str(i)] for i in range(24)]))
                for variant in ('reference','diagnostic'):
                    root = f'runs/original-script/{profile}/{libc}/{variant}/'
                    self.save(root+'result.json',dict(status='completed-needs-workload-audit',
                              launcher_exit=0,group_start=True,group_end=True))
                    (self.work/root/'guest.log').write_text(raw if variant=='diagnostic' else 'group END\n')
        self.save('inputs.json',manifest)

    def save(self,name,value):
        p = self.work/name
        p.parent.mkdir(parents=True,exist_ok=True)
        p.write_text(json.dumps(value))

    def replay(self):
        with contextlib.redirect_stdout(io.StringIO()):
            code = lmbench.analyze(self.work)
        return code,json.loads((self.work/'verification.json').read_text())

    def test_zero_exit_and_group_end_do_not_establish_workload(self):
        code,report = self.replay()
        self.assertEqual(code,0)
        self.assertEqual(report['official_pass_credit'],0)
        self.assertEqual(report['items'],96)
        rows = json.loads((self.work/'items.json').read_text())
        self.assertEqual([x['status'] for x in rows[:5]],
            ['harness-blocked','observation-incomplete','nonzero-exit','completed-needs-workload-audit','not-reached'])
        self.assertTrue(all(x['pass_credit']==0 for x in rows))
        self.assertTrue(all(x['observed_main_execs'] is None for x in report['runs'] if x['variant']=='reference'))

    def test_missing_observation_or_disk_receipt_fails_closed(self):
        (self.work/'runs/original-script/riscv-qemu/musl/reference/result.json').unlink()
        (self.work/'runs/original-script/loongarch-qemu/images.json').unlink()
        code,report = self.replay()
        self.assertEqual(code,1)
        self.assertEqual(len(report['errors']),2)

    def test_extra_exec_identity_is_not_silently_merged(self):
        p = self.work/'runs/original-script/riscv-qemu/musl/diagnostic/guest.log'
        with p.open('a') as stream:
            stream.writelines(f'LM0-EXEC tid={n} path=./lmbench_all\n' for n in range(20,41))
        code,report = self.replay()
        self.assertEqual(code,1)
        self.assertTrue(any('extra top-level' in x for x in report['errors']))

    def test_truncated_input_scope_is_rejected(self):
        manifest = json.loads((self.work/'inputs.json').read_text())
        self.save('inputs.json',manifest[:-1])
        with self.assertRaises(ValueError):
            self.replay()

    def test_build_refuses_product_worktree(self):
        with self.assertRaises(ValueError):
            lmbench.private_build(self.work)
        self.assertFalse((self.work/'reference').exists())

    def test_selected_original_argv_preserves_words_and_inventory(self):
        original = json.loads((self.work/'inputs.json').read_text())[0]
        original['commands'][14] = ['./lmbench_all', 'lmdd', 'label=File write bandwidth:', 'move=1m']
        argv = lmbench.original_invocation(original, 15)
        self.assertEqual(shlex.split('one '+shlex.join(argv[1:])), ['one']+original['commands'][14][1:])
        argv.append('unapproved')
        self.assertNotIn('unapproved', original['commands'][14])

    def test_selection_rejects_invalid_ordinal_and_incomplete_scope(self):
        original = json.loads((self.work/'inputs.json').read_text())[0]
        for ordinal in (-1, 0, 25, '10'):
            with self.assertRaises(ValueError):
                lmbench.original_invocation(original, ordinal)
        original['commands'].pop()
        with self.assertRaises(ValueError):
            lmbench.original_invocation(original, 10)

    def test_suite_and_explicit_ordinal_are_mutually_exclusive(self):
        for ordinal in ('1', '10'):
            with patch.object(sys, 'argv', ['lmbench.py', 'run', '--work', str(self.work),
                                          '--suite', '--ordinal', ordinal]):
                with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as result:
                    lmbench.main()
                self.assertEqual(result.exception.code, 2)

    def test_frozen_launcher_rejects_ambiguous_or_truncated_inventories(self):
        manifest = json.loads((self.work/'inputs.json').read_text())
        self.assertNotIn('/* LM0_FROZEN_COMMANDS */', lmbench.frozen_launcher(manifest))
        with self.assertRaises(ValueError):
            lmbench.frozen_launcher(manifest[:-1])
        manifest[-1]['commands'].pop()
        with self.assertRaises(ValueError):
            lmbench.frozen_launcher(manifest)


if __name__=='__main__':
    unittest.main()
