#!/usr/bin/env python3
"""Build a private 128 MiB ext4 p3 image with the original benchmark files.

The official root image is read only. Its /musl/ltp tree is intentionally
excluded; the original non-LTP /musl entries are copied without editing and
the separately identified UnixBench sort.src input is added verbatim.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile

SECTOR_SIZE = 512
P3_SECTORS = 262144
P3_BYTES = P3_SECTORS * SECTOR_SIZE
SORT_SRC_BYTES = 8546
SORT_SRC_SHA256 = "1feb22f7597b95f7e37f41c36bfe0b713f68cd37666b3125df01e01a875cdf81"
BLOCK_SIZE = 4096
EXPECTED_FEATURES = {"filetype", "extent", "sparse_super", "large_file", "extra_isize"}
SAFE_COMPONENT = re.compile(r"^[A-Za-z0-9._+-]+$")
MKFS_FEATURES = (
    "^has_journal,^ext_attr,^resize_inode,^dir_index,^64bit,^flex_bg,"
    "^huge_file,^dir_nlink,^metadata_csum"
)


def run(command, *, capture=False):
    return subprocess.run(
        command,
        check=True,
        text=True,
        stdout=subprocess.PIPE if capture else None,
        stderr=subprocess.PIPE if capture else None,
    )


def sha256_file(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def list_musl_entries(debugfs, source_image):
    result = run(
        [debugfs, "-R", "ls -p /musl", str(source_image)], capture=True
    )
    entries = []
    for line in result.stdout.splitlines():
        if not line.startswith("/"):
            continue
        fields = line.split("/")
        if len(fields) < 8:
            raise ValueError(f"unrecognized debugfs ls -p entry: {line!r}")
        name, mode = fields[5], fields[2]
        if name in (".", "..", "ltp"):
            continue
        if not SAFE_COMPONENT.fullmatch(name):
            raise ValueError(f"unsafe /musl filename: {name!r}")
        if mode.startswith("04"):
            kind = "directory"
            size = None
        elif mode.startswith("10"):
            kind = "file"
            if not fields[6].isdigit():
                raise ValueError(f"missing file size for /musl/{name}")
            size = int(fields[6])
        else:
            raise ValueError(f"unsupported /musl entry type for {name}: {mode}")
        entries.append((name, mode, kind, size))
    if not entries:
        raise ValueError("/musl contains no stageable entries")
    names = [entry[0] for entry in entries]
    if len(names) != len(set(names)):
        raise ValueError("duplicate /musl directory entry")
    required = {
        "busybox", "iozone", "iozone_testcode.sh", "lmbench_all",
        "lmbench_testcode.sh", "unixbench_testcode.sh", "fstime", "looper",
        "multi.sh", "tst.sh", "hello", "lib", "dhry2reg",
        "whetstone-double", "syscall", "context1", "pipe", "spawn", "execl",
        "arithoh", "short", "int", "long", "float", "double", "hanoi",
    }
    missing = sorted(required.difference(names))
    if missing:
        raise ValueError("missing required benchmark entries: " + ", ".join(missing))
    return entries


def extract_entries(debugfs, source_image, stage, entries):
    commands = []
    for name, mode, kind, _size in entries:
        if kind == "directory":
            commands.append(f"rdump /musl/{name} {stage}")
        else:
            commands.append(f"dump /musl/{name} {stage / name}")
    command_file = stage.parent / "debugfs-commands.txt"
    command_file.write_text("\n".join(commands) + "\n")
    result = run([debugfs, "-f", str(command_file), str(source_image)], capture=True)
    if "File not found" in result.stdout or "Error" in result.stdout:
        raise RuntimeError("debugfs failed while extracting /musl entries")
    command_file.unlink()
    for name, mode, kind, expected_size in entries:
        destination = stage / name
        if kind == "directory" and not destination.is_dir():
            raise RuntimeError(f"debugfs did not extract /musl/{name}")
        if kind == "file":
            if not destination.is_file() or destination.stat().st_size != expected_size:
                raise RuntimeError(f"size mismatch extracting /musl/{name}")
            destination.chmod(int(mode, 8) & 0o777)


def copy_sort_input(stage, sort_src):
    data = sort_src.read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    if len(data) != SORT_SRC_BYTES or digest != SORT_SRC_SHA256:
        raise ValueError(
            f"sort.src identity mismatch: bytes={len(data)} sha256={digest}"
        )
    destination = stage / "sort.src"
    if destination.exists():
        raise ValueError("official /musl unexpectedly already contains sort.src")
    destination.write_bytes(data)
    destination.chmod(0o644)
    (stage / "tmp").mkdir()
    (stage / "var" / "tmp").mkdir(parents=True)


def manifest_tree(stage):
    records = []
    for path in sorted(stage.rglob("*")):
        relative = path.relative_to(stage).as_posix()
        if path.is_symlink():
            raise ValueError(f"staged symlink requires explicit review: {relative}")
        if path.is_file():
            data = path.read_bytes()
            records.append({
                "path": relative,
                "kind": "file",
                "mode": format(path.stat().st_mode & 0o777, "04o"),
                "bytes": len(data),
                "sha256": hashlib.sha256(data).hexdigest(),
            })
        elif path.is_dir():
            records.append({
                "path": relative,
                "kind": "directory",
                "mode": format(path.stat().st_mode & 0o777, "04o"),
            })
    return records


def verify_image_payload(debugfs, image, records, temporary):
    verification = temporary / "verify"
    verification.mkdir()
    commands = []
    files = [record for record in records if record["kind"] == "file"]
    for record in files:
        relative = record["path"]
        destination = verification / relative
        destination.parent.mkdir(parents=True, exist_ok=True)
        commands.append(f"dump /{relative} {destination}")
    command_file = temporary / "verify-commands.txt"
    command_file.write_text("\n".join(commands) + "\n")
    result = run([debugfs, "-f", str(command_file), str(image)], capture=True)
    command_file.unlink()
    transcript = result.stdout + result.stderr
    if any(marker in transcript for marker in ("File not found", "No such file", "Error")):
        raise RuntimeError("could not read back every staged file from p3 image")
    for record in files:
        extracted = verification / record["path"]
        if not extracted.is_file() or extracted.stat().st_size != record["bytes"]:
            raise RuntimeError(f"p3 image file size mismatch: {record['path']}")
        if sha256_file(extracted) != record["sha256"]:
            raise RuntimeError(f"p3 image file hash mismatch: {record['path']}")


def validate_ext4_image(dumpe2fs, image):
    result = run([dumpe2fs, "-h", str(image)], capture=True)
    fields = {}
    for line in result.stdout.splitlines():
        if ":" in line:
            key, value = line.split(":", 1)
            fields[key.strip()] = value.strip()
    features = set(fields.get("Filesystem features", "").split())
    expected_geometry = {
        "Block count": str(P3_BYTES // BLOCK_SIZE),
        "Block size": str(BLOCK_SIZE),
        "Inode size": "256",
    }
    if features != EXPECTED_FEATURES:
        raise ValueError(f"unexpected p3 features: {sorted(features)}")
    for key, expected in expected_geometry.items():
        if fields.get(key) != expected:
            raise ValueError(f"unexpected {key}: {fields.get(key)!r}")


def build(source_image, sort_src, output, debugfs, mkfs_ext4, dumpe2fs, e2fsck):
    source_image = source_image.resolve(strict=True)
    sort_src = sort_src.resolve(strict=True)
    output = output.absolute()
    receipt_path = output.with_suffix(output.suffix + ".json")
    if not source_image.is_file() or not sort_src.is_file():
        raise ValueError("source image and sort.src must be regular files")
    if output.exists() or receipt_path.exists():
        raise FileExistsError("output image or receipt already exists")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="lwext4-stage-", dir=output.parent) as temp:
        temporary = Path(temp)
        stage = temporary / "musl"
        stage.mkdir()
        entries = list_musl_entries(debugfs, source_image)
        extract_entries(debugfs, source_image, stage, entries)
        copy_sort_input(stage, sort_src)
        staged_files = manifest_tree(stage)
        image = temporary / "p3.img"
        with image.open("xb") as stream:
            stream.truncate(P3_BYTES)
        command = [
            mkfs_ext4, "-q", "-F", "-b", "4096", "-I", "256",
            "-O", MKFS_FEATURES, "-d", str(stage), str(image),
        ]
        run(command)
        validate_ext4_image(dumpe2fs, image)
        verify_image_payload(debugfs, image, staged_files, temporary)
        run([e2fsck, "-fn", str(image)])
        image_hash = hashlib.sha256(image.read_bytes()).hexdigest()
        receipt = {
            "source_image": str(source_image),
            "source_image_sha256": sha256_file(source_image),
            "sort_src": {
                "source": str(sort_src),
                "bytes": SORT_SRC_BYTES,
                "sha256": SORT_SRC_SHA256,
                "note": "suite input restored from its identified upstream source; absent on official disk",
            },
            "filesystem": {
                "bytes": P3_BYTES,
                "sectors": P3_SECTORS,
                "sector_size": SECTOR_SIZE,
                "block_size": 4096,
                "inode_size": 256,
                "mkfs_features": MKFS_FEATURES,
                "verified_features": sorted(EXPECTED_FEATURES),
                "sha256": image_hash,
            },
            "excluded_tree": "/musl/ltp",
            "staged_entries": staged_files,
        }
        receipt_temp = temporary / "receipt.json"
        receipt_temp.write_text(json.dumps(receipt, indent=2, sort_keys=True) + "\n")
        os.link(image, output)
        os.link(receipt_temp, receipt_path)
    print(json.dumps({
        "image": str(output),
        "receipt": str(receipt_path),
        "image_sha256": image_hash,
        "staged_files": sum(item["kind"] == "file" for item in staged_files),
        "staged_bytes": sum(item.get("bytes", 0) for item in staged_files),
        "p3_sectors": P3_SECTORS,
    }, sort_keys=True))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source-image", required=True, type=Path)
    parser.add_argument("--sort-src", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--debugfs", default="debugfs")
    parser.add_argument("--mkfs-ext4", default="mkfs.ext4")
    parser.add_argument("--dumpe2fs", default="dumpe2fs")
    parser.add_argument("--e2fsck", default="e2fsck")
    args = parser.parse_args()
    build(args.source_image, args.sort_src, args.output,
          args.debugfs, args.mkfs_ext4, args.dumpe2fs, args.e2fsck)


if __name__ == "__main__":
    main()
