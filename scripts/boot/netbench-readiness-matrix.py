#!/usr/bin/env python3
"""Check the readiness supervisor with private user-only fixtures.

Run inside the selected idle QEMU9 contest container. Kernel inputs are never
patched; fixtures and their argv exist only in an extracted source snapshot.
"""
import argparse
import difflib
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import subprocess
import tarfile

COMMON = [('early-exit', 5, -32, 125), ('never-ready', 5, -110, 124),
          ('partial-eof', 5, -32, 125), ('overlong', 5, -7, 125),
          ('ready-exit', 5, 0, 125), ('runtime-timeout', 1, 0, 124),
          ('split-output', 5, 0, 0), ('pipe-pressure', 5, 0, 0)]
MODES = {'iperf-ready': COMMON + [('next-listen-timeout', 1, 0, 124),
                                  ('sequence-error', 5, 0, 125), ('next-listen-ready', 5, 0, 0)],
         'netperf-ready': COMMON + [('wrong-listener', 5, -110, 124)],
         'netperf-submit': COMMON + [('wrong-listener', 5, -110, 124),
                                     ('client-error', 5, 0, 1), ('borrowed-alias', 5, 0, 0),
                                     ('wrong-alias', 5, -17, 125), ('straggler', 5, 0, 125)],
         'iperf-submit': COMMON + [('next-listen-timeout', 2, 0, 124), ('sequence-error', 5, 0, 125),
                                   ('premature-listen', 5, 0, 125), ('split-next-listen', 5, 0, 0),
                                   ('client-error', 5, 0, 1), ('borrowed-alias', 5, 0, 0),
                                   ('wrong-alias', 5, -17, 125), ('occupied-tmp', 5, -17, 125),
                                   ('straggler', 5, 0, 125)]}
FIXTURE = r'''
static const char *fixture_kind;
static int fixture_iperf, fixture_gate[2];

static void fixture_listeners(const char *kind)
{
  if(equal(kind,"next-listen-timeout"))return;
  char line[]="Server listening on 5001 (test #2)\n";
  unsigned digit=0;
  while(line[digit]!='#')digit++;
  for(int n=2;n<=6;n++){
    char token;
    if(call(LINUX_SYS_read,fixture_gate[0],(word)&token,1,0)!=1)finish(92);
    if(equal(kind,"premature-listen")){
      say("Server listening on 5001 (test #2)\nServer listening on 5001 (test #3)\n");
      break;
    }
    if(equal(kind,"sequence-error"))line[digit+1]='3';
    else line[digit+1]='0'+n;
    if(n==2 && equal(kind,"split-next-listen")){
      call(LINUX_SYS_write,1,(word)line,13,0);pause_briefly();
      call(LINUX_SYS_write,1,(word)(line+13),length(line)-13,0);
    }else call(LINUX_SYS_write,1,(word)line,length(line),0);
    if(equal(kind,"sequence-error"))break;
  }
}

static void __attribute__((noreturn)) ready_fixture(const char *kind, int netperf)
{
  const char *marker=netperf ?
    "Starting netserver with host '127.0.0.1' port '12865' and family AF_UNSPEC\n" :
    "Server listening on 5001 (test #1)\n";
  if(equal(kind,"early-exit"))finish(23);
  if(equal(kind,"never-ready"))for(;;)pause_briefly();
  if(equal(kind,"partial-eof")){
    call(LINUX_SYS_write,1,(word)marker,13,0);finish(23);
  }
  if(equal(kind,"overlong")){
    char data[128];for(unsigned i=0;i<sizeof(data);i++)data[i]='x';
    call(LINUX_SYS_write,1,(word)data,sizeof(data),0);
    for(;;)pause_briefly();
  }
  if(equal(kind,"wrong-listener")){
    const char *wrong="Starting netserver with host '127.0.0.1' port '12864' and family AF_UNSPEC\n";
    call(LINUX_SYS_write,1,(word)wrong,length(wrong),0);
    for(;;)pause_briefly();
  }
  if(equal(kind,"straggler")){
    int pid=call(LINUX_SYS_clone,17,0,0,0);
    if(pid<0)finish(91);
    if(pid==0)for(;;)pause_briefly();
    report("netbench: fixture_worker=",pid);
  }
  if(equal(kind,"split-output")){
    call(LINUX_SYS_write,1,(word)marker,13,0);pause_briefly();
    call(LINUX_SYS_write,1,(word)(marker+13),length(marker)-13,0);
  }else call(LINUX_SYS_write,1,(word)marker,length(marker),0);
  if(equal(kind,"ready-exit")){
    for(int i=0;i<10;i++){pause_briefly();}
    finish(29);
  }
  if(equal(kind,"pipe-pressure")){
    char data[256];for(unsigned i=0;i<sizeof(data);i++)data[i]='x';
    for(int i=0;i<32;i++)call(LINUX_SYS_write,1,(word)data,sizeof(data),0);
    say("\n");
  }
  if(fixture_iperf){fixture_listeners(kind);for(;;)pause_briefly();}
  if(equal(kind,"sequence-error")){
    pause_briefly();pause_briefly();
    const char *wrong="Server listening on 5001 (test #3)\n";
    call(LINUX_SYS_write,1,(word)wrong,length(wrong),0);
  }
  if(equal(kind,"next-listen-ready")){
    char next[]="Server listening on 5001 (test #2)\n";
    for(int n=2;n<=6;n++){
      for(int i=0;i<5;i++){pause_briefly();}
      for(unsigned j=0;j<length(next);j++)if(next[j]=='#')next[j+1]='0'+n;
      call(LINUX_SYS_write,1,(word)next,length(next),0);
    }
  }
  for(;;)pause_briefly();
}
'''

