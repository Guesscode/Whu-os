"""Container entry for docker-run-plus.sh. All machine-readable results are local."""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import time

import submission
from plus_scores import replay, score_group
from smoke import Guest, command

OUT = Path('/results')
DISK = Path('/disk.img')
LIBCS = ('musl', 'glibc')
EXTRA = ('iperf', 'netperf', 'cyclictest', 'ltp', 'lmbench')
LTP_MANIFEST = Path('scripts/boot/ltp-cases.json')


def ltp_cases():
    manifest = json.loads(LTP_MANIFEST.read_text())
    if manifest.get('schema_version') != 1 or not isinstance(manifest.get('selected'), list):
        raise ValueError(f'invalid LTP case manifest: {LTP_MANIFEST}')
    names = [case.get('name') for case in manifest['selected']]
    if not names or any(not isinstance(name, str) or not name for name in names):
        raise ValueError(f'LTP manifest has no valid selected cases: {LTP_MANIFEST}')
    if len(names) != len(set(names)):
        raise ValueError(f'LTP manifest contains duplicate selected cases: {LTP_MANIFEST}')
    return manifest, names


def classify_ltp(text, exit_code):
    tokens = re.findall(r'\b(TPASS|TFAIL|TBROK|TCONF|TWARN)\b', text)
    counts = {name: tokens.count(name) for name in ('TPASS', 'TFAIL', 'TBROK', 'TCONF', 'TWARN')}
    unimplemented = sorted({int(number) for number in re.findall(
        r'linux syscall (\d+) not implemented', text)})
    result = dict(exit=exit_code, results=counts,
                  unimplemented_syscalls=unimplemented)
    if counts['TBROK']:
        result['status'] = 'broken'
    elif counts['TFAIL']:
        result['status'] = 'failed'
    elif counts['TCONF']:
        result['status'] = 'conf' if not counts['TPASS'] else 'partial'
    elif counts['TPASS']:
        result['status'] = 'partial' if exit_code or counts['TWARN'] else 'passed'
    elif counts['TWARN']:
        result['status'] = 'warning'
    elif exit_code:
        result['status'] = 'failed'
    else:
        result['status'] = 'no-result'
    result['detail'] = next((line for line in text.splitlines()
                             if re.search(r'\b(TFAIL|TBROK|TCONF)\b', line)), None)
    return result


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


def cleanup_ltp_tempdirs(guest, timeout=20):
    """Remove only LTP-owned temp paths left behind by a prior case."""
    command = ('for p in /tmp/LTP_* /dev/shm/ltp_*; do '
               '[ -e "$p" ] || continue; ./busybox rm -rf "$p" || exit $?; done')
    code, body = shell_command(guest, command, timeout)
    if code:
        raise RuntimeError(f'LTP temporary-path cleanup failed ({code}): '
                           f'{body.decode(errors="replace")[-500:]}')


def ltp_environment(libc):
    return [f'export LTPROOT=/{libc}/ltp TMPDIR=/tmp',
            f'export PATH=/{libc}/ltp/testcases/bin:/{libc}:/bin',
            './busybox mkdir -p /dev/shm',
            f'./busybox ln -sf /{libc}/busybox /bin/sh',
            f'./busybox ln -sf /{libc}/busybox /bin/cp',
            './busybox mount -n -o loud -t ext4 /dev/vda3 /tmp']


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
        if suite == 'ltp':
            setup.extend(ltp_environment(libc))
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
        if suite == 'ltp':
            (out / 'case.log').write_bytes(body)
        if code == 127:
            return dict(status='missing-or-exec-failed', exit=code)
        if suite == 'ltp':
            return classify_ltp(text, code)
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


