#!/usr/bin/env python3
"""Verify pinned lwext4 and compile an isolated, unlinked freestanding object.

Run inside the project's fixed Docker image. Never downloads dependencies or
adds this library to the product kernel. Output must be a new directory.
"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess


def run(*args):
    return subprocess.check_output(args, text=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--arch', choices=('riscv', 'loongarch'))
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    if bool(args.arch) != bool(args.output):
        parser.error('--arch and --output must be specified together')

    root = Path(__file__).resolve().parents[1]
    base = root / 'kernel/lwext4'
    upstream = base / 'upstream'
    manifest = json.loads((base / 'upstream.json').read_text())
    actual = {str(p.relative_to(upstream)): hashlib.sha256(p.read_bytes()).hexdigest()
              for p in sorted(upstream.rglob('*')) if p.is_file()}
    if actual != manifest['files']:
        raise SystemExit('lwext4 source set or SHA-256 mismatch')
    sources = sorted(str(p.relative_to(upstream)) for p in (upstream / 'src').glob('*.c'))
    if sources != manifest['sources']:
        raise SystemExit('lwext4 source list mismatch')
    print(f"Verified {len(actual)} upstream files at {manifest['commit']}", flush=True)
    if not args.arch:
        return

    prefix, flags = {
        'riscv': ('riscv64-unknown-elf-', ['-march=rv64gc', '-mabi=lp64',
                                        '-mcmodel=medany', '-msmall-data-limit=0']),
        'loongarch': ('loongarch64-linux-gnu-', ['-mabi=lp64s', '-mfpu=none',
                                              '-mcmodel=normal']),
    }[args.arch]
    cc = prefix + 'gcc'
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    # Compiler-owned stdint/stddef/stdbool only; never use target libc headers.
    builtin = run(cc, '-print-file-name=include').strip()
    common = ['-std=gnu11', '-O2', '-ffreestanding', '-fno-builtin', '-fno-common',
              '-fno-stack-protector', '-fno-pie', '-nostdinc',
              '-Werror=implicit-function-declaration', '-Werror=incompatible-pointer-types',
              '-I' + str(base / 'port'), '-I' + str(base / 'port/generated'),
              '-I' + str(base / 'backend'), '-I' + str(upstream / 'include'),
              '-isystem', builtin] + flags
    commands, objects = [], []
    with (output / 'build.log').open('w') as log:
        for source in sources:
            obj = output / (Path(source).stem + '.o')
            command = [cc, *common, '-c', str(upstream / source), '-o', str(obj)]
            commands.append(command)
            subprocess.run(command, check=True, stdout=log, stderr=log)
            objects.append(str(obj))
        command = [prefix + 'ld', '-r', '-o', str(output / 'lwext4.o'), *objects]
        commands.append(command)
        subprocess.run(command, check=True, stdout=log, stderr=log)
        for source in sorted((base / 'backend').glob('*.c')):
            obj = output / ('backend-' + source.stem + '.o')
            command = [cc, *common, '-I' + str(root / 'kernel'), '-c', str(source),
                       '-o', str(obj)]
            commands.append(command)
            subprocess.run(command, check=True, stdout=log, stderr=log)
    symbols = run(prefix + 'nm', '-u', str(output / 'lwext4.o'))
    (output / 'undefined.txt').write_text(symbols)
    expected = {'ext4_user_calloc', 'ext4_user_free', 'ext4_user_malloc',
                'memcmp', 'memcpy', 'memmove', 'memset', 'qsort', 'strcmp',
                'strcpy', 'strlen', 'strncmp', 'strncpy', 'whu_lwext4_assert_fail'}
    unresolved = {line.split()[-1] for line in symbols.splitlines() if line.strip()}
    if unresolved != expected:
        raise SystemExit(f'runtime dependency drift: added={sorted(unresolved - expected)}, '
                         f'missing={sorted(expected - unresolved)}')
    (output / 'elf-header.txt').write_text(run(prefix + 'readelf', '-h', str(output / 'lwext4.o')))
    inputs = [base / 'upstream.json', Path(__file__).resolve(),
              *sorted((base / 'port').rglob('*.h')),
              *sorted((base / 'backend').rglob('*'))]
    inputs = [p for p in inputs if p.is_file()]
    receipt = {'arch': args.arch, 'upstream_commit': manifest['commit'],
               'compiler': run(cc, '--version').splitlines()[0], 'commands': commands,
               'input_sha256': {str(p.relative_to(root)): hashlib.sha256(p.read_bytes()).hexdigest()
                                for p in inputs}, 'status': 'compiled; not kernel-linked or run'}
    (output / 'receipt.json').write_text(json.dumps(receipt, indent=2) + '\n')
    print(f'{args.arch}: compiled {len(sources)} sources; unresolved runtime dependencies:\n{symbols}')


if __name__ == '__main__':
    main()