SUBMISSION_SETUP = r'''
  if (candidate && fixture_kind) {
    fixture_iperf = iperf_candidate;
    if (fixture_iperf && call(LINUX_SYS_pipe2, (word)fixture_gate, 0x80000, 0, 0)) finish(94);
    struct stat64 st;
    if (equal(fixture_kind, "verify-absent"))
      finish(statpath(MUSL_INTERP, &st) == -2 &&
             (!fixture_iperf || statpath("/tmp", &st) == -2) ? 0 : 95);
    if (equal(fixture_kind,"verify-occupied-tmp")) {
      if (statpath(MUSL_INTERP, &st) != -2 || statpath("/tmp", &st) || (st.mode & 0170000) != 0100000)
        finish(95);
      finish(call(LINUX_SYS_unlinkat, AT_FDCWD, (word)"/tmp", 0, 0) ? 97 : 0);
    }
    if (equal(fixture_kind, "verify-borrowed") || equal(fixture_kind, "verify-wrong")) {
      int rc = verify_musl_link();
      int valid = equal(fixture_kind, "verify-borrowed") ? rc == 0 : rc == -EEXIST;
      if (!valid || statpath(MUSL_INTERP, &st) || (st.mode & 0170000) != 0120000) finish(96);
      if (fixture_iperf && equal(fixture_kind,"verify-borrowed")) {
        if (statpath("/tmp/fixture-owned", &st) || (st.mode & 0170000) != 0100000 ||
            call(LINUX_SYS_unlinkat, AT_FDCWD, (word)"/tmp/fixture-owned", 0, 0) ||
            call(LINUX_SYS_unlinkat, AT_FDCWD, (word)"/tmp", 0x200, 0)) finish(96);
      }
      finish(call(LINUX_SYS_unlinkat, AT_FDCWD, (word)MUSL_INTERP, 0, 0) ? 97 : 0);
    }
    if (equal(fixture_kind,"occupied-tmp")) {
      int fd=call(LINUX_SYS_openat,AT_FDCWD,(word)"/tmp",0x800c1,0600);
      if(fd<0)finish(98);
      closefd(fd);
    }
    if (equal(fixture_kind, "borrowed-alias") || equal(fixture_kind, "wrong-alias")) {
      long rc = call(LINUX_SYS_mkdirat, AT_FDCWD, (word)MUSL_LIB_DIR, 0755, 0);
      if (rc && rc != -EEXIST) finish(98);
      const char *target = equal(fixture_kind, "borrowed-alias") ? MUSL_LOADER : "/musl/busybox";
      if (call(LINUX_SYS_symlinkat, (word)target, AT_FDCWD, (word)MUSL_INTERP, 0)) finish(99);
      if (fixture_iperf && equal(fixture_kind,"borrowed-alias")) {
        if(call(LINUX_SYS_mkdirat,AT_FDCWD,(word)"/tmp",0755,0))finish(99);
        int fd=call(LINUX_SYS_openat,AT_FDCWD,(word)"/tmp/fixture-owned",0x800c1,0600);
        if(fd<0)finish(99);
        closefd(fd);
      }
    }
  }
'''