def shell_ltp_batch(profile, libc, cases, timeout):
    """Run selected LTP binaries sequentially in one guest, like the suite wrapper."""
    guest = None
    results = {}
    out_root = OUT / 'ltp' / libc
    out_root.mkdir(parents=True, exist_ok=True)
    try:
        argv = command(profile, 1, disk=str(DISK), memory='1G')
        guest = Guest(argv, out_root / 'batch-guest.log')
        guest.expect(b'$ ', 120)
        guest.send('linux_run /glibc/busybox sh')
        setup = [f'export PATH=/{libc}:/bin', f'export LD_LIBRARY_PATH=/{libc}/lib',
                 f'cd /{libc}', './busybox mkdir -p /tmp /var/tmp /bin']
        setup.extend(ltp_environment(libc))
        if libc == 'musl':
            d = '/lib' if profile == 'riscv-qemu' else '/lib64'
            loaders = ('ld-musl-riscv64.so.1', 'ld-musl-riscv64-sf.so.1') if d == '/lib' else ('ld-musl-loongarch-lp64d.so.1',)
            setup.append('./busybox mkdir -p ' + d)
            setup.extend('./busybox ln -sf /musl/lib/libc.so ' + d + '/' + name for name in loaders)
        for step in setup:
            code, body = shell_command(guest, step, 20)
            if code:
                raise RuntimeError(f'LTP batch setup failed ({code}): {step}')
        for case in cases:
            out = out_root / case
            out.mkdir(parents=True)
            write(out / 'command.json', dict(qemu=argv, invocation=f'./ltp/testcases/bin/{case}',
                                             batch=True, timeout=timeout, libc=libc,
                                             pre_case_cleanup=['/tmp/LTP_*', '/dev/shm/ltp_*']))
            try:
                cleanup_ltp_tempdirs(guest)
                code, body = shell_command(guest, f'./ltp/testcases/bin/{case}', timeout)
                (out / 'guest.log').write_bytes(body)
                text = body.decode(errors='replace')
                if code == 127:
                    results[case] = dict(status='missing-or-exec-failed', exit=code)
                else:
                    results[case] = classify_ltp(text, code)
            except (OSError, RuntimeError) as exc:
                results[case] = dict(status='timeout' if str(exc).startswith('timeout ') else 'error',
                                     detail=str(exc)[-1200:])
                raise
    except (OSError, RuntimeError) as exc:
        for case in cases:
            if case not in results:
                results[case] = dict(status='not-run-batch-aborted', detail=str(exc)[-1200:])
    finally:
        if guest is not None:
            guest.close()
    return results


def shell_ltp_full(profile, libc, timeout):
    """Mirror ltp_testcode.sh: invoke every regular file in testcases/bin."""
    guest = None
    results = {}
    out_root = OUT / 'ltp-full' / libc
    out_root.mkdir(parents=True, exist_ok=True)
    case_timeout = int(os.environ.get('LTP_CASE_TIMEOUT', '120'))
    started = time.monotonic()
    guest_number = 0
    tsv = OUT / 'image-cases.tsv'
    cases = []
    with tsv.open() as stream:
        for row in stream:
            fields = row.rstrip('\n').split('\t')
            if len(fields) == 4 and fields[0] == libc and fields[1] == 'ltp':
                cases.append(fields[3])
    case_filter = os.environ.get('LTP_CASE_FILTER', '').strip()
    requested = []
    if case_filter:
        requested = [name.strip() for name in case_filter.split(',') if name.strip()]
        if not requested or len(requested) != len(set(requested)):
            raise ValueError('LTP_CASE_FILTER must contain unique comma-separated basenames')
        missing = sorted(set(requested) - set(cases))
        if missing:
            raise ValueError(f'LTP_CASE_FILTER names are absent from the image: {missing}')
        selected = set(requested)
        cases = [case for case in cases if case in selected]

    def boot_guest():
        nonlocal guest_number
        guest_number += 1
        argv = command(profile, 1, disk=str(DISK), memory='1G')
        path = out_root / f'batch-guest-{guest_number:04d}.log'
        current = Guest(argv, path)
        current.expect(b'$ ', 120)
        current.send('linux_run /glibc/busybox sh')
        setup = [f'export PATH=/{libc}:/bin', f'export LD_LIBRARY_PATH=/{libc}/lib',
                 f'cd /{libc}', './busybox mkdir -p /tmp /var/tmp /bin']
        setup.extend(ltp_environment(libc))
        if libc == 'musl':
            d = '/lib' if profile == 'riscv-qemu' else '/lib64'
            loaders = ('ld-musl-riscv64.so.1', 'ld-musl-riscv64-sf.so.1') if d == '/lib' else ('ld-musl-loongarch-lp64d.so.1',)
            setup.append('./busybox mkdir -p ' + d)
            setup.extend('./busybox ln -sf /musl/lib/libc.so ' + d + '/' + name for name in loaders)
        for step in setup:
            code, _ = shell_command(current, step, 20)
            if code:
                current.close()
                raise RuntimeError(f'LTP full setup failed ({code}): {step}')
        return current, argv

    try:
        guest, argv = boot_guest()
        for index, case in enumerate(cases):
            if time.monotonic() - started >= timeout:
                for pending in cases[index:]:
                    results[pending] = dict(status='not-run-suite-timeout')
                break
            out = out_root / case
            out.mkdir(parents=True, exist_ok=True)
            invocation = f'./ltp/testcases/bin/{case}'
            write(out / 'command.json', dict(qemu=argv, invocation=invocation,
                 guest_number=guest_number, case_timeout=case_timeout, libc=libc,
                 pre_case_cleanup=['/tmp/LTP_*', '/dev/shm/ltp_*']))
            start = len(guest.data)
            try:
                cleanup_ltp_tempdirs(guest)
                code, body = shell_command(guest, invocation, case_timeout)
                text = body.decode(errors='replace')
                results[case] = (dict(status='missing-or-exec-failed', exit=code)
                                 if code == 127 else classify_ltp(text, code))
            except (OSError, RuntimeError) as exc:
                body = bytes(guest.data[start:])
                detail = str(exc)[-1200:]
                status = 'timeout' if detail.startswith('timeout ') else 'error'
                results[case] = dict(status=status, detail=detail)
                guest.close()
                guest = None
                # A timed-out or crashed test may have left the guest unusable.
                # Restart it before the next binary so one hang cannot hide the rest.
                if index + 1 < len(cases) and time.monotonic() - started < timeout:
                    guest, argv = boot_guest()
            (out / 'guest.log').write_bytes(body)
            if index % 25 == 0 or index + 1 == len(cases):
                write(out_root / 'full-summary.json', dict(
                    completed=len(results), total_cases=len(cases), guest_restarts=guest_number - 1,
                    per_case_timeout=case_timeout, suite_timeout=timeout,
                    case_filter=requested if case_filter else None,
                    statuses={status: sum(r.get('status') == status for r in results.values())
                              for status in sorted({r.get('status') for r in results.values()})}))
    except (OSError, RuntimeError) as exc:
        results['_runner'] = dict(status='error', detail=str(exc)[-1200:])
    finally:
        if guest is not None:
            guest.close()
    return results


