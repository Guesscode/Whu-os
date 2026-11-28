#!/usr/bin/env python3
"""Run independent UnixBench U0 with a frozen make all kernel, init and mkfs.

Inside the contest Docker image, pass --source (the built release snapshot),
--disk, --profile and a fresh --out directory. If the probe is newer than the
frozen source, also pass --fstime-source. Use --full with --sort-source to run
all 27 programs per libc on a private disk with the original scripts and input.
Use --shell-recheck with the same input for #17-19 without in-window file observation.
Keep the unixbench Python and C fixtures together.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import struct
import subprocess
import sys

PROGRAMS = ("dhry2reg", "whetstone-double", "syscall")
HERE = Path(__file__).resolve().parent


def save(path, value):
    path.write_text(json.dumps(value, indent=2) + "\n")


def inventory(disk, out, machine):
    from busybox import image_cat

    rows = {}
    for libc in ("musl", "glibc"):
        dest = out / libc
        dest.mkdir()
        script = image_cat(disk, f"/{libc}/unixbench_testcode.sh", dest / "script.debugfs.log")
        (dest / "unixbench_testcode.sh").write_bytes(script)
        pipelines = [line for line in script.decode().splitlines()
                     if line and not line.startswith("#") and " | " in line]
        argvs = [shlex.split(line.split(" | ", 1)[0]) for line in pipelines]
        if len(argvs) != 27 or argvs[:3] != [["./" + name, "10"] for name in PROGRAMS]:
            raise ValueError(f"{libc} original UnixBench inventory differs")
        rows[libc] = dict(script_sha256=hashlib.sha256(script).hexdigest(), original_argvs=argvs, elfs={})
        for name in PROGRAMS:
            path = f"/{libc}/{name}"
            data = image_cat(disk, path, dest / (name + ".debugfs.log"))
            if data[:6] != b"\x7fELF\x02\x01" or int.from_bytes(data[18:20], "little") != machine:
                raise ValueError(f"{path} has the wrong architecture")
            header = struct.unpack_from("<16sHHIQQQIHHHHHH", data)
            segments = [struct.unpack_from("<IIQQQQQQ", data, header[5]+i*header[9]) for i in range(header[10])]
            interp = [data[p[2]:p[2]+p[5]].rstrip(b"\0").decode() for p in segments if p[0]==3]
            (dest / name).write_bytes(data)
            rows[libc]["elfs"][name] = dict(path=path, bytes=len(data),
                                            sha256=hashlib.sha256(data).hexdigest(), interpreter=interp)
        objdump = ("riscv64-linux-gnu-" if machine == 243 else "loongarch64-linux-gnu-") + "objdump"
        dump = subprocess.check_output([objdump, "-d", str(dest / "syscall")], text=True)
        (dest / "syscall.asm").write_text(dump)
        rows[libc]["mix_calls_umask"] = bool(re.search(r"\b(?:jal|bl)\b[^\n]*<umask@plt>", dump))
    return rows


def parse(data, output=None):
    rows = []
    for libc in ("musl", "glibc"):
        for name in PROGRAMS:
            start = f"U0-BEGIN /{libc} ./{name} 10\n"
            end = re.compile(r"^U0-END /" + libc + r" \./" + name
                             + r" pid=(\d+) waited=(-?\d+) raw=(-?\d+) elapsed_ms=(\d+) timeout=([01]) closed=([01])$", re.M)
            row = dict(libc=libc, argv=["./" + name, "10"], raw_wait=None, count=[], status="not-run")
            rows.append(row)
            if start not in data:
                continue
            tail = data.split(start, 1)[1]
            tail = re.split(r"^U0-BEGIN ", tail, maxsplit=1, flags=re.M)[0]
            match = end.search(tail)
            body = tail[:match.start()] if match else tail
            if output is not None:
                evidence = output / libc / (name + ".log")
                evidence.write_text(start + (tail[:match.end()] + "\n" if match else tail))
            row["count"] = re.findall(r"^COUNT\|[^\n]*$", body, re.M)
            row["time"] = re.findall(r"^TIME\|[^\n]*$", body, re.M)
            if not match:
                row["status"] = "missing-wait"
                continue
            pid, waited, raw, ms, timeout, closed = map(int, match.groups())
            row.update(pid=pid, waited=waited, raw_wait=raw, elapsed_ms=ms,
                       exit_code=(raw >> 8) if not raw & 127 else None,
                       signal=raw & 127, timed_out=bool(timeout), closed=bool(closed))
            whet = name == "whetstone-double"
            pattern = r"COUNT\|(\d+\.\d+)\|0\|MWIPS" if whet else r"COUNT\|(\d+)\|1\|lps"
            valid = len(row["count"]) == 1 and re.fullmatch(pattern, row["count"][0])
            valid = bool(valid and float(valid[1]) > 0)
            if whet:
                time_field = len(row["time"]) == 1 and re.fullmatch(r"TIME\|(\d+\.\d+)", row["time"][0])
                seconds = float(time_field[1]) if time_field else 0.0
                passes = re.search(r"^Use (\d+)  passes \(x 100\)$", body, re.M)
                row["measured_seconds"] = seconds
                row["calibrated_passes"] = int(passes[1]) if passes else None
                row["sections"] = re.findall(r"^N([1-8]) ", body, re.M)
                valid = (valid and seconds > 0 and row["calibrated_passes"] and
                         row["sections"] == list("12345678") and "Wrong answer" not in body)
                # The benchmark calibrates its pass count and prints aggregate
                # section time to 1 ms. This can legitimately differ from 10 s.
                timing_ok = seconds > 0 and seconds * 1000 <= ms + 1
            else:
                # The parent starts before fork and reads the same monotonic
                # clock after reaping the child armed with alarm(10).
                timing_ok = ms >= 10000
            row["timing_ok"] = timing_ok
            if timeout:
                row["status"] = "timeout"
            elif waited != pid or not closed:
                row["status"] = "wait-or-cleanup-failed"
            elif raw:
                row["status"] = "child-failed"
            elif not valid:
                row["status"] = "invalid-output"
            elif not timing_ok:
                row["status"] = "inconsistent-time"
            else:
                row["status"] = "output-and-exit-ok"
            row["error_lines"] = [s for s in body.splitlines() if s.startswith(("U0-EXEC", "U0-CHDIR"))
                                  or "error" in s.lower()]
    return rows


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--source", required=True, type=Path)
    p.add_argument("--profile", required=True, choices=("riscv-qemu", "loongarch-qemu"))
    p.add_argument("--disk", required=True, type=Path)
    p.add_argument("--out", required=True, type=Path)
    p.add_argument("--fstime-source", type=Path)
    modes = p.add_mutually_exclusive_group()
    modes.add_argument("--full", action="store_true", help="run the 27 original UnixBench calls per libc")
    modes.add_argument("--shell-recheck", action="store_true", help="run the three original shell calls per libc, checking residue only after exit")
    p.add_argument("--sort-source", type=Path, help="scripts/unixbench/sort.src from testsuits-for-oskernel 8b58dd16")
    a = p.parse_args()
    extended = a.full or a.shell_recheck
    if extended and a.sort_source is None:
        p.error("the selected mode requires the original --sort-source input")
    root, disk, out = (path.resolve() for path in (a.source, a.disk, a.out))
    probe = (a.fstime_source or root / "user/linux_ext4test.c").resolve()
    out.mkdir(parents=True)  # never overwrite an earlier run
    sys.path.insert(0, str(root / "scripts/boot"))
    from submission import digest, run_guest
    from libcbench import DISK_SHA

    rv = a.profile == "riscv-qemu"
    arch = "riscv64" if rv else "loongarch64"
    machine = 243 if rv else 258
    qemu = os.environ.get("QEMU_RISCV" if rv else "QEMU_LOONGARCH", "qemu-system-" + arch)
    version = subprocess.check_output([qemu, "--version"], text=True).splitlines()[0]
    if not re.search(r"version 9\.2\.1\b", version):
        raise ValueError("expected QEMU 9.2.1")
    if "," in str(disk) or "," in str(out):
        raise ValueError("QEMU drive paths must be comma-free")
    inputs = {str(disk): digest(disk)}
    if inputs[str(disk)] != DISK_SHA[a.profile]:
        raise ValueError("official input SHA mismatch")
    inv = inventory(disk, out, machine)
    fixtures = []
    if extended:
        import unixbench_full
        fixtures = unixbench_full.prepare(inv, disk, out, a.sort_source, machine)
    save(out / "inputs.json", inv)

    build = root / "build/submission" / a.profile
    kernel = root / ("kernel-rv" if rv else "kernel-la")
    init = build / "user/_init"
    mkfs = build / "host/mkfs"
    guest = HERE / "unixbench-u0.c"
    rules = out / "probe.mk"
    compile_guest = 'u0-probes:\n\t$(CC) $(UFLAGS) $(UB_FLAGS) -I"$(U0_OUT)" -g0 -nostdlib -static -no-pie -Wl,--strip-all,-Ttext-segment=0x10000,-z,max-page-size=4096 -o "$(U0_OUT)/_contest" "$(U0_GUEST)"\n'
    if not extended:
        compile_guest += '\t$(CC) $(UFLAGS) -g0 -nostdlib -static -no-pie -Wl,--strip-all,-Ttext-segment=0x10000,-z,max-page-size=4096 -Iuser -o "$(U0_OUT)/_linux_ext4test" "$(U0_RESOURCE)"\n'
    rules.write_text(compile_guest)
    defines = ["-DUNIXBENCH_FULL"] if extended else []
    if a.shell_recheck:
        defines.append("-DUNIXBENCH_SHELL_RECHECK")
    aux = out / "aux.img"
    commands = [
        ["make", "--no-print-directory", "-f", "Makefile", "-f", str(rules), "u0-probes",
         "PROFILE=" + a.profile, "U0_OUT=" + str(out), "U0_GUEST=" + str(guest), "U0_RESOURCE=" + str(probe), "UB_FLAGS=" + " ".join(defines)],
        [str(mkfs), str(out / "native.img"), str(init), str(out / "_contest"),
         *([str(f) for f in fixtures] if extended else [str(out / "_linux_ext4test")])],
        [sys.executable, str(root / "scripts/mkaux.py"), "--native", str(out / "native.img"), "--output", str(aux)],
    ]
    save(out / "build-commands.json", commands)
    with (out / "build.log").open("wb") as log:
        for cmd in commands:
            subprocess.run(cmd, cwd=root, check=True, stdout=log, stderr=subprocess.STDOUT)
    inputs[str(aux)] = digest(aux)
    deps = [kernel, init, mkfs, HERE / "unixbench-u0.py", guest, out / "_contest"]
    if extended:
        deps.extend([HERE / "unixbench_full.py", HERE / "unixbench-fstime.h", HERE / "unixbench-shell.h",
                     out / "unixbench-cases.h", *fixtures])
    else:
        deps.extend([probe, out / "_linux_ext4test"])
    save(out / "artifacts.json", {str(path): digest(path) for path in deps})
    cmd = [qemu, "-machine", "virt", "-kernel", str(kernel), "-m", "1G", "-smp", "1",
           "-nographic", "-no-reboot", "-net", "none", "-snapshot"]
    if rv:
        cmd += ["-bios", "default"]
    for n, path in enumerate((disk, aux)):
        readonly = ",readonly=on" if n == 0 else ""
        device = (f"virtio-blk-device,drive=x{n},bus=virtio-mmio-bus.{n}" if rv else
                  f"virtio-blk-pci,drive=x{n},romfile=")
        cmd += ["-drive", f"file={path},format=raw,if=none,id=x{n}{readonly}", "-device", device]
    save(out / "command.json", cmd)
    (out / "qemu-version.txt").write_text(version + "\n")
    errors = run_guest(cmd, out, 4200 if extended else 1200, False)
    after = {path: digest(path) for path in inputs}
    data = (out / "guest.log").read_text(errors="replace")
    if extended:
        rows, full_errors = unixbench_full.parse(data, inv, out, shell_recheck=a.shell_recheck)
        errors.extend(full_errors)
    else:
        rows = parse(data, out)
    starts = re.findall(r"^U0-BEGIN (.+)$", data, re.M)
    expected = [f"/{libc} ./{name} 10" for libc in ("musl", "glibc") for name in PROGRAMS]
    if not extended and starts != expected + ["/ /linux_ext4test fstime_resources"]:
        errors.append("incomplete or out-of-order U0 invocations")
    if re.search(r"panic:|BOOT-FAIL:|usertrap(?:\(\))?:", data):
        errors.append("guest fault")
    masks = re.findall(r"^U0-WITNESS umask\(022\)=(-?\d+)$", data, re.M)
    mask = int(masks[0]) if len(masks) == 1 else None
    for row in rows:
        if (row["argv"] == ["./syscall", "10"] and inv[row["libc"]]["mix_calls_umask"]
                and mask is not None and mask < 0):
            row["mix_semantics"] = f"umask(022) unsupported rc={mask}"
    fs = re.search(r"^U0-END / /linux_ext4test pid=(\d+) waited=(\d+) raw=0 elapsed_ms=\d+ timeout=0 closed=1$", data, re.M)
    fs_ok = (fs is not None and fs[1] == fs[2] and data.count("linux_ext4test: PASS fstime_resources") == 1)
    if "submission: runner exit=0; powering off" not in data:
        errors.append("missing successful U0 exit and init shutdown")
    if not extended and not all(row["status"] == "output-and-exit-ok" for row in rows):
        errors.append("original outputs or exits incomplete")
    if data.count("U0-LOADER removed") != 1:
        errors.append("missing interpreter cleanup")
    if inputs != after:
        errors.append("input disk hash changed")
    if not extended and not fs_ok:
        errors.append("fstime resource probe failed")
    if mask is None or not all(row["mix_calls_umask"] for row in inv.values()):
        errors.append("missing syscall mix evidence")
    elif mask < 0:
        errors.append(f"syscall mix requires umask(022), independent probe returned {mask}")
    save(out / "result.json", dict(profile=a.profile, suite="shell-recheck" if a.shell_recheck else "full" if a.full else "U0",
                                   originals=rows, fs_ok=None if extended else fs_ok, umask_witness=mask,
                                   images_before=inputs, images_after=after, errors=errors))
    print(a.profile, errors, flush=True)
    return int(bool(errors))


if __name__ == "__main__":
    raise SystemExit(main())
