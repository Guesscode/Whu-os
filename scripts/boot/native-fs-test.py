#!/usr/bin/env python3
"""Reject old inode/directory layouts without modifying the current native disk."""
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
    from importlib.util import spec_from_file_location, module_from_spec
    spec = spec_from_file_location('mkaux', ROOT / 'scripts/mkaux.py')
    auxiliary = module_from_spec(spec); spec.loader.exec_module(auxiliary)
    layout = auxiliary.inspect(source)
    super_offset = layout['partitions'][0]['start_lba'] * 512 + 1024
    with source.open('rb') as image:
        image.seek(super_offset)
        if struct.unpack('<I', image.read(4))[0] != 0x10203042:
            raise RuntimeError('expected the new native filesystem format')

    results = []
    for version, magic in ((1, 0x10203040), (2, 0x10203041)):
        result = {'test': f'native-fs-v{version}-rejected', 'status': 'failed',
                  'source_sha256': before}
        target = output / f'v{version}'
        target.mkdir(exist_ok=True)
        try:
            with tempfile.TemporaryDirectory(prefix='whu-old-native-fs-') as directory:
                old = Path(directory) / 'old-format.img'
                shutil.copyfile(source, old)
                with old.open('r+b') as image:
                    image.seek(super_offset)
                    image.write(struct.pack('<I', magic))
                cmd = command(args.profile, 1)
                original = 'file=' + config['FS_IMAGE'] + ','
                replaced = 0
                for i, argument in enumerate(cmd):
                    if argument.startswith(original):
                        cmd[i] = 'file=' + str(old) + ',' + argument[len(original):]
                        replaced += 1
                if replaced != 1:
                    raise RuntimeError('did not identify exactly one native disk')
                (target / 'command.json').write_text(json.dumps(cmd, indent=2) + '\n')
                guest = Guest(cmd, target / 'guest.log')
                try:
                    guest.expect(f'panic: native fs v{version}: rebuild separate image'.encode(),
                                 35, allow_failure=True)
                    if b'$ ' in guest.data:
                        raise RuntimeError('old format reached the shell')
                finally:
                    guest.close()
            result['status'] = 'passed'
        except Exception as error:
            result['error'] = str(error)
        if digest(source) != before:
            result.update(status='failed', error='source image changed')
        results.append(result)
    (output / 'results.json').write_text(json.dumps(results, indent=2) + '\n')
    print(json.dumps(results))
    return 0 if all(r['status'] == 'passed' for r in results) else 1


if __name__ == '__main__':
    raise SystemExit(main())
