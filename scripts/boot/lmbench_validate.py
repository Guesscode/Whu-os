"""Validate the 24 original lmbench outputs and launcher lifecycle in order."""
import math
import re


LATENCIES = (
    'Simple syscall', 'Simple read', 'Simple write', 'Simple stat', 'Simple fstat',
    'Simple open/close', "Select on 100 fd's", 'Signal handler installation',
    'Signal handler overhead', 'Protection fault', 'Pipe latency',
    'Process fork+exit', 'Process fork+execve', 'Process fork+/bin/sh -c',
)
NUMBER = r'([0-9]+(?:\.[0-9]+)?)'
STORAGE_VALUE = r'0\.524288[ \t]+' + NUMBER
FS_SIZES = (0, 1, 4, 10)
CONTEXTS = (2, 4, 8, 16, 24, 32, 64, 96)
RV_FAULT = re.compile(r'usertrap\(\): unexpected scause 0xf pid=\d+')
RV_ADDRESS = re.compile(r' {12}sepc=0x[0-9a-f]+ stval=0x[0-9a-f]+')
LA_FAULT = re.compile(r'usertrap: ecode=4 era=[0-9a-f]+ badv=[0-9a-f]+ pid=\d+ instruction=[0-9a-f]+')


def parse_transcript(data, profile, libc, manifest):
    if len(manifest['commands']) != 24:
        raise ValueError('lmbench requires the original 24 command identities')
    lines = data.decode('utf-8', errors='replace').splitlines()
    lines = [line for line in lines if line]
    cursor = 0
    rows, metrics, errors = [], {}, []
    fault_lines = 0

    def consume(pattern):
        nonlocal cursor
        match = re.fullmatch(pattern, lines[cursor]) if cursor < len(lines) else None
        if not match:
            raise ValueError(f'expected {pattern!s} at record {cursor + 1}')
        cursor += 1
        for value in match.groups():
            number = float(value)
            if not math.isfinite(number) or number <= 0:
                raise ValueError(f'invalid measurement at record {cursor}')
        return match.groups()

    def literal(line):
        consume(re.escape(line))

    def launcher(record):
        literal(f'linux-lmbench: {libc} {record}')

    # The manifest binds the input and argv. A measurement establishes output
    # coverage only; LM4's independent guest diagnostics establish workload.
    def sample(patterns, identities):
        start = cursor
        values = [value for pattern in patterns for value in consume(pattern)]
        assert len(values) == len(identities)
        metrics.update((name, value) for name, value in zip(identities, values) if name)
        ordinal = len(rows) + 1
        rows.append(dict(ordinal=ordinal, argv=manifest['commands'][ordinal - 1],
                         status='output-complete', lines=lines[start:cursor]))

    try:
        launcher('begin=0')
        launcher('prepare=0')
        literal(f'#### OS COMP TEST GROUP START lmbench-{libc} ####')
        literal('latency measurements')
        for ordinal, label in enumerate(LATENCIES, 1):
            if ordinal == 10:
                # The original protection workload intentionally faults.
                # Admit only these diagnostics, at their position in the raw log.
                while cursor < len(lines):
                    if profile == 'riscv-qemu' and RV_FAULT.fullmatch(lines[cursor]):
                        cursor += 1
                        consume(RV_ADDRESS)
                        fault_lines += 2
                    elif profile == 'loongarch-qemu' and LA_FAULT.fullmatch(lines[cursor]):
                        cursor += 1
                        fault_lines += 1
                    else:
                        break
            identity = None if ordinal == 10 else label + ':(microseconds)'
            sample([re.escape(label) + r':[ \t]+' + NUMBER + ' microseconds'], [identity])
        sample([r'File /var/tmp/XXX write bandwidth:[ \t]*' + NUMBER + ' KB/sec'], [None])
        sample([r'Pagefaults on /var/tmp/XXX:[ \t]+' + NUMBER + ' microseconds'],
               ['Pagefaults on /var/tmp/XXX:(microseconds)'])
        sample([STORAGE_VALUE], ['lat_mmap:(microseconds)'])
        literal('file system latency')
        sample([rf'{size}k\t(\d+)\t(\d+)\t(\d+)' for size in FS_SIZES],
               [identity for size in FS_SIZES
                for identity in (None, f'fs latency {size}k create', f'fs latency {size}k remove')])
        literal('Bandwidth measurements')
        sample([r'Pipe bandwidth:[ \t]+' + NUMBER + ' MB/sec'], ['Pipe bandwidth:(MB/sec)'])
        for identity in ('bw_file_rd io_only', 'bw_file_rd open2close',
                         'bw_mmap_rd mmap_only', 'bw_mmap_rd open2close'):
            sample([STORAGE_VALUE], [identity])
        literal('context switch overhead')
        consume(r'"size=32k ovr=' + NUMBER)
        sample([rf'{n}[ \t]+' + NUMBER for n in CONTEXTS],
               [f'context switch {n}:(microseconds)' for n in CONTEXTS])
        literal(f'#### OS COMP TEST GROUP END lmbench-{libc} ####')
        launcher('shell-raw=0')
        launcher('descendants-closed=1')
        launcher('cleanup=0')
        if cursor != len(lines) or not data.endswith(b'\n'):
            raise ValueError('extra or incomplete lmbench output')
    except ValueError as exc:
        errors.append(str(exc))

    return dict(status='failed' if errors else 'passed', errors=errors, rows=rows,
                score_fields=metrics, protection_fault_lines=fault_lines,
                workload_semantics='requires-separate-diagnostic-evidence',
                online_score='not-measured')