def save(path, value):
    Path(path).write_text(json.dumps(value, indent=2) + '\n')


def sha(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def replace(text, old, new):
    if text.count(old) != 1:
        raise ValueError('fixture anchor mismatch: ' + old[:80])
    return text.replace(old, new)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--source', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--resources', type=Path, required=True)
    p.add_argument('--cpus', type=int, nargs='+', default=[1, 4], choices=range(1, 5))
    p.add_argument('--suite', choices=(*MODES, 'both'), default='iperf-ready')
    args = p.parse_args()
    suites = ('iperf-ready', 'netperf-ready') if args.suite == 'both' else (args.suite,)
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    root = out / 'source'
    root.mkdir()
    with tarfile.open(args.source) as archive:
        archive.extractall(root, filter='data')
    user = root / 'user/linux_netbench.c'
    original = user.read_text()
    private = replace(original, '// Foreground startup and the copied script form a distinct diagnostic identity.',
                      FIXTURE+'\n// Foreground startup and the copied script form a distinct diagnostic identity.')
    private = replace(private, '      char *args[] = {"iperf3", "-s", "-p", "5001", "--forceflush", 0};',
                      '      char *args[] = {"iperf3", "-s", "-p", "5001", "--forceflush", 0};\n'
                      '      if(fixture_kind)ready_fixture(fixture_kind, netperf);')
    private = replace(private, '      char *args[] = {"busybox", "ash", path, 0};',
                      '      char *args[] = {"busybox", "ash", path, 0};\n'
                      '      if(fixture_kind){\n'
                      '        char token[2];\n'
                      '        if(call(LINUX_SYS_read,0,(word)token,2,0)!=2||token[0]!=\'1\')finish(91);\n'
                      '        if(equal(fixture_kind,"next-listen-timeout")){\n'
                      '          call(LINUX_SYS_read,0,(word)token,2,0);finish(92);\n'
                      '        }\n'
                      '        if(equal(fixture_kind,"next-listen-ready")){\n'
                      '          for(int n=2;n<=6;n++){\n'
                      '            if(call(LINUX_SYS_read,0,(word)token,2,0)!=2||token[0]!=\'0\'+n)finish(93);\n'
                      '          }finish(0);\n'
                      '        }\n'
                      '        if(equal(fixture_kind,"ready-exit")||equal(fixture_kind,"runtime-timeout")||\n'
                      '           equal(fixture_kind,"sequence-error"))\n'
                      '          for(;;)pause_briefly();\n'
                      '        for(int i=0;i<10;i++){pause_briefly();}\n        finish(0);\n'
                      '      }')
    ready_call = '  if (iperf_ready || netperf_ready) run_ready(musl, owner, budget, netperf_ready);'
    candidate_call = '  if (candidate) run_submission_candidate(musl, budget, iperf_candidate);'
    if any(suite.endswith('-submit') for suite in suites):
        # The injected branches change inlining. GCC otherwise emits libc
        # memset for the legacy path buffer, which ready_script fills before use.
        private = replace(private, '  char path[64] = {0};', '  char path[64];')
        exec_child = '  call(LINUX_SYS_execve, (word)args[0], (word)args, (word)env, 0);'
        private = replace(private, exec_child,
                          '  if(fixture_kind){\n'
                          '    if(pipefd)ready_fixture(fixture_kind,!fixture_iperf);\n'
                          '    if(equal(fixture_kind,"ready-exit")||equal(fixture_kind,"runtime-timeout"))\n'
                          '      for(;;)pause_briefly();\n'
                          '    if(equal(fixture_kind,"pipe-pressure"))\n'
                          '      for(int i=0;i<2;i++)pause_briefly();\n'
                          '    if(fixture_iperf && call(LINUX_SYS_write,fixture_gate[1],(word)"1",1,0)!=1)finish(93);\n'
                          '    finish(equal(fixture_kind,"client-error")?42:0);\n'
                          '  }\n' + exec_child)
        private = replace(private, candidate_call,
                          '  fixture_kind=argc>4?argv[4]:0;\n' + SUBMISSION_SETUP + candidate_call)
    else:
        private = replace(private, ready_call, '  fixture_kind=argc>4?argv[4]:0;\n' + ready_call)
    user.write_text(private)
    (out / 'private-user.patch').write_text(''.join(difflib.unified_diff(
        original.splitlines(True), private.splitlines(True),
        fromfile='product/user/linux_netbench.c', tofile='fixture/user/linux_netbench.c')))
    kernel = {str(f.relative_to(root)): sha(f) for f in (root / 'kernel').rglob('*') if f.is_file()}
    save(out / 'kernel-inputs.json', kernel)
    manifest = json.loads((root / 'scripts/boot/netbench-inputs.json').read_text())
    results = []
    for profile, arch in [('riscv-qemu', 'riscv64'), ('loongarch-qemu', 'loongarch64')]:
        disk = args.resources.resolve() / (arch + '.img')
        before = sha(disk)
        assert before == manifest[profile]['image_sha256']
        argv = ['make', '-j4', 'build', 'PROFILE='+profile, 'TEST_PROGRAMS=linux_netbench']
        save(out / (profile+'-build-command.json'), argv)
        with (out / (profile+'-build.log')).open('wb') as log:
            subprocess.run(argv, cwd=root, stdout=log, stderr=subprocess.STDOUT, check=True)
        spec = importlib.util.spec_from_file_location('ready_smoke_'+arch, root / 'scripts/boot/smoke.py')
        smoke = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(smoke)
        qemu = '/qemu-9.2.1/bin/qemu-system-' + arch
        version = subprocess.check_output([qemu, '--version'], text=True)
        assert 'version 9.2.1' in version
        os.environ['QEMU_RISCV' if arch == 'riscv64' else 'QEMU_LOONGARCH'] = qemu
        previous = Path.cwd()
        os.chdir(root)
        try:
            for cpus in args.cpus:
                dest = out / f'{profile}-{cpus}'
                dest.mkdir()
                command = smoke.command(profile, cpus, disk=disk, memory='256M')
                save(dest / 'command.json', command)
                (dest / 'qemu-version.txt').write_text(version)
                guest = smoke.Guest(command, dest / 'guest.log')
                try:
                    guest.expect(b'$ ', 120)
                    for suite, (mode, budget, startup, code) in (
                            (suite, mode) for suite in suites for mode in MODES[suite]):
                        begin = len(guest.data)
                        guest.send(f'linux_run /linux_netbench musl {suite} {budget} {mode}')
                        guest.expect(b'linux-run: /linux_netbench exit=', budget+20)
                        guest.expect(b'\n', 5)
                        guest.expect(b'$ ', 5)
                        body = bytes(guest.data[begin:])
                        stem = f'{suite}-{mode}' if len(suites) > 1 else mode
                        (dest / (stem+'.log')).write_bytes(body)
                        cleanup = -110 if mode == 'straggler' else 0
                        stages = [('netbench: startup=', startup),
                                  ('netbench: child_exit=', 0 if cleanup else code),
                                  ('netbench: cleanup=', cleanup),
                                  ('linux-run: /linux_netbench exit=', code)]
                        if suite.endswith('-submit'):
                            stages.append(('netbench: children_closed=', cleanup))
                            if cleanup:
                                assert b'netbench: paths_released=' not in body and b'netbench: ports_rebound=' not in body
                                assert re.search(rb'^netbench: fixture_worker=[1-9]\d*\r?$', body, re.M)
                            else:
                                stages.extend([('netbench: paths_released=', 0), ('netbench: ports_rebound=', 0)])
                            if mode == 'client-error':
                                count = 6 if suite == 'iperf-submit' else 5
                                assert re.findall(rb'^netbench: scenario_exit=(\d+)\r?$', body, re.M) == [b'42'] * count
                            if suite == 'iperf-submit':
                                receipts = re.findall(rb'^netbench: listen_at_case=(\d+)\r?$', body, re.M)
                                count = 0 if startup else 1 if mode in (
                                    'ready-exit', 'runtime-timeout', 'next-listen-timeout',
                                    'sequence-error', 'premature-listen') else 6
                                assert receipts == [str(n).encode() for n in range(1, count + 1)], (mode, receipts)
                                if mode in ('sequence-error', 'premature-listen'):
                                    assert b'netbench: runtime=-71' in body
                            probe = {'split-output': 'verify-absent', 'borrowed-alias': 'verify-borrowed',
                                     'wrong-alias': 'verify-wrong', 'occupied-tmp': 'verify-occupied-tmp'}.get(mode)
                            if probe:
                                begin_probe = len(guest.data)
                                guest.send(f'linux_run /linux_netbench musl {suite} 5 {probe}')
                                guest.expect(b'linux-run: /linux_netbench exit=0', 20)
                                guest.expect(b'$ ', 5)
                                (dest / f'{probe}.log').write_bytes(guest.data[begin_probe:])
                        else:
                            stages.append(('netbench: private_script_removed=', 0))
                        for prefix, value in stages:
                            found = re.findall(rb'^'+re.escape(prefix.encode())+rb'(-?\d+)\r?$', body, re.M)
                            assert found == [str(value).encode()], (mode, prefix, found, body[-2000:])
                        assert not re.search(rb'panic:|usertrap(?:\(\))?:|BOOT-FAIL:', body)
                        if mode == 'pipe-pressure':
                            drained = re.findall(rb'^netbench: server_output_bytes=(\d+)\r?$', body, re.M)
                            assert len(drained) == 1 and int(drained[0]) > 4096, drained
                        if mode == 'next-listen-ready':
                            assert re.findall(rb'^netbench: server_ready_count=(\d+)\r?$', body, re.M) == [b'6']
                        if suite in ('netperf-ready', 'netperf-submit'):
                            assert re.findall(rb'^netbench: server_ready_count=(\d+)\r?$', body, re.M) == [
                                b'0' if startup else b'1']
                        phases = re.findall(rb'^netbench: timeout_phase=(\d+)\r?$', body, re.M)
                        expected_phase = ([b'1'] if mode in ('never-ready', 'wrong-listener') else [b'2']
                                          if mode in ('runtime-timeout', 'next-listen-timeout') else [])
                        assert phases == expected_phase, (mode, phases)
                        results.append({'profile': profile, 'cpus': cpus, 'suite': suite, 'mode': mode,
                                        'startup': startup, 'exit': code, 'status': 'passed'})
                        save(out / 'results.json', results)
                        print(profile, cpus, suite, mode, 'passed', flush=True)
                finally:
                    guest.close()
        finally:
            os.chdir(previous)
        assert sha(disk) == before
    assert kernel == {str(f.relative_to(root)): sha(f) for f in (root / 'kernel').rglob('*') if f.is_file()}
    save(out / 'verification.json', {'source_archive_sha256': sha(args.source),
                                    'private_user_overlay_only': True, 'kernel_inputs_unchanged': True,
                                    'official_disks_unchanged': True, 'official_credit': False,
                                    'checks': len(results), 'results': results})


if __name__ == '__main__':
    main()
