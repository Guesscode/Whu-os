#!/usr/bin/env python3
"""Build and run the private fork benchmark in the contest Docker image."""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import statistics
import subprocess
import sys

from submission import digest, run_guest
from libcbench import DISK_SHA

PROFILES = ('riscv-qemu', 'loongarch-qemu')
FIELDS = ('pages', 'work', 'iteration', 'pid', 'clone_ns', 'enter_ns', 'work_ns',
          'done_ns', 'reap_ns', 'base', 'before_work', 'after_work', 'held', 'restored')
CASES = ('exec', 'read', 'write')


def save(path, data):
    path.write_text(json.dumps(data, indent=2) + '\n')


def parse(path, cpus):
    text = path.read_text(errors='replace')
    rows = [dict(zip(FIELDS, map(int, line.split()), strict=True))
            for line in re.findall(r'^MEMFORK ([\d ]+)$', text, re.M)]
    expected = [(pages, kind, iteration) for pages in (16, 1024, 4096)
                for kind in range(3) for iteration in range(24)]
    assert [(r['pages'], r['work'], r['iteration']) for r in rows] == expected
    assert text.count('MEMFORK-PASS\n') == 1 and 'MEMFORK-FAIL' not in text
    assert text.count('submission: runner exit=0; powering off') == 1
    assert re.findall(r'^BOOT: online=0x([0-9a-f]+) scheduler-ready$', text, re.M) == [f'{(1 << cpus) - 1:x}']
    assert not re.search(r'panic:|BOOT-FAIL:|usertrap(?:\(\))?:', text)
    growth = [list(map(int, line.split())) for line in re.findall(r'^MEMGROW ([\d ]+)$', text, re.M)]
    assert [row[0] for row in growth] == [16, 1024, 4096]
    for row in rows:
        assert row['clone_ns'] > 0 and row['done_ns'] >= row['work_ns']
        assert row['restored'] >= row['base']
        row['observed_extra_pages'] = row['base'] - min(row['before_work'], row['after_work'], row['held'])
        assert row['observed_extra_pages'] >= 0
    return rows, growth


def latency(values):
    values = sorted(values)
    return dict(median=statistics.median(values), p95=statistics.quantiles(values, n=100, method='inclusive')[94],
                p99=statistics.quantiles(values, n=100, method='inclusive')[98])


def build(profile, src, out, options, version, official):
    out.mkdir(parents=True)
    build = src / 'build/submission' / profile
    targets = [str(build / name) for name in ('kernel.elf', 'host/mkfs', 'user/_init')]
    targets = [str(Path(path).relative_to(src)) for path in targets]
    rules = out / 'probe.mk'
    rules.write_text('memory-probe:\n\t$(CC) $(UFLAGS) -g0 -nostdlib -static -no-pie '
                     '-Wl,--strip-all,-Ttext-segment=0x10000,-z,max-page-size=4096 '
                     '-o "$(MEM_OUT)" "$(MEM_SOURCE)"\n')
    aux = out / 'aux.img'
    probe = Path(__file__).resolve().with_suffix('.c')
    operations = [
        ['make', '-j4', 'SUBMISSION=1', 'PROFILE=' + profile, *options, *targets],
        ['make', '--no-print-directory', '-f', 'Makefile', '-f', str(rules), 'memory-probe',
         'PROFILE=' + profile, 'MEM_SOURCE=' + str(probe), 'MEM_OUT=' + str(out/'_contest')],
        [str(build/'host/mkfs'), str(out/'native.img'), str(build/'user/_init'), str(out/'_contest')],
        [sys.executable, str(src/'scripts/mkaux.py'), '--native', str(out/'native.img'), '--output', str(aux)],
    ]
    with (out/'build.log').open('wb') as log:
        for command in operations:
            subprocess.run(command, cwd=src, stdout=log, stderr=subprocess.STDOUT, check=True)
    kernel = out / 'kernel.elf'
    shutil.copyfile(build/'kernel.elf', kernel)
    hashes = dict(official=official, aux=digest(aux), guest=digest(out/'_contest'), kernel=digest(kernel))
    save(out/'build.json', dict(version=version, commands=operations, hashes=hashes))
    return hashes


