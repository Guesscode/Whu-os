#!/usr/bin/env python3
"""Create the project's MBR auxiliary disk from a native partition, offline.

Only creates a new file. Never reads or rewrites an official test disk.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import signal
import struct
import subprocess
import tempfile

SECTOR = 512
NATIVE_START, NATIVE_SECTORS = 2048, 4000
FAT_START, FAT_SECTORS = 6144, 65536
DISK_SECTORS = FAT_START + FAT_SECTORS
FAT_ARGS = ['-F', '16', '-S', '512', '-s', '4', '-R', '1', '-r', '512',
            '-f', '2', '-a', '-h', str(FAT_START), '--invariant',
            '-i', '57485532', '-n', 'WHU_FAT16']


def tool_id():
    program = shutil.which('mkfs.fat')
    if not program:
        raise RuntimeError('mkfs.fat is required in the fixed Docker build image')
    return hashlib.sha256(Path(program).read_bytes()).hexdigest()


def native_header(stream, offset):
    stream.seek(offset + 1024)
    raw = stream.read(32)
    if len(raw) != 32:
        raise ValueError('short native superblock')
    sb = struct.unpack('<8I', raw)
    magic, size, data, inodes, log_count, log_start, inode_start, bitmap_start = sb
    if magic != 0x10203042 or size != NATIVE_SECTORS*SECTOR//1024:
        raise ValueError('expected the complete native v3 partition')
    if not 2 <= inodes <= 65535 or log_count < 2 or log_start != 2:
        raise ValueError('invalid native inode/log geometry')
    inode_blocks, bitmap_blocks = inodes//8+1, size//8192+1
    if (inode_start != log_start+log_count or
            bitmap_start != inode_start+inode_blocks or
            bitmap_start+bitmap_blocks >= size or
            data != size-bitmap_start-bitmap_blocks):
        raise ValueError('overlapping or out-of-range native metadata')
    return sb


def inspect(path):
    with Path(path).open('rb') as stream:
        mbr = stream.read(SECTOR)
        if len(mbr) != SECTOR or mbr[510:] != b'\x55\xaa':
            raise ValueError('invalid auxiliary MBR')
        parts = []
        for index, (kind, start, sectors) in enumerate(
                ((0x7f, NATIVE_START, NATIVE_SECTORS),
                 (0x0e, FAT_START, FAT_SECTORS))):
            entry = struct.unpack_from('<B3sB3sII', mbr, 446 + index*16)
            if entry[0] or entry[2:] != (kind, b'\xfe\xff\xff', start, sectors):
                raise ValueError('unexpected auxiliary partition layout')
            parts.append(dict(minor=index+1, type=kind, start_lba=start, sectors=sectors))
        if any(mbr[478:510]) or Path(path).stat().st_size != DISK_SECTORS*SECTOR:
            raise ValueError('unexpected auxiliary size or extra partition')
        native = native_header(stream, NATIVE_START*SECTOR)
        stream.seek(FAT_START*SECTOR)
        bpb = stream.read(SECTOR)
        bps, spc, reserved, fats, roots, total16 = struct.unpack_from('<HBHBHH', bpb, 11)
        fat_sectors = struct.unpack_from('<H', bpb, 22)[0]
        total = total16 or struct.unpack_from('<I', bpb, 32)[0]
        hidden = struct.unpack_from('<I', bpb, 28)[0]
        root_sectors = (roots*32 + bps-1)//bps if bps else 0
        clusters = (total-reserved-fats*fat_sectors-root_sectors)//spc if spc else 0
        if (bps, spc, reserved, fats, roots, total, hidden) != (512,4,1,2,512,65536,6144):
            raise ValueError('unexpected FAT BPB')
        if bpb[510:] != b'\x55\xaa' or not 4085 <= clusters < 65525:
            raise ValueError('not a FAT16 filesystem')
        if (clusters+2)*2 > fat_sectors*bps:
            raise ValueError('FAT cannot address data clusters')
    return dict(bytes=DISK_SECTORS*SECTOR, sector_size=SECTOR, partitions=parts,
                native_magic=hex(native[0]), native_blocks=native[1],
                fat=dict(variant=16, sectors_per_cluster=spc, clusters=clusters,
                         sectors_per_fat=fat_sectors))


def build(native, output):
    native, output = Path(native), Path(output)
    if native.stat().st_size != NATIVE_SECTORS*SECTOR:
        raise ValueError('native partition must retain all 2000 1024-byte blocks')
    with native.open('rb') as stream:
        native_header(stream, 0)
    if output.exists():
        raise FileExistsError(output)
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='aux-build-', dir=output.parent) as temporary:
        fat, combined = Path(temporary)/'fat.img', Path(temporary)/'combined.img'
        with fat.open('xb') as stream:
            stream.truncate(FAT_SECTORS*SECTOR)
        subprocess.run(['mkfs.fat', *FAT_ARGS, str(fat)], check=True)
        subprocess.run(['fsck.fat', '-n', str(fat)], check=True)
        mbr = bytearray(SECTOR)
        for index, (kind, start, sectors) in enumerate(
                ((0x7f,NATIVE_START,NATIVE_SECTORS),(0x0e,FAT_START,FAT_SECTORS))):
            struct.pack_into('<B3sB3sII',mbr,446+index*16,
                             0,b'\xfe\xff\xff',kind,b'\xfe\xff\xff',start,sectors)
        mbr[510:] = b'\x55\xaa'
        with combined.open('xb') as stream:
            stream.truncate(DISK_SECTORS*SECTOR)
            stream.seek(0); stream.write(mbr)
            for source, start in ((native,NATIVE_START),(fat,FAT_START)):
                stream.seek(start*SECTOR)
                with source.open('rb') as partition:
                    shutil.copyfileobj(partition, stream)
            stream.flush(); os.fsync(stream.fileno())
        layout = inspect(combined)
        # link is exclusive and atomic on the same filesystem, as in mkfs.
        os.link(combined, output)
        return layout


def main():
    def cancelled(number, frame):
        del frame
        raise SystemExit(128 + number)
    signal.signal(signal.SIGTERM, cancelled)
    parser = argparse.ArgumentParser(description=__doc__)
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument('--tool-id', action='store_true')
    group.add_argument('--inspect', metavar='DISK')
    group.add_argument('--native', metavar='PARTITION')
    parser.add_argument('--output')
    args = parser.parse_args()
    if args.tool_id:
        print(tool_id())
    elif args.inspect:
        print(json.dumps(inspect(args.inspect), sort_keys=True))
    else:
        if not args.output:
            parser.error('--native requires --output')
        print(json.dumps(build(args.native, args.output), sort_keys=True))


if __name__ == '__main__':
    main()
