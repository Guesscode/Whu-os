#!/usr/bin/env python3
"""Validate the pinned original iozone output without changing stonewall.

The final argv requests modes absent from all four original ELFs. Its fallback
is observed but never counted as vector I/O or a fully passed requested suite.
No throughput comparison or per-worker byte count is inferred from this log.
"""
import hashlib
import re
import struct

from busybox import image_cat, write_json, MACHINES

COMMANDS = [
    './iozone -a -r 1k -s 4m',
    './iozone -t 4 -i 0 -i 1 -r 1k -s 1m',
    './iozone -t 4 -i 0 -i 2 -r 1k -s 1m',
    './iozone -t 4 -i 0 -i 3 -r 1k -s 1m',
    './iozone -t 4 -i 0 -i 5 -r 1k -s 1m',
    './iozone -t 4 -i 6 -i 7 -r 1k -s 1m',
    './iozone -t 4 -i 9 -i 10 -r 1k -s 1m',
    './iozone -t 4 -i 11 -i 12 -r 1k -s 1m',
]
HEADINGS = [
    'iozone automatic measurements',
    'iozone throughput write/read measurements',
    'iozone throughput random-read measurements',
    'iozone throughput read-backwards measurements',
    'iozone throughput stride-read measurements',
    'iozone throughput fwrite/fread measurements',
    'iozone throughput pwrite/pread measurements',
    'iozone throughtput pwritev/preadv measurements',
]
LABELS = [[], ['initial writers', 'rewriters', 'readers', 're-readers'],
          ['initial writers', 'rewriters', 'random readers', 'random writers'],
          ['initial writers', 'rewriters', 'reverse readers'],
          ['initial writers', 'rewriters', 'stride readers'],
          ['fwriters', 'freaders'], ['pwrite writers', 'pread readers'],
          ['initial writers', 'rewriters']]
CONTRIBUTORS = [
    'Contributors:William Norcott, Don Capps, Isom Crawford, Kirby Collins',
    'Al Slater, Scott Rhine, Mike Wisner, Ken Goss',
    'Steve Landherr, Brad Smith, Mark Kelly, Dr. Alain CYR,',
    'Randy Dunlap, Mark Montague, Dan Million, Gavin Brebner,',
    'Jean-Marc Zucconi, Jeff Blomberg, Benny Halevy, Dave Boone,',
    'Erik Habbinga, Kris Strecker, Walter Wong, Joshua Root,',
    'Fabrice Bacchella, Zhenghua Xue, Qin Li, Darren Sawyer,',
    'Vangel Bojaxhi, Ben England, Vikentsi Lapa,',
    'Alexey Skidanov, Sudhir Kumar.',
]

# Filled from the audited official disks; a new input needs a fresh audit.
INPUT_SHA = {'riscv-qemu': {'musl': {'iozone_testcode.sh': '0ef595da41baaa5a7fd598f2210ebf70936802938ac1db6e933a2877245efa60',
                         'iozone': '019cd6e219263f41b3c1d62024ea9ce38e613541bf2a1d9b7e2aa6506187ecd6',
                         'busybox': 'bc09c5ae5eabf091d0ded0208a17a1173725f10d8b79264d896d09c9553c68de',
                         'lib/libc.so': 'a174c80743882436816923d3afd8ca4a69ca92a89c88332ac95334052e2698bf'},
                'glibc': {'iozone_testcode.sh': '6ece77b9527b5cc79ccd69ede7e574ea1e1c0a394e46ff3ea455e7fa232a303b',
                          'iozone': '984c8ad474072011f38d52a98d422c581b2277d3e2d03f90557f45a8046c66de',
                          'busybox': '849e80f2625c1f17edde839f649236a5d39ba311c72fdb569d3d6fdbeb676015',
                          'lib/libc.so.6': '81af558241962fadf1d0199171be78dd2bb1e45098b8f7f786b22881b7bab33c',
                          'lib/ld-linux-riscv64-lp64d.so.1': '10ac4a073b52a6b05e383ae6b47be92375436174a857fd6299faea1257495eaa'}},
 'loongarch-qemu': {'musl': {'iozone_testcode.sh': '0ef595da41baaa5a7fd598f2210ebf70936802938ac1db6e933a2877245efa60',
                             'iozone': '21f518549d21cefce221826c91b7fbc8bdda8583a84682de5000e7c4d0a01c26',
                             'busybox': '1cde097a9adadcd58be1afcc4f78dfac9c4ed6349f8513fe1cfe93aad58e1d94',
                             'lib/libc.so': '816cff1d1abbef3f1423bbce01a56f00c97b6ff8e20d49966c9d4b6d27e5e7be'},
                    'glibc': {'iozone_testcode.sh': '6ece77b9527b5cc79ccd69ede7e574ea1e1c0a394e46ff3ea455e7fa232a303b',
                              'iozone': '88a66821aa2dc3d9281136ea5ab860c4bdfcc4f63c6c2bb4005708a12e0113dd',
                              'busybox': '52fe6e248922e345cbd46543690a7e7c9000dc87c9d87cec3f0e7162b2f2ef94',
                              'lib/libc.so.6': 'b0622d832bf9531bf9d7ada63a04b084f6082f76673e0d16b3dc058c82d4aeb8',
                              'lib/ld-linux-loongarch-lp64d.so.1': '5201d1507ebcdaebc2ec2e728c68ba2fdca503b9e1e7a95cc177ce576ebdc2bb'}}}