def trial(profile, qemu, disk, out, hashes, cpu, repeat, memory):
    rv = profile == 'riscv-qemu'
    aux = out/'aux.img'
    path = out / f'{cpu}cpu-{repeat}'
    path.mkdir()
    command = [qemu, '-machine', 'virt', '-kernel', str(out/'kernel.elf'), '-m', memory,
               '-smp', str(cpu), '-nographic', '-no-reboot', '-net', 'none', '-snapshot']
    if rv:
        command += ['-bios', 'default']
    for n, image in enumerate((disk, aux)):
        readonly = ',readonly=on' if n == 0 else ''
        device = (f'virtio-blk-device,drive=x{n},bus=virtio-mmio-bus.{n}' if rv else
                  f'virtio-blk-pci,drive=x{n},romfile=')
        command += ['-drive', f'file={image},format=raw,if=none,id=x{n}{readonly}', '-device', device]
    save(path/'command.json', command)
    errors = run_guest(command, path, 240, False)
    after = dict(official=digest(disk), aux=digest(aux))
    save(path/'after.json', dict(hashes=after, errors=errors))
    assert after == {key: hashes[key] for key in after} and not errors, (path, errors)
    rows, growth = parse(path/'guest.log', cpu)
    save(path/'samples.json', dict(rows=rows, growth=growth))
    print(path, len(rows), flush=True)
    return [dict(row, cpu=cpu, run=repeat) for row in rows]


def summarize(out, all_samples, cpus):
    report = []
    for cpu in cpus:
        for pages in (16, 1024, 4096):
            for kind, name in enumerate(CASES):
                rows = [r for r in all_samples if r['cpu'] == cpu and r['pages'] == pages and r['work'] == kind]
                timings = {key: latency([r[key] for r in rows])
                           for key in ('clone_ns', 'enter_ns', 'work_ns', 'done_ns', 'reap_ns')}
                report.append(dict(cpu=cpu, bytes=pages*4096, work=name, samples=len(rows), timings=timings,
                                   observed_extra_pages=max(r['observed_extra_pages'] for r in rows)))
    save(out/'summary.json', report)


def run(profile, disk, sources, out, repeats, options, cpus, memory):
    rv = profile == 'riscv-qemu'
    arch = 'riscv64' if rv else 'loongarch64'
    env = 'QEMU_RISCV' if rv else 'QEMU_LOONGARCH'
    qemu = os.environ.get(env, '/qemu-9.2.1/bin/qemu-system-' + arch)
    version = subprocess.check_output([qemu, '--version'], text=True).splitlines()[0]
    assert version == 'QEMU emulator version 9.2.1'
    official = digest(disk)
    assert official == DISK_SHA[profile]
    outputs = {name: out/name/profile for name in sources}
    hashes = {name: build(profile, source, outputs[name], options, version, official)
              for name, source in sources.items()}
    assert len({artifact['guest'] for artifact in hashes.values()}) == 1
    rows = {name: [] for name in sources}
    schedule = []
    for cpu in cpus:
        for repeat in range(1, repeats+1):
            order = list(sources)
            if repeat % 2 == 0:
                order.reverse()
            for name in order:
                rows[name].extend(trial(profile, qemu, disk, outputs[name], hashes[name],
                                        cpu, repeat, memory))
                schedule.append(dict(variant=name or 'source', cpu=cpu, repeat=repeat))
                save(out/f'{profile}-schedule.json', schedule)
    for name, samples in rows.items():
        summarize(outputs[name], samples, cpus)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, required=True)
    parser.add_argument('--candidate', type=Path,
                        help='alternate cold starts of the source and candidate using the same probe ELF')
    parser.add_argument('--riscv-disk', type=Path, required=True)
    parser.add_argument('--loongarch-disk', type=Path, required=True)
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--repeats', type=int, default=3)
    parser.add_argument('--cpus', type=int, nargs='+', choices=(1, 4), default=(1, 4))
    parser.add_argument('--memory', default='1G')
    parser.add_argument('--make-option', action='append', default=[])
    a = parser.parse_args()
    if a.repeats < 1 or len(set(a.cpus)) != len(a.cpus):
        parser.error('choose a positive repeat count and distinct CPU counts')
    sources = {'': a.source.resolve()}
    if a.candidate:
        sources = {'baseline': a.source.resolve(), 'candidate': a.candidate.resolve()}
        if sources['baseline'] == sources['candidate']:
            parser.error('source and candidate must be separate build trees')
    out = a.out.resolve()
    out.mkdir(parents=True)
    for profile, disk in zip(PROFILES, (a.riscv_disk, a.loongarch_disk)):
        run(profile, disk.resolve(), sources, out, a.repeats, a.make_option, a.cpus, a.memory)


if __name__ == '__main__':
    main()
