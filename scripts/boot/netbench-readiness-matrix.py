#!/usr/bin/env python3
"""Check the optional iperf-ready supervisor with private user-only fixtures.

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

MODES = [('early-exit', 5, -32, 125), ('never-ready', 5, -110, 124),
         ('partial-eof', 5, -32, 125), ('overlong', 5, -7, 125),
         ('ready-exit', 5, 0, 125), ('runtime-timeout', 1, 0, 124),
         ('split-output', 5, 0, 0), ('pipe-pressure', 5, 0, 0),
         ('next-listen-timeout', 1, 0, 124), ('sequence-error', 5, 0, 125),
         ('next-listen-ready', 5, 0, 0)]
FIXTURE = r'''
static const char *fixture_kind;
static void __attribute__((noreturn)) ready_fixture(const char *kind)
{
  const char *marker="Server listening on 5001 (test #1)\n";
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
    for(;;)call(LINUX_SYS_write,1,(word)data,sizeof(data),0);
  }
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
    args = p.parse_args()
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
                      '      if(fixture_kind)ready_fixture(fixture_kind);')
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
    private = replace(private, '  if (ready) run_ready(musl, owner, budget);',
                      '  fixture_kind=argc>4?argv[4]:0;\n  if (ready) run_ready(musl, owner, budget);')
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
                    for mode, budget, startup, code in MODES:
                        begin = len(guest.data)
                        guest.send(f'linux_run /linux_netbench musl iperf-ready {budget} {mode}')
                        guest.expect(b'linux-run: /linux_netbench exit=', budget+20)
                        guest.expect(b'\n', 5)
                        guest.expect(b'$ ', 5)
                        body = bytes(guest.data[begin:])
                        (dest / (mode+'.log')).write_bytes(body)
                        for prefix, value in [('netbench: startup=', startup),
                                              ('netbench: child_exit=', code),
                                              ('netbench: cleanup=', 0),
                                              ('netbench: private_script_removed=', 0),
                                              ('linux-run: /linux_netbench exit=', code)]:
                            found = re.findall(rb'^'+re.escape(prefix.encode())+rb'(-?\d+)\r?$', body, re.M)
                            assert found == [str(value).encode()], (mode, prefix, found, body[-2000:])
                        assert not re.search(rb'panic:|usertrap(?:\(\))?:|BOOT-FAIL:', body)
                        if mode == 'pipe-pressure':
                            drained = re.findall(rb'^netbench: server_output_bytes=(\d+)\r?$', body, re.M)
                            assert len(drained) == 1 and int(drained[0]) > 4096, drained
                        if mode == 'next-listen-ready':
                            assert re.findall(rb'^netbench: server_ready_count=(\d+)\r?$', body, re.M) == [b'6']
                        phases = re.findall(rb'^netbench: timeout_phase=(\d+)\r?$', body, re.M)
                        expected_phase = ([b'1'] if mode == 'never-ready' else [b'2']
                                          if mode in ('runtime-timeout', 'next-listen-timeout') else [])
                        assert phases == expected_phase, (mode, phases)
                        results.append({'profile': profile, 'cpus': cpus, 'mode': mode,
                                        'startup': startup, 'exit': code, 'status': 'passed'})
                        save(out / 'results.json', results)
                        print(profile, cpus, mode, 'passed', flush=True)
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
