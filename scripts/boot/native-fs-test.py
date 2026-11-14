#!/usr/bin/env python3
"""Reject the old directory layout without modifying the current native disk."""
import argparse
import hashlib
import json
import os
import shutil
import struct
import tempfile
from pathlib import Path

from smoke import Guest, ROOT, command


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--profile', choices=('riscv-qemu', 'loongarch-qemu'), required=True)
    parser.add_argument('--logs', required=True)
    args = parser.parse_args()
    output = Path(args.logs).resolve()
    output.mkdir(parents=True, exist_ok=True)
    os.chdir(ROOT)
    config = dict(line.split('=', 1) for line in
                  (ROOT / 'build' / args.profile / 'run.conf').read_text().splitlines())
    source = ROOT / config['FS_IMAGE']
    before = digest(source)
    with source.open('rb') as image:
        image.seek(1024)
        if struct.unpack('<I', image.read(4))[0] != 0x10203041:
            raise RuntimeError('expected the new native filesystem format')

    result = {'test': 'native-fs-v1-rejected', 'status': 'failed', 'source_sha256': before}
    try:
        with tempfile.TemporaryDirectory(prefix='whu-old-native-fs-') as directory:
            old = Path(directory) / 'old-format.img'
            shutil.copyfile(source, old)
            with old.open('r+b') as image:
                image.seek(1024)
                image.write(struct.pack('<I', 0x10203040))
            cmd = command(args.profile, 1)
            original = 'file=' + config['FS_IMAGE'] + ','
            replaced = 0
            for i, argument in enumerate(cmd):
                if argument.startswith(original):
                    cmd[i] = 'file=' + str(old) + ',' + argument[len(original):]
                    replaced += 1
            if replaced != 1:
                raise RuntimeError('did not identify exactly one native disk')
            (output / 'command.json').write_text(json.dumps(cmd, indent=2) + '\n')
            guest = Guest(cmd, output / 'guest.log')
            try:
                guest.expect(b'panic: native fs v1: rebuild separate image', 35,
                             allow_failure=True)
                if b'$ ' in guest.data:
                    raise RuntimeError('old format reached the shell')
            finally:
                guest.close()
        result['status'] = 'passed'
    except Exception as error:
        result['error'] = str(error)
    if digest(source) != before:
        result.update(status='failed', error='source image changed')
    (output / 'results.json').write_text(json.dumps([result], indent=2) + '\n')
    print(json.dumps(result))
    return 0 if result['status'] == 'passed' else 1


if __name__ == '__main__':
    raise SystemExit(main())
