"""Conservative output checks for each architecture's basic image programs."""
import re

CHECKS = {
    'brk': [r'Before alloc,heap pos: (\d+)', r'After alloc,heap pos: (\d+)', r'Alloc again,heap pos: (\d+)'],
    'chdir': [r'chdir ret: 0', r'current working dir : /(?:musl|glibc)/basic/test_chdir'],
    'clone': [r'Child says successfully!', r'clone process successfully\.', r'pid:[1-9]\d*'],
    'close': [r'close \d+ success\.'],
    'dup2': [r'from fd 100'],
    'dup': [r'new fd is [1-9]\d*'],
    'execve': [r'I am test_echo\.', r'execve success\.', r'END main'],
    'exit': [r'exit OK\.'],
    'fork': [r'child process\.', r'parent process\. wstatus:0'],
    'fstat': [r'fstat ret: 0', r'\bsize: 52\b'],
    'getcwd': [r'getcwd: /(?:musl|glibc)/basic successfully!'],
    'getdents': [r'getdents fd:[1-9]\d*', r'getdents success\.'],
    'getpid': [r'getpid success\.', r'pid = [1-9]\d*'],
    'getppid': [r'getppid success\. ppid : [1-9]\d*'],
    'gettimeofday': [r'gettimeofday success\.'],
    'mkdir_': [r'mkdir ret: 0', r'mkdir success\.'],
    'mmap': [r'(?m)^file len: 27\r?$',
             r'(?m)^mmap content:   Hello, mmap successfully!\r?$'],
    'munmap': [r'(?m)^file len: 27\r?$', r'(?m)^munmap return: 0\r?$',
               r'(?m)^munmap successfully!\r?$'],
    'mount': [r'(?m)^mount return: 0\r?$', r'(?m)^mount successfully\r?$',
              r'(?m)^umount return: 0\r?$'],
    'openat': [r'open dir fd: [1-9]\d*', r'openat fd: [1-9]\d*', r'openat success\.'],
    'open': [r'Hi, this is a text file\.', r'syscalls testing success!'],
    'pipe': [r'cpid: 0', r'cpid: [1-9]\d*', r'Write to pipe successfully\.'],
    'read': [r'Hi, this is a text file\.', r'syscalls testing success!'],
    'sleep': [r'sleep success\.'],
    'times': [r'mytimes success', r'tms_utime:'],
    'uname': [r'Uname: Linux .* riscv64'],
    'unlink': [r'unlink success!'],
    'umount': [r'(?m)^mount return: 0\r?$', r'(?m)^umount success\.\r?$',
               r'(?m)^return: 0\r?$'],
    'wait': [r'This is child process', r'wait child success\.', r'wstatus: 0'],
    'waitpid': [r'This is child process', r'waitpid successfully\.', r'wstatus: 3'],
    'write': [r'Hello operating system contest\.'],
    'yield': [r'iteration 0\.', r'iteration 1\.', r'iteration 2\.'],
}

def validate(name, output, machine="riscv64"):
    checks = CHECKS.get(name)
    if checks is None:
        return 'unverified', 'no case-specific validator'
    if name == "uname":
        checks = [r"Uname: Linux .* " + re.escape(machine)]
    text = output.decode('utf-8', errors='replace')
    start = text.find('========== START test_')
    if start < 0:
        return 'validation-failed', 'missing start marker'
    body = text[start:]
    if '========== END ' not in body:
        return 'validation-failed', 'missing end marker'
    if name in ('mmap', 'munmap', 'mount', 'umount'):
        # A later test's successful output cannot justify this test. These four
        # programs have matching markers; execve intentionally ends in main.
        block = re.search(r'(?ms)^========== START test_' + name +
                          r' ==========\r?\n.*?^========== END test_' + name +
                          r' ==========\r?$', body)
        if block is None:
            return 'validation-failed', 'missing matching test markers'
        body = block.group(0)
        returns = re.findall(r'(?m)^(?:(?:mount|umount|munmap) )?return: (-?\d+)\r?$', body)
        if any(int(value) != 0 for value in returns):
            return 'validation-failed', 'nonzero operation result'
    if re.search(r'Assert Fatal|usertrap\(\)|\b(?:error|failed)\b', body, re.I):
        return 'validation-failed', 'failure in output'
    # These optional calls come from the real loader, including during execve.
    unknown = re.findall(r'linux syscall (\d+) not implemented', body)
    if any(n not in ('48', '96', '99') for n in unknown):
        return 'validation-failed', 'unimplemented syscall in test'
    for check in checks:
        if not re.search(check, body):
            return 'validation-failed', 'missing evidence: ' + check
    if name == 'brk':
        values = [int(re.search(check, body).group(1)) for check in checks]
        if not values[0] < values[1] < values[2]:
            return 'validation-failed', 'break did not increase'
    return 'passed', ''
