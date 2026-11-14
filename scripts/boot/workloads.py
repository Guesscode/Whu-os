#!/usr/bin/env python3
"""Bounded BusyBox probes from the actual official disk, not the whole suite."""
import argparse
import json
import os
import re
from pathlib import Path
from smoke import Guest, command, ROOT


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--profile', choices=('riscv-qemu', 'loongarch-qemu'), required=True)
    parser.add_argument('--disk', required=True)
    parser.add_argument('--logs', required=True)
    args = parser.parse_args()
    os.chdir(ROOT)
    out = Path(args.logs)
    out.mkdir(parents=True, exist_ok=True)
    probes = [('true', 0, None), ('false', 1, None),
              ('echo whu-workload', 0, 'whu-workload'), ('basename /aaa/bbb', 0, 'bbb')]
    results = []
    for libc in ('musl', 'glibc'):
        for index, (arguments, expected, evidence) in enumerate(probes):
            path = f'/{libc}/busybox'
            invocation = f'linux_run {path} {arguments}'
            cmd = command(args.profile, 1, disk=args.disk)
            stem = f'{libc}-{index}-{arguments.split()[0]}'
            (out / f'{stem}.command.json').write_text(json.dumps(cmd, indent=2) + '\n')
            guest = Guest(cmd, out / f'{stem}.log')
            result = dict(libc=libc, program=path, arguments=arguments, command=invocation,
                          expected_exit=expected, status='timeout', exit=None)
            try:
                guest.expect(b'$ ')
                start = len(guest.data)
                guest.send(invocation)
                guest.expect(f'linux-run: {path} exit='.encode(), 30)
                guest.expect(b'\n')
                guest.expect(b'$ ')
                body = bytes(guest.data[start:]).decode(errors='replace')
                match = re.search(r'linux-run: ' + re.escape(path) + r' exit=(-?\d+)', body)
                result['exit'] = int(match[1])
                result['unimplemented_syscalls'] = sorted(set(
                    int(n) for n in re.findall(r'linux syscall (\d+) not implemented', body)))
                if 'linux-run: exec failed' in body:
                    result['status'] = 'exec-failed'
                elif re.search(r'usertrap(?:\(\))?:|panic:', body):
                    result['status'] = 'guest-error'
                elif result['exit'] != expected:
                    result['status'] = 'wrong-exit'
                elif evidence and not re.search(r'(?m)^' + re.escape(evidence) + r'\r?$', body):
                    result['status'] = 'wrong-output'
                else:
                    result['status'] = 'passed'
            except Exception as error:
                result['reason'] = str(error)[-1500:]
            finally:
                guest.close()
            results.append(result)
            (out / 'results.json').write_text(json.dumps(results, indent=2) + '\n')
            print(f'{libc} {arguments}: {result["status"]}', flush=True)
    summary = {state: sum(r['status'] == state for r in results)
               for state in sorted({r['status'] for r in results})}
    (out / 'summary.json').write_text(json.dumps(summary, indent=2) + '\n')
    print(summary)
    return int(any(r['status'] != 'passed' for r in results))


if __name__ == '__main__':
    raise SystemExit(main())
