"""Container entry for docker-run-plus.sh. All machine-readable results are local."""
import json
from pathlib import Path
import re
import subprocess
import sys

import submission
from plus_scores import replay, score_group
from smoke import Guest, command

OUT = Path('/results')
DISK = Path('/disk.img')
LIBCS = ('musl', 'glibc')
EXTRA = ('iperf', 'netperf', 'cyclictest', 'ltp', 'lmbench')
LTP = ('getpid01', 'getppid01', 'getuid01', 'getgid01')


def write(path, data):
    path.write_text(json.dumps(data, indent=2, ensure_ascii=False) + '\n')


def shell_command(guest, text, timeout):
    # The echo is split so that the serial line editor cannot echo the token.
    start = len(guest.data)
    guest.send(text + "; echo PLUS''_EXIT=$?")
    guest.expect(b'PLUS_EXIT=', timeout)
    guest.expect(b'\n', 5)
    body = bytes(guest.data[start:guest.cursor])
    code = re.search(rb'PLUS_EXIT=(\d+)\r?\n', body)
    if not code:
        raise RuntimeError('missing shell exit status')
    return int(code[1]), body


def shell_case(profile, libc, suite, case, timeout):
    out = OUT / suite / libc / case
    out.mkdir(parents=True)
    guest = None
    try:
        argv = command(profile, 1, disk=str(DISK), memory='1G')
        write(out / 'command.json', argv)
        guest = Guest(argv, out / 'guest.log')
        guest.expect(b'$ ', 120)
        guest.send('linux_run /glibc/busybox sh')
        setup = [f'export PATH=/{libc}:/bin', f'export LD_LIBRARY_PATH=/{libc}/lib',
                 f'cd /{libc}', './busybox mkdir -p /tmp /var/tmp /bin']
        applets = {'cyclictest': ('sleep',), 'ltp': (), 'lmbench': ('cp', 'sh')}
        setup.extend(f'./busybox ln -sf /{libc}/busybox /bin/{name}' for name in applets[suite])
        if suite == 'lmbench':
            # BusyBox's "loud" option clears MS_SILENT. The guest accepts flags=0 for RW.
            setup.append('./busybox mount -n -o loud -t ext4 /dev/vda3 /var/tmp')
        if libc == 'musl':
            d = '/lib' if profile == 'riscv-qemu' else '/lib64'
            loaders = ('ld-musl-riscv64.so.1', 'ld-musl-riscv64-sf.so.1') if d == '/lib' else ('ld-musl-loongarch-lp64d.so.1',)
            setup.append('./busybox mkdir -p ' + d)
            setup.extend('./busybox ln -sf /musl/lib/libc.so ' + d + '/' + name for name in loaders)
        for step in setup:
            if shell_command(guest, step, 20)[0]:
                return dict(status='setup-failed', command=step)
        invocation = ('./ltp/testcases/bin/' + case if suite == 'ltp'
                      else './busybox sh ./' + suite + '_testcode.sh')
        code, body = shell_command(guest, invocation, timeout)
        text = body.decode(errors='replace')
        if code == 127:
            return dict(status='missing-or-exec-failed', exit=code)
        if suite == 'ltp':
            passed = 'TPASS' in text and not re.search(r'TFAIL|TBROK|TCONF', text)
            if not passed:
                reason = next((line for line in text.splitlines() if re.search(r'TFAIL|TBROK|TCONF', line)),
                              'no TPASS record')
                return dict(status='failed', exit=code, detail=reason)
        elif suite == 'cyclictest':
            scenarios = re.findall(r'====== cyclictest (\w+) end: success ======', text)
            passed = (set(scenarios) == {'NO_STRESS_P1', 'NO_STRESS_P8', 'STRESS_P1', 'STRESS_P8'}
                      and 'kill hackbench: success' in text and len(re.findall(r'Max:\s*\d+', text)) >= 18)
        else:
            if code or 'TEST GROUP END lmbench' not in text:
                return dict(status='failed', exit=code)
            workload_error = next((line for line in text.splitlines() if
                                   "can't execute '/tmp/hello'" in line or
                                   line.startswith(('msync: Function not implemented', 'balloc: out of blocks'))), None)
            judge = Path('/judges') / f'judge_lmbench-{libc}.py'
            if not judge.exists():
                if workload_error:
                    return dict(status='failed', exit=code, detail=workload_error)
                return dict(status='completed-unscored', exit=code)
            scored = score_group(body, judge)
            if workload_error:
                return dict(status='failed', exit=code, detail=workload_error, reference=scored)
            status = scored['status']
            if status == 'scored':
                status = 'passed' if scored['items'] == scored['positive_items'] == 36 else 'partial'
            return dict(status=status, exit=code, reference=scored)
        return dict(status='passed' if passed and code == 0 else 'failed', exit=code)
    except (OSError, RuntimeError) as exc:
        return dict(status='timeout' if str(exc).startswith('timeout ') else 'error', detail=str(exc)[-1200:])
    finally:
        if guest is not None:
            guest.close()


def main(profile, suite, timeout):
    summary = {}
    expected = json.loads(Path('scripts/boot/netbench-inputs.json').read_text())
    before = submission.digest(DISK)
    if before != expected[profile]['image_sha256']:
        raise ValueError('official image checksum mismatch')
    write(OUT / 'input.json', dict(profile=profile, sha256=before, selection=suite,
                                   script_timeout=timeout, ltp_cases=list(LTP)))

    def record(name, result):
        summary[name] = result
        write(OUT / 'summary.json', summary)
        print(name, result['status'], flush=True)

    if suite in ('all', 'ltp'):
        with (OUT / 'image-cases.tsv').open('wb') as listing:
            inventory = subprocess.run(['bash', 'scripts/inventory-image-cases.sh', str(DISK)], stdout=listing)
        if inventory.returncode:
            record('image-inventory', dict(status='failed', exit=inventory.returncode))

    if suite in ('all', 'platform'):
        try:
            target = 'submission-riscv' if profile == 'riscv-qemu' else 'submission-loongarch'
            subprocess.run(['make', '-j4', target], check=True)
            failed = submission.run(profile, DISK, OUT / 'platform', 4200)
            record('platform', dict(status='failed' if failed else 'passed', report='platform/summary.json'))
        except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as exc:
            record('platform', dict(status='error', detail=str(exc)))

    built = False
    if suite != 'platform':
        build = subprocess.run(['make', '-j4', 'build', 'PROFILE=' + profile, 'TEST_PROGRAMS=linux_netbench'])
        built = build.returncode == 0
        if not built:
            record('build', dict(status='failed', exit=build.returncode))
    if built:
        for group in EXTRA if suite == 'all' else (suite,):
            if group in ('iperf', 'netperf'):
                rc = subprocess.run([sys.executable, 'scripts/boot/netbench.py', '--profile', profile,
                                     '--disk', str(DISK), '--suite', group + '-submit',
                                     '--logs', str(OUT / group)]).returncode
                record(group, dict(status='failed' if rc else 'passed', exit=rc))
            else:
                for libc in LIBCS:
                    for case in LTP if group == 'ltp' else (group,):
                        record('/'.join((group, libc, case)), shell_case(profile, libc, group, case, timeout))
    if submission.digest(DISK) != before:
        raise RuntimeError('source image changed')
    if Path('/judges').is_dir():
        write(OUT / 'scores.json', replay(OUT, Path('/judges')))
    return int(any(row['status'] != 'passed' for row in summary.values()))


if __name__ == '__main__':
    raise SystemExit(main(sys.argv[1], sys.argv[2], int(sys.argv[3])))
