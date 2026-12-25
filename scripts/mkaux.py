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
EXT4_START, EXT4_SECTORS = FAT_START + FAT_SECTORS, 262144
DISK_SECTORS = EXT4_START + EXT4_SECTORS
LTP_START, LTP_SECTORS = DISK_SECTORS, 614400
PARTITIONS = ((0x7f, NATIVE_START, NATIVE_SECTORS),
              (0x0e, FAT_START, FAT_SECTORS),
              (0x83, EXT4_START, EXT4_SECTORS),
              (0x83, LTP_START, LTP_SECTORS))
EXT4_UUID = '57485533-0000-4000-8000-000000000003'
EXT4_BUILD_TIME = '946684800'  # 2000-01-01 00:00:00 UTC
EXT4_ARGS = ['-q', '-F', '-b', '4096', '-I', '256', '-m', '0',
             '-U', EXT4_UUID,
             '-O', '^has_journal,^ext_attr,^resize_inode,^dir_index,^64bit,^flex_bg,^huge_file,^dir_nlink,^metadata_csum',
             '-E', f'lazy_itable_init=0,hash_seed={EXT4_UUID}']
FAT_ARGS = ['-F', '16', '-S', '512', '-s', '4', '-R', '1', '-r', '512',
            '-f', '2', '-a', '-h', str(FAT_START), '--invariant',
            '-i', '57485532', '-n', 'WHU_FAT16']


def tool_id():
    tools = [shutil.which(name) for name in ('mkfs.fat', 'mkfs.ext4')]
    if not all(tools):
        raise RuntimeError('mkfs.fat and mkfs.ext4 are required in the fixed Docker build image')
    return hashlib.sha256(''.join(hashlib.sha256(Path(p).read_bytes()).hexdigest()
                                  for p in tools).encode()).hexdigest()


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
        has_ltp_partition = any(mbr[494:510])
        partitions = PARTITIONS if has_ltp_partition else PARTITIONS[:3]
        parts = []
        for index, (kind, start, sectors) in enumerate(partitions):
            entry = struct.unpack_from('<B3sB3sII', mbr, 446 + index*16)
            if entry[0] or entry[2:] != (kind, b'\xfe\xff\xff', start, sectors):
                raise ValueError('unexpected auxiliary partition layout')
            parts.append(dict(minor=index+1, type=kind, start_lba=start, sectors=sectors))
        disk_bytes = (DISK_SECTORS + (LTP_SECTORS if has_ltp_partition else 0))*SECTOR
        if os.fstat(stream.fileno()).st_size != disk_bytes:
            raise ValueError('unexpected auxiliary size')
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
        stream.seek(EXT4_START*SECTOR+1024)
        sb=stream.read(1024)
        compat,incompat,ro=struct.unpack_from('<III',sb,92)
        blocks,log_block=struct.unpack_from('<I',sb,4)[0],struct.unpack_from('<I',sb,24)[0]
        if (struct.unpack_from('<H',sb,56)[0]!=0xef53 or log_block!=2 or
                blocks*4096!=EXT4_SECTORS*SECTOR or compat or incompat&~0x42 or ro&~0x43 or
                struct.unpack_from('<H',sb,58)[0]!=1 or struct.unpack_from('<I',sb,232)[0]):
            raise ValueError('ext4 geometry/features/state outside writable admission')
    return dict(bytes=disk_bytes, sector_size=SECTOR, partitions=parts,
                native_magic=hex(native[0]), native_blocks=native[1],
                fat=dict(variant=16, sectors_per_cluster=spc, clusters=clusters,
                         sectors_per_fat=fat_sectors))


def build(native, output, *, ltp_partition=False):
    native, output = Path(native), Path(output)
    if native.stat().st_size != NATIVE_SECTORS*SECTOR:
        raise ValueError('native partition must retain all 2000 1024-byte blocks')
    with native.open('rb') as stream:
        native_header(stream, 0)
    if output.exists():
        raise FileExistsError(output)
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='aux-build-', dir=output.parent) as temporary:
        fat, ext4, combined = (Path(temporary)/name for name in ('fat.img','ext4.img','combined.img'))
        with fat.open('xb') as stream:
            stream.truncate(FAT_SECTORS*SECTOR)
        subprocess.run(['mkfs.fat', *FAT_ARGS, str(fat)], check=True)
        subprocess.run(['fsck.fat', '-n', str(fat)], check=True)
        with ext4.open('xb') as stream:
            stream.truncate(EXT4_SECTORS*SECTOR)
        # Keep an empty p3 volume byte-identical when make rebuilds it.
        ext4_env = dict(os.environ, E2FSPROGS_FAKE_TIME=EXT4_BUILD_TIME)
        subprocess.run(['mkfs.ext4', *EXT4_ARGS, str(ext4)], check=True, env=ext4_env)
        subprocess.run(['e2fsck', '-fn', str(ext4)], check=True)
        mbr = bytearray(SECTOR)
        partitions = PARTITIONS if ltp_partition else PARTITIONS[:3]
        for index, (kind, start, sectors) in enumerate(partitions):
            struct.pack_into('<B3sB3sII',mbr,446+index*16,
                             0,b'\xfe\xff\xff',kind,b'\xfe\xff\xff',start,sectors)
        mbr[510:] = b'\x55\xaa'
        with combined.open('xb') as stream:
            # Leave the optional test device blank for the guest formatter.
            stream.truncate((DISK_SECTORS + (LTP_SECTORS if ltp_partition else 0))*SECTOR)
            stream.seek(0); stream.write(mbr)
            for source, start in ((native,NATIVE_START),(fat,FAT_START),(ext4,EXT4_START)):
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
    parser.add_argument('--ltp-partition', action='store_true',
                        help='append a blank, sparse 300 MiB Linux partition for LTP')
    args = parser.parse_args()
    if args.ltp_partition and not args.native:
        parser.error('--ltp-partition requires --native')
    if args.tool_id:
        print(tool_id())
    elif args.inspect:
        print(json.dumps(inspect(args.inspect), sort_keys=True))
    else:
        if not args.output:
            parser.error('--native requires --output')
        print(json.dumps(build(args.native, args.output,
                               ltp_partition=args.ltp_partition), sort_keys=True))


if __name__ == '__main__':
    main()