def interpreter(data):
    """Read ELF64 program headers, rejecting truncated or duplicate PT_INTERP."""
    if len(data) < 64 or data[:6] != b'\x7fELF\x02\x01':
        raise ValueError('not a little-endian ELF64')
    offset = struct.unpack_from('<Q', data, 32)[0]
    size, count = struct.unpack_from('<HH', data, 54)
    if size != 56 or offset + size * count > len(data):
        raise ValueError('invalid program header table')
    found = []
    for i in range(count):
        at = offset + i * size
        if struct.unpack_from('<I', data, at)[0] == 3:
            start = struct.unpack_from('<Q', data, at + 8)[0]
            length = struct.unpack_from('<Q', data, at + 32)[0]
            raw = data[start:start + length]
            if len(raw) != length or not raw.endswith(b'\0') or b'\0' in raw[:-1]:
                raise ValueError('invalid PT_INTERP string')
            found.append(raw[:-1].decode('ascii'))
    if len(found) != 1:
        raise ValueError('iozone must have exactly one interpreter')
    return found[0]


def extract_inputs(profile, disk, out, libcs):
    inputs = {}
    arch = 'riscv64' if profile == 'riscv-qemu' else 'loongarch64'
    prefix = '/lib/' if arch == 'riscv64' else '/lib64/'
    loader = 'ld-linux-riscv64-lp64d.so.1' if arch == 'riscv64' else 'ld-linux-loongarch-lp64d.so.1'
    for libc in libcs:
        target = out / libc
        target.mkdir(parents=True, exist_ok=True)
        files = {}
        for name, wanted in INPUT_SHA[profile][libc].items():
            data = image_cat(disk, f'/{libc}/{name}', target / (name.replace('/', '-') + '.debugfs.log'))
            sha = hashlib.sha256(data).hexdigest()
            if sha != wanted:
                raise ValueError(f'{profile}/{libc}/{name}: input changed; re-audit required')
            files[name] = dict(path=f'/{libc}/{name}', sha256=sha, size=len(data))
            if name.endswith('.sh'):
                (target / name).write_bytes(data)
            else:
                if data[:6] != b'\x7fELF\x02\x01' or struct.unpack_from('<H', data, 18)[0] != MACHINES[profile]:
                    raise ValueError(f'{name}: wrong ELF architecture')
            if name == 'iozone':
                musl_loader = 'ld-musl-riscv64-sf.so.1' if arch == 'riscv64' else 'ld-musl-loongarch-lp64d.so.1'
                expected = prefix + (musl_loader if libc == 'musl' else loader)
                if interpreter(data) != expected:
                    raise ValueError('iozone interpreter differs from audited input')
                files[name]['interpreter'] = expected
        inputs[libc] = dict(files=files, commands=COMMANDS)
        write_json(target / 'manifest.json', inputs[libc])
    write_json(out / 'manifest.json', inputs)
    return inputs