def score_ltp_runs(suite, results, judges):
    """Replay case output, preserving the guest exit code and native Summary."""
    root = OUT / ('ltp-full' if suite == 'ltp-full' else 'ltp')
    log_name = 'guest.log' if suite in ('ltp-batch', 'ltp-full') else 'case.log'
    groups = {}
    for libc in LIBCS:
        prefix = f'ltp/{libc}/'
        completed = []
        missing = []
        body = bytearray()
        for key, row in results.items():
            if not key.startswith(prefix):
                continue
            name = key[len(prefix):]
            log = root / libc / name / log_name
            if 'exit' not in row or not log.is_file():
                missing.append(name)
                continue
            body.extend(f'RUN LTP CASE {name}\n'.encode())
            body.extend(log.read_bytes().replace(b'\r\n', b'\n').rstrip(b'\n'))
            body.extend(f'\nFAIL LTP CASE {name} : {row["exit"]}\n'.encode())
            completed.append(name)
        reference = (score_group(body, judges / f'judge_ltp-{libc}.py')
                     if completed else dict(status='no-completed-cases'))
        if reference['status'] == 'scored' and [row['name'] for row in reference['cases']] != completed:
            reference.update(status='judge-output-mismatch', points=None)
        groups[libc] = dict(reference, source=suite, unscored_cases=missing)
    return groups


