#!/usr/bin/env python3
"""Build a little-endian glibc C.UTF-8 archive from the vendored locale sources."""
import argparse
import gzip
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import zlib


ROOT = Path(__file__).resolve().parent
SOURCE = ROOT / 'localedata'


def valid_archive(path, manifest):
    size = manifest['archive_bytes']
    try:
        if path.stat().st_size > size:
            return False
        with gzip.open(path, 'rb') as stream:
            archive = stream.read(size + 1)
    except (OSError, EOFError, zlib.error):
        return False
    return len(archive) == size and hashlib.sha256(archive).hexdigest() == manifest['archive_sha256']


def prepare_locales(directory):
    locales = directory / 'locales'
    shutil.copytree(SOURCE / 'locales', locales)
    translit = locales / 'translit_emojis'
    # Older localedef versions require Unicode symbols on the left of rules.
    rules = translit.read_text(encoding='utf-8').splitlines(keepends=True)
    for index, rule in enumerate(rules):
        if rule and not rule[0].isascii():
            codepoint = ord(rule[0])
            width = 4 if codepoint <= 0xffff else 8
            rules[index] = f'<U{codepoint:0{width}X}>{rule[1:]}'
    translit.write_text(''.join(rules), encoding='utf-8')
    return locales


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    output = args.output.resolve()
    manifest = json.loads((ROOT / 'sources.json').read_text())
    for name, expected in manifest['inputs'].items():
        if hashlib.sha256((SOURCE / name).read_bytes()).hexdigest() != expected:
            parser.error(f'locale source differs from {manifest["package"]}: {name}')
    if valid_archive(output, manifest):
        return
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as directory:
        tmp = Path(directory)
        locales = prepare_locales(tmp)
        charmap = tmp / 'UTF-8'
        with gzip.open(SOURCE / 'charmaps/UTF-8.gz', 'rb') as src, charmap.open('wb') as dest:
            shutil.copyfileobj(src, dest)
        categories = tmp / 'C.utf8'
        categories.mkdir()
        archive_dir = tmp / 'usr/lib/locale'
        archive_dir.mkdir(parents=True)
        env = dict(os.environ, LC_ALL='C', I18NPATH=str(tmp))
        subprocess.run(['localedef', '--little-endian', '--no-archive', '-f', charmap,
                        '-i', locales / 'C', categories], env=env, check=True)
        subprocess.run(['localedef', '--little-endian', '--prefix', tmp,
                        '--add-to-archive', categories], env=env, check=True)
        compressed = tmp / output.name
        with (archive_dir / 'locale-archive').open('rb') as src, compressed.open('wb') as raw:
            with gzip.GzipFile(filename='', fileobj=raw, mode='wb', mtime=0) as gz:
                shutil.copyfileobj(src, gz)
        if not valid_archive(compressed, manifest):
            raise ValueError('generated archive differs from the recorded localedef result')
        os.replace(compressed, output)


if __name__ == '__main__':
    main()