def parse_transcript(data, profile, libc, manifest):
    text = data.decode('utf-8', errors='replace').replace('\r\n', '\n')
    # Normalize indentation only, never filter unknown nonblank lines.
    lines = [line.strip(' \t') for line in text.split('\n') if line.strip(' \t')]
    index, rows, errors = 0, [], []

    def take(pattern, *, literal=True):
        nonlocal index
        line = lines[index] if index < len(lines) else ''
        if not re.fullmatch(re.escape(pattern) if literal else pattern, line):
            raise ValueError(f'output position {index + 1}: expected {pattern!r}, got {line!r}')
        index += 1
        return line

    def rate(title, unit):
        line = take(re.escape(title) + r'\s*=\s*(\d+\.\d{2}) ' + re.escape(unit), literal=False)
        return float(line.split('=')[1].split()[0])

    try:
        if not data.endswith(b'\n'):
            raise ValueError('incomplete final output line')
        if manifest['commands'] != COMMANDS:
            raise ValueError('manifest command identities differ from audited script')
        take(f'linux-iozone: begin {libc} script=iozone_testcode.sh cwd=/{libc} device=/dev/vda3')
        take(f'linux-iozone: prepare {libc} status=ok')
        take(f'#### OS COMP TEST GROUP START iozone-{libc} ####')
        for ordinal, cmd in enumerate(COMMANDS, 1):
            take(HEADINGS[ordinal - 1])
            for line in ['Iozone: Performance Test of File I/O', 'Version $Revision: 3.506 $',
                         'Compiled for 64 bit mode.', 'Build: linux', *CONTRIBUTORS]:
                take(line)
            take(r'Run began: (?:Mon|Tue|Wed|Thu|Fri|Sat|Sun) [A-Z][a-z]{2} +\d{1,2} \d{2}:\d{2}:\d{2} \d{4}', literal=False)
            if ordinal == 8:
                take('Selected test not available on the version.')
            if ordinal == 1:
                take('Auto Mode')
            take('Record Size 1 kB')
            take(f'File size set to {4096 if ordinal == 1 else 1024} kB')
            take('Command line used: ' + cmd)
            take('Output is in kBytes/sec')
            resolution = take(r'Time Resolution = \d+\.\d{6} seconds\.', literal=False)
            if float(resolution.split('=')[1].split()[0]) <= 0:
                raise ValueError('nonpositive clock resolution')
            for line in ['Processor cache size set to 1024 kBytes.',
                         'Processor cache line size set to 32 bytes.',
                         'File stride size set to 17 * record size.']:
                take(line)
            row = dict(ordinal=ordinal, command=cmd,
                       status='output-completed' if ordinal < 8 else 'unsupported',
                       workload_semantics='stonewall-no-per-worker-byte-proof')
            if ordinal == 1:
                take(r'random\s+random\s+bkwd\s+record\s+stride', literal=False)
                take(r'kB\s+reclen\s+write\s+rewrite\s+read\s+reread\s+read\s+write\s+read\s+rewrite\s+read\s+fwrite\s+frewrite\s+fread\s+freread', literal=False)
                grid = take(r'4096\s+1(?:\s+\d+){13}', literal=False)
                row['throughput_kib_s'] = list(map(int, grid.split()[2:]))
                if not all(row['throughput_kib_s']):
                    raise ValueError('nonpositive single-process throughput')
            else:
                take('Throughput test with 4 processes')
                take('Each process writes a 1024 kByte file in 1 kByte records')
                groups = []
                for label in LABELS[ordinal - 1]:
                    # Iozone uses one or two spaces before the process count.
                    def aggregate(who):
                        line = take(who + r' sees? throughput for\s+4 ' + re.escape(label) + r'\s*=\s*(\d+\.\d{2}) kB/sec', literal=False)
                        value = float(line.split('=')[1].split()[0])
                        if value <= 0:
                            raise ValueError('nonpositive aggregate throughput')
                        return value
                    child, parent = aggregate('Children'), aggregate('Parent')
                    stats = [rate(s, 'kB/sec') for s in ('Min throughput per process', 'Max throughput per process', 'Avg throughput per process')]
                    minimum = rate('Min xfer', 'kB')
                    groups.append(dict(label=label, processes=4, children=child, parent=parent,
                                       minimum=stats[0], maximum=stats[1], average=stats[2], min_xfer=minimum))
                row['throughput_groups'] = groups
            take('iozone test complete.')
            if ordinal == 8:
                row['reason'] = 'original-ELF-vector-mode-unavailable; observed fallback writers/rewriters'
            rows.append(row)
        take(f'#### OS COMP TEST GROUP END iozone-{libc} ####')
        for stage, detail in [('shell', 'raw=0 exit=0'), ('lifecycle', 'status=closed'),
                              ('cleanup', 'status=ok'), ('end', 'status=0')]:
            take(f'linux-iozone: {stage} {libc} {detail}')
        if index != len(lines):
            raise ValueError('extra output after launcher end')
    except (ValueError, KeyError) as error:
        errors.append(str(error))
    return dict(profile=profile, libc=libc, status='failed' if errors else 'unsupported',
                harness_status='failed' if errors else 'passed', errors=errors, rows=rows,
                supported_output_completed=sum(row['status'] == 'output-completed' for row in rows),
                unsupported=sum(row['status'] == 'unsupported' for row in rows),
                shell_exit=0 if f'linux-iozone: shell {libc} raw=0 exit=0' in lines else None,
                validation_scope='pinned-original-argv-output-order-and-resource-lifecycle',
                workload_semantics='stonewall-no-per-worker-byte-proof', reference_scoring='not-run')
