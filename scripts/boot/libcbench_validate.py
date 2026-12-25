#!/usr/bin/env python3
"""Validate original libcbench output/lifecycle; timings never prove work volume.

Input pins and the 27 call identities come from P4's four-ELF instruction audit.
A changed official binary requires a new audit, not guessed result identities.
"""
import hashlib
import re
import struct
from busybox import image_cat, write_json, MACHINES

LABELS = ['b_malloc_sparse (0)',
 'b_malloc_bubble (0)',
 'b_malloc_tiny1 (0)',
 'b_malloc_tiny2 (0)',
 'b_malloc_big1 (0)',
 'b_malloc_big2 (0)',
 'b_malloc_thread_stress (0)',
 'b_malloc_thread_local (0)',
 'b_string_strstr ("abcdefghijklmnopqrstuvwxyz")',
 'b_string_strstr ("azbycxdwevfugthsirjqkplomn")',
 'b_string_strstr ("aaaaaaaaaaaaaacccccccccccc")',
 'b_string_strstr ("aaaaaaaaaaaaaaaaaaaaaaaaac")',
 'b_string_strstr ("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaac")',
 'b_string_memset (0)',
 'b_string_strchr (0)',
 'b_string_strlen (0)',
 'b_pthread_createjoin_serial1 (0)',
 'b_pthread_createjoin_serial2 (0)',
 'b_pthread_create_serial1 (0)',
 'b_pthread_uselesslock (0)',
 'b_utf8_bigbuf (0)',
 'b_utf8_onebyone (0)',
 'b_stdio_putcgetc (0)',
 'b_stdio_putcgetc_unlocked (0)',
 'b_regex_compile ("(a|b|c)*d*b")',
 'b_regex_search ("(a|b|c)*d*b")',
 'b_regex_search ("a{25}b")']

INPUT_SHA = {'riscv-qemu': {'musl': {'libcbench_testcode.sh': '634578cc23dc005ed2f45540c1a7e556809febb154399aea639243f6c8e6f219',
                         'libc-bench': 'd6b3d707c0b152fa10d513c034d6221a3a439d0110d3f7810a9465882d750c2b',
                         'busybox': 'bc09c5ae5eabf091d0ded0208a17a1173725f10d8b79264d896d09c9553c68de'},
                'glibc': {'libcbench_testcode.sh': 'fdc4e28d3fd6df7ea98e7344219795bdd03728a95af8b89d8b1062dcc3a6452f',
                          'libc-bench': 'bf75af6d0a91b241d2c71cb5a6dfe2564a0c104105aac91e9d365f996b20e512',
                          'busybox': '849e80f2625c1f17edde839f649236a5d39ba311c72fdb569d3d6fdbeb676015'}},
 'loongarch-qemu': {'musl': {'libcbench_testcode.sh': '634578cc23dc005ed2f45540c1a7e556809febb154399aea639243f6c8e6f219',
                             'libc-bench': '465beedf5d5166b0b0093cfbf194002352086e956af901e5ef86f1d9728b240e',
                             'busybox': '1cde097a9adadcd58be1afcc4f78dfac9c4ed6349f8513fe1cfe93aad58e1d94'},
                    'glibc': {'libcbench_testcode.sh': 'fdc4e28d3fd6df7ea98e7344219795bdd03728a95af8b89d8b1062dcc3a6452f',
                              'libc-bench': '996aa65468db8ddeb3586d3f7f8fefb3d8d80c5f268e4917ca81d7ad2d2f0af2',
                              'busybox': '52fe6e248922e345cbd46543690a7e7c9000dc87c9d87cec3f0e7162b2f2ef94'}}}


def extract_inputs(profile, disk, out, libcs):
    inputs = {}
    for libc in libcs:
        target = out / libc
        target.mkdir(parents=True, exist_ok=True)
        files = {}
        for name in ('libcbench_testcode.sh', 'libc-bench', 'busybox'):
            data = image_cat(disk, f'/{libc}/{name}', target / (name + '.debugfs.log'))
            sha = hashlib.sha256(data).hexdigest()
            if sha != INPUT_SHA[profile][libc][name]:
                raise ValueError(f'{profile}/{libc}/{name}: input changed; re-audit required')
            files[name] = dict(path=f'/{libc}/{name}', sha256=sha, size=len(data))
            if name == 'libcbench_testcode.sh':
                (target / name).write_bytes(data)
            else:
                if data[:6] != b'\x7fELF\x02\x01' or struct.unpack_from('<H', data, 18)[0] != MACHINES[profile]:
                    raise ValueError(f'{name}: wrong ELF architecture')
        inputs[libc] = dict(files=files, labels=LABELS)
        write_json(target / 'manifest.json', inputs[libc])
    write_json(out / 'manifest.json', inputs)
    return inputs


def parse_transcript(data, profile, libc, manifest):
    # Match every nonblank line positionally. No stripping prefixes, ignored
    # diagnostics, best-of matching or success inferred from shell status.
    text = data.decode('utf-8', errors='replace').replace('\r\n', '\n')
    lines = [line for line in text.split('\n') if line != '']
    expected = [
        f'linux-libcbench: begin {libc} script=libcbench_testcode.sh cwd=/{libc} path=/{libc} device=/dev/vda3 mount=/tmp',
        f'linux-libcbench: prepare {libc} status=ok',
        f'#### OS COMP TEST GROUP START libcbench-{libc} ####',
    ]
    for label in manifest['labels']:
        expected.extend((label, None))
    expected.extend((
        f'#### OS COMP TEST GROUP END libcbench-{libc} ####',
        f'linux-libcbench: shell {libc} raw=0 exit=0',
        f'linux-libcbench: lifecycle {libc} status=closed',
        f'linux-libcbench: cleanup {libc} status=ok',
        f'linux-libcbench: end {libc} status=0',
    ))
    errors, rows = [], []
    if data and not data.endswith(b'\n'):
        errors.append('incomplete final output line')
    if len(lines) != len(expected):
        errors.append(f'expected {len(expected)} nonblank lines, got {len(lines)}')
    for i, wanted in enumerate(expected):
        line = lines[i] if i < len(lines) else ''
        if wanted is not None:
            if line != wanted:
                errors.append(f'output position {i + 1}: missing/misplaced identity or lifecycle record')
        else:
            match = re.fullmatch(r'  time: (\d+)\.(\d{9}), virt: (\d+), res: (\d+), dirty: (\d+)', line)
            ordinal = (i - 4) // 2 + 1
            valid = bool(match and (int(match[1]) or int(match[2])))
            if not valid:
                errors.append(f'ordinal {ordinal}: missing, nonpositive or malformed timing')
            rows.append(dict(ordinal=ordinal, label=manifest['labels'][ordinal-1],
                             timing=line if match else None,
                             status='output-completed' if valid and i and lines[i-1] == manifest['labels'][ordinal-1] else 'invalid',
                             workload_semantics='not-inferred-from-output',
                             memory_statistics='unavailable-smaps-unsupported'))
    return dict(profile=profile, libc=libc, status='failed' if errors else 'output-completed',
                harness_status='failed' if errors else 'passed', errors=errors, rows=rows,
                shell_exit=0 if f'linux-libcbench: shell {libc} raw=0 exit=0' in lines else None,
                validation_scope='original-output-order-positive-timing-and-launcher-lifecycle',
                workload_semantics='requires-separate-diagnostic-evidence',
                memory_statistics='unavailable-smaps-unsupported', reference_scoring='not-run')