def main(profile, suite, timeout):
    summary = {}
    ltp_manifest, ltp_selection = (ltp_cases() if suite in ('all', 'ltp', 'ltp-batch') else (None, []))
    expected = json.loads(Path('scripts/boot/netbench-inputs.json').read_text())
    before = submission.digest(DISK)
    if before != expected[profile]['image_sha256']:
        raise ValueError('official image checksum mismatch')
    write(OUT / 'input.json', dict(profile=profile, sha256=before, selection=suite,
                                   script_timeout=timeout,
                                   ltp_manifest=(dict(path=str(LTP_MANIFEST),
                                                      release=ltp_manifest['ltp_release'],
                                                      scope=ltp_manifest['scope'],
                                                      selected=ltp_manifest['selected'],
                                                      deferred=ltp_manifest['deferred'])
                                                 if ltp_manifest else None),
                                   ltp_cases=ltp_selection,
                                   ltp_case_filter=os.environ.get('LTP_CASE_FILTER') or None))

    def record(name, result):
        summary[name] = result
        write(OUT / 'summary.json', summary)
        print(name, result['status'], flush=True)

    if suite in ('all', 'ltp', 'ltp-batch', 'ltp-full'):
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
        build_args = ['make', '-j4', 'build', 'PROFILE=' + profile]
        if suite in ('all', 'iperf', 'netperf'):
            build_args.append('TEST_PROGRAMS=linux_netbench')
        build = subprocess.run(build_args)
        built = build.returncode == 0
        if not built:
            record('build', dict(status='failed', exit=build.returncode))
    if built:
        for group in EXTRA if suite == 'all' else (('ltp' if suite in ('ltp-batch', 'ltp-full') else suite),):
            if group in ('iperf', 'netperf'):
                rc = subprocess.run([sys.executable, 'scripts/boot/netbench.py', '--profile', profile,
                                     '--disk', str(DISK), '--suite', group + '-submit',
                                     '--logs', str(OUT / group)]).returncode
                record(group, dict(status='failed' if rc else 'passed', exit=rc))
            else:
                for libc in LIBCS:
                    if group == 'ltp' and suite == 'ltp-full':
                        batch_results = shell_ltp_full(profile, libc, timeout)
                        for case, result in batch_results.items():
                            record('/'.join((group, libc, case)), result)
                    elif group == 'ltp' and suite == 'ltp-batch':
                        batch_results = shell_ltp_batch(profile, libc, ltp_selection, timeout)
                        for case in ltp_selection:
                            record('/'.join((group, libc, case)), batch_results[case])
                    else:
                        for case in ltp_selection if group == 'ltp' else (group,):
                            record('/'.join((group, libc, case)), shell_case(profile, libc, group, case, timeout))
    if suite in ('all', 'ltp', 'ltp-batch', 'ltp-full'):
        ltp_results = {name: result for name, result in summary.items()
                       if name.startswith('ltp/')}
        by_libc = {
            libc: sum(result.get('results', {}).get('TPASS', 0)
                      for name, result in ltp_results.items()
                      if name.startswith(f'ltp/{libc}/'))
            for libc in LIBCS
        }
        zero_exit_by_libc = {
            libc: sum(result.get('exit') == 0
                      for name, result in ltp_results.items()
                      if name.startswith(f'ltp/{libc}/'))
            for libc in LIBCS
        }
        zero_exit_with_tpass_by_libc = {
            libc: sum(result.get('exit') == 0 and
                      result.get('results', {}).get('TPASS', 0) > 0
                      for name, result in ltp_results.items()
                      if name.startswith(f'ltp/{libc}/'))
            for libc in LIBCS
        }
        strict_passed_by_libc = {
            libc: sum(result.get('status') == 'passed'
                      for name, result in ltp_results.items()
                      if name.startswith(f'ltp/{libc}/'))
            for libc in LIBCS
        }
        write(OUT / 'ltp-pass-counts.json', dict(
            profile=profile,
            metric='TPASS result-token count; not official points',
            by_libc=by_libc,
            total=sum(by_libc.values()),
            case_pass_proxy=dict(
                metric='selected LTP binary runs exiting 0; mirrors the testsuits wrapper return-code check, not an official score receipt',
                by_libc=zero_exit_by_libc,
                total=sum(zero_exit_by_libc.values())),
            zero_exit_with_tpass=dict(
                metric='selected LTP binaries exiting 0 with at least one TPASS result token; local diagnostic only',
                by_libc=zero_exit_with_tpass_by_libc,
                total=sum(zero_exit_with_tpass_by_libc.values())),
            strict_passed=dict(
                metric='no TFAIL/TBROK/TCONF/TWARN, at least one TPASS, and exit 0; local classification, not official score',
                by_libc=strict_passed_by_libc,
                total=sum(strict_passed_by_libc.values())),
            cases=ltp_results))
    if submission.digest(DISK) != before:
        raise RuntimeError('source image changed')
    judges = Path('/judges')
    if judges.is_dir():
        scores = replay(OUT, judges)
        if suite in ('all', 'ltp', 'ltp-batch', 'ltp-full'):
            ltp_scores = score_ltp_runs(suite, ltp_results, judges)
            write(OUT / 'ltp-reference-scores.json', ltp_scores)
            for libc, score in ltp_scores.items():
                if score['status'] == 'scored':
                    print(f'{profile} {libc} LTP 参考分 {score["points"]}，'
                          f'已计分 {score["items"]} 项，未计分 {len(score["unscored_cases"])} 项',
                          flush=True)
                else:
                    print(f'{profile} {libc} LTP 参考分不可用（{score["status"]}）', flush=True)
            if suite != 'all':
                scores['ltp'] = ltp_scores
        write(OUT / 'scores.json', scores)
    return int(any(row['status'] != 'passed' for row in summary.values()))


if __name__ == '__main__':
    raise SystemExit(main(sys.argv[1], sys.argv[2], int(sys.argv[3])))
