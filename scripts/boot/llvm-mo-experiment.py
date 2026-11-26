#!/usr/bin/env python3
"""Run an opt-in RISC-V MO experiment inside a private Docker source snapshot.

Never used by the submission build. Invoke from the snapshot root; use the
prescribed image, an idle reusable container and QEMU 9.2.1. Results retain
commands and failures, including a zero-benefit outcome.
"""
import argparse
import csv
import hashlib
import json
import os
from pathlib import Path
import re
import random
import shutil
import statistics
import struct
import subprocess
import sys
import time


ROOT = Path(__file__).resolve().parents[2]
MODES = ("gcc", "off", "on")
PROFILE = "riscv-qemu"
EXCLUDED = {"main.c", "proc.c", "spinlock.c", "sleeplock.c", "trap.c",
            "plic.c", "irq.c"}
TEST_PROGRAMS = "linux_threadtest linux_futextest linux_futexex linux_synctest"


def digest(path):
    h = hashlib.sha256()
    with Path(path).open("rb") as f:
        for block in iter(lambda: f.read(1024*1024), b""):
            h.update(block)
    return h.hexdigest()


def save(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2) + "\n")


def run(args, log):
    with log.open("wb") as output:
        p = subprocess.run(args, cwd=ROOT, stdout=output, stderr=subprocess.STDOUT)
    save(log.with_suffix(".command.json"), {"argv": args, "exit": p.returncode})
    if p.returncode:
        raise RuntimeError(f"exit {p.returncode}: {log}")


def elf_metrics(path):
    data = path.read_bytes()
    if data[:6] != b"\x7fELF\x02\x01":
        raise ValueError("expected little-endian ELF64")
    h = struct.unpack_from("<16sHHIQQQIHHHHHH", data)
    if h[2] != 243:
        raise ValueError("expected RISC-V")
    sections = [struct.unpack_from("<IIQQQQIIQQ", data, h[6] + i*h[11])
                for i in range(h[12])]
    st = sections[h[13]]
    names = data[st[4]:st[4]+st[5]]
    sec = {}
    for s in sections:
        name = names[s[0]:].split(b"\0", 1)[0].decode()
        sec[name] = {"bytes": s[5], "flags": s[2], "type": s[1]}
    loads = []
    for i in range(h[10]):
        p = struct.unpack_from("<IIQQQQQQ", data, h[5] + i*h[9])
        if p[0] == 1:
            loads.append(dict(flags=p[1], filesz=p[5], memsz=p[6], vaddr=p[3]))
    syms = subprocess.check_output(["riscv64-unknown-elf-nm", "-S", str(path)], text=True)
    outlined = [s for s in syms.splitlines() if "OUTLINED_FUNCTION" in s]
    disassembly = subprocess.check_output(
        ["riscv64-unknown-elf-objdump", "-d", str(path)], text=True)
    calls = [s.strip() for s in disassembly.splitlines()
             if re.search(r"\b(?:jal|jalr|j)\b.*<OUTLINED_FUNCTION", s)]
    pages = {page for p in loads for page in
             range(p["vaddr"]//4096, (p["vaddr"]+p["memsz"]+4095)//4096)}
    objects = sorted((path.parent/"kernel").rglob("*.o"))
    sizes = subprocess.check_output(
        ["riscv64-unknown-elf-size", "-A", *map(str, objects)], text=True)
    object_text = sum(int(n) for n in re.findall(
        r"^\.text(?:\.\S+)?\s+(\d+)\s+", sizes, re.M))
    return dict(sha256=digest(path), file_bytes=len(data), sections=sec, loads=loads,
                object_text_bytes=object_text, objects=len(objects),
                text_bytes=sec[".text"]["bytes"],
                executable_alloc_bytes=sum(s["bytes"] for s in sec.values() if s["flags"] & 6 == 6),
                alloc_file_bytes=sum(s["bytes"] for s in sec.values()
                                     if s["flags"] & 2 and s["type"] != 8),
                load_file_bytes=sum(p["filesz"] for p in loads),
                load_memory_bytes=sum(p["memsz"] for p in loads),
                load_memory_pages=len(pages),
                unwind_bytes=sum(s["bytes"] for n, s in sec.items() if n.startswith(".eh_frame")),
                outlined_symbols=outlined, outlined_call_sites=calls)


def prepare(out):
    selected = sorted(str(p.relative_to(ROOT)) for p in (ROOT/"kernel").glob("*.c")
                      if p.name not in EXCLUDED)
    save(out/"selection.json", {"clang_c_units": selected,
                               "excluded_core": sorted(EXCLUDED),
                               "architecture_boot_platform_assembly_user": "GCC unchanged"})
    wrapper = out/"cc-wrapper.py"
    wrapper.write_text('''#!/usr/bin/env python3
import json,os,sys
from pathlib import Path
mode=sys.argv[1]; args=sys.argv[2:]
selected=json.loads((Path(__file__).parent/'selection.json').read_text())['clang_c_units']
source=next((a for a in args if a.endswith('.c') or a.endswith('.S')),None)
use_clang=source in selected
cmd=(['clang','--target=riscv64-unknown-elf','-mllvm',
      '-enable-machine-outliner='+('always' if mode=='on' else 'never')]
     if use_clang else ['riscv64-unknown-elf-gcc'])+args
record=(json.dumps({'mode':mode,'source':source,'argv':cmd})+'\\n').encode()
fd=os.open(str(Path(__file__).parent/('compiler-'+mode+'.jsonl')),os.O_CREAT|os.O_WRONLY|os.O_APPEND,0o644)
os.write(fd,record);os.close(fd)
os.execvp(cmd[0],cmd)
''')
    tools = {}
    for name in ("clang", "riscv64-unknown-elf-gcc", "riscv64-unknown-elf-ld",
                 "riscv64-unknown-elf-objdump", "riscv64-unknown-elf-nm",
                 "/qemu-9.2.1/bin/qemu-system-riscv64"):
        path = Path(shutil.which(name)).resolve()
        tools[name] = dict(path=str(path), sha256=digest(path),
                           version=subprocess.check_output([str(path), "--version"], text=True))
    if not tools["/qemu-9.2.1/bin/qemu-system-riscv64"]["version"].startswith("QEMU emulator version 9.2.1"):
        raise RuntimeError("experiment requires QEMU 9.2.1")
    save(out/"tools.json", tools)


def make_args(mode, out):
    args = ["make", "-j4", f"PROFILE={PROFILE}", f"B=build/mo-{mode}/{PROFILE}",
            f"TEST_PROGRAMS={TEST_PROGRAMS}"]
    if mode != "gcc":
        args.append(f"CC=python3 {out/'cc-wrapper.py'} {mode}")
    return args


def build(out):
    prepare(out)
    status = {}
    for mode in MODES:
        try:
            target = "build" if mode == "gcc" else f"build/mo-{mode}/{PROFILE}/kernel.elf"
            run(make_args(mode, out)+[target], out/f"build-{mode}.log")
            status[mode] = dict(status="built", **elf_metrics(
                ROOT/f"build/mo-{mode}/{PROFILE}/kernel.elf"))
            dump = subprocess.check_output(["riscv64-unknown-elf-readelf", "-lSW",
                                            f"build/mo-{mode}/{PROFILE}/kernel.elf"], text=True)
            (out/f"readelf-{mode}.txt").write_text(dump)
        except Exception as e:
            status[mode] = dict(status="failed", error=str(e))
        save(out/"build.json", status)
    if any(r["status"] != "built" for r in status.values()):
        raise RuntimeError("one or more build configurations failed; see build.json")
    conf = dict(s.split("=", 1) for s in
                (ROOT/f"build/mo-gcc/{PROFILE}/run.conf").read_text().splitlines())
    save(out/"disk.json", {"path": conf["FS_IMAGE"], "sha256": digest(ROOT/conf["FS_IMAGE"]),
                           "qemu_mode": "fresh -snapshot per process; identical source image"})


def select(mode):
    conf = (ROOT/f"build/mo-gcc/{PROFILE}/run.conf").read_text()
    conf = re.sub(r"^KERNEL=.*$", f"KERNEL=build/mo-{mode}/{PROFILE}/kernel.elf", conf, flags=re.M)
    path = ROOT/f"build/{PROFILE}/run.conf"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(conf)


def functional(out):
    commands = ["abi_test", "linux_p0", "linux_static", "linux_dyn", "fp_test",
                "linux_run /linux_futextest", "linux_run /linux_synctest"]
    commands += [f"linux_run /linux_threadtest {m}" for m in
                 ("clone", "clear", "lifecycle", "exec", "pressure", "signal", "vm",
                  "observers", "signal-discard")]
    commands.append("usertests -q")
    status = []
    for mode in MODES:
        select(mode)
        for cpus in (1, 4):
            case = out/f"functional-{mode}-{cpus}cpu"
            case.mkdir(exist_ok=True)
            cmd = [sys.executable, "scripts/boot/smoke.py", "--profile", PROFILE,
                   "--cpus", str(cpus), "--bootargs", "boot.selftest=services",
                   "--commands", ",".join(commands), "--logs", str(case)]
            try:
                run(cmd, case/"runner.log")
                status.append(dict(mode=mode, cpus=cpus, status="passed"))
            except Exception as e:
                status.append(dict(mode=mode, cpus=cpus, status="failed", error=str(e)))
            save(out/"functional.json", status)
    if any(r["status"] != "passed" for r in status):
        raise RuntimeError("functional regression failed")


def basic(out, disk):
    expected = "95973543db6b84a9a5e70f30da466ce292867aff5b689fb14c88dc9406e378b8"
    before = digest(disk)
    if before != expected:
        raise RuntimeError("unexpected official RISC-V disk")
    manifest = out/"basic-manifest.tsv"
    run(["bash", "scripts/basic-image-inventory.sh", str(disk)], manifest)
    status = []
    try:
        for mode in ("off", "on"):
            select(mode)
            case = out/f"basic-{mode}"
            case.mkdir(exist_ok=True)
            cmd = [sys.executable, "scripts/boot/basic.py", "--profile", PROFILE,
                   "--disk", str(disk), "--manifest", str(manifest),
                   "--jobs", "1", "--logs", str(case)]
            try:
                run(cmd, case/"runner.log")
                status.append(dict(mode=mode, status="passed"))
            except Exception as e:
                status.append(dict(mode=mode, status="failed", error=str(e)))
    finally:
        after = digest(disk)
        save(out/"basic.json", {"runs": status, "disk_before": before, "disk_after": after,
                               "source_unchanged": before == after})
    if before != after or any(r["status"] != "passed" for r in status):
        raise RuntimeError("basic assertions or source disk protection failed")


def perf(out, runs):
    from smoke import Guest, command
    checks = json.loads((out/"functional.json").read_text())
    if len(checks) != 6 or any(c["status"] != "passed" for c in checks):
        raise RuntimeError("all six functional configurations must pass before timing")
    results = []
    # One discarded warmup and alternating order for each mode and timer backend.
    for backend in ("auto", "sbi"):
        for i in range(-1, runs):
            order = MODES if i % 2 == 0 else tuple(reversed(MODES))
            for mode in order:
                select(mode)
                cmd = command(PROFILE, 1, f"boot.selftest=perf timer.backend={backend}")
                path = out/f"perf-{backend}-{i}-{mode}.log"
                save(path.with_suffix(".command.json"), cmd)
                g = Guest(cmd, path)
                try:
                    g.expect(b"$ "); g.send("bench")
                    g.expect(b"BENCH syscall operations="); g.expect(b"\n"); g.expect(b"$ ")
                    samples = []
                    for kind, impl, ops, ticks, hz in re.findall(
                            rb"PERF (timer|page)=([a-z]+) operations=(\d+) ticks=(\d+) hz=(\d+)", g.data):
                        samples.append(dict(kind=kind.decode(), backend=impl.decode(),
                                            operations=int(ops), ticks=int(ticks), hz=int(hz),
                                            ns_per_op=int(ticks)*1e9/int(hz)/int(ops)))
                    ops, ns, p95 = re.search(
                        rb"BENCH syscall operations=(\d+) ns=(\d+) p95_batch_ns=(\d+)", g.data).groups()
                    samples.append(dict(kind="syscall", backend=backend, operations=int(ops),
                                        ns=int(ns), ns_per_op=int(ns)/int(ops), p95_batch_ns=int(p95)))
                    if len(samples) != (5 if backend == "auto" else 4):
                        raise RuntimeError("incomplete timer/page/syscall metrics")
                    for sample in samples:
                        results.append(dict(mode=mode, timer=backend, run=i, warmup=i<0, **sample))
                finally:
                    g.close()
                    save(out/"samples.json", results)
    summarize(out, results, runs)


def summarize(out, results, runs):
    summary = []
    keys = sorted({(r["mode"], r["timer"], r["kind"], r["backend"]) for r in results})
    for key in keys:
        rows = [r for r in results if not r["warmup"] and
                (r["mode"], r["timer"], r["kind"], r["backend"]) == key]
        values = [r["ns_per_op"] for r in rows]
        if len(values) != runs:
            raise RuntimeError("incomplete repetitions")
        summary.append(dict(zip(("mode", "timer", "kind", "backend"), key), runs=len(values),
                            median_ns=statistics.median(values), min_ns=min(values), max_ns=max(values),
                            median_p95_batch_ns=(statistics.median(r["p95_batch_ns"] for r in rows)
                                                 if key[2] == "syscall" else None)))
    save(out/"performance.json", summary)


def workload(out, runs):
    from smoke import Guest, command
    results = json.loads((out/"samples.json").read_text())
    if any(r["kind"] == "sync_workload_wall" for r in results):
        raise RuntimeError("workload samples already present; preserve prior evidence")
    save(out/"micro-samples.json", results)
    samples = []
    for i in range(-1, runs):
        for mode in MODES if i % 2 == 0 else tuple(reversed(MODES)):
            select(mode)
            cmd = command(PROFILE, 4)
            path = out/f"workload-{i}-{mode}.log"
            save(path.with_suffix(".command.json"), cmd)
            g = Guest(cmd, path)
            try:
                g.expect(b"$ ")
                start = time.monotonic_ns()
                g.send("linux_run /linux_synctest")
                g.expect(b"linux-run: /linux_synctest exit=0", 90)
                g.expect(b"\n"); g.expect(b"$ ")
                elapsed = time.monotonic_ns()-start
                if b"linux_synctest: PASS " not in g.data or b"FAIL" in g.data:
                    raise RuntimeError("sync workload assertion failure")
                samples.append(dict(mode=mode, timer="workload-4cpu", run=i, warmup=i<0,
                                    kind="sync_workload_wall", backend="host-monotonic",
                                    operations=1, ns=elapsed, ns_per_op=elapsed,
                                    cpus=4, memory="128M", includes_boot=False))
            finally:
                g.close()
                save(out/"workload-samples.json", samples)
    save(out/"samples.json", results+samples)
    summarize(out, results+samples, runs)


def analyze(out):
    builds = json.loads((out/"build.json").read_text())
    samples = [r for r in json.loads((out/"samples.json").read_text()) if not r["warmup"]]
    rows = json.loads((out/"performance.json").read_text())
    rng = random.Random(0)
    comparisons = []
    for timer, kind, backend in sorted({(r["timer"], r["kind"], r["backend"]) for r in samples}):
        groups = {}
        for mode in MODES:
            groups[mode] = {r["run"]: r["ns_per_op"] for r in samples
                            if (r["mode"], r["timer"], r["kind"], r["backend"]) ==
                            (mode, timer, kind, backend)}
        if len(groups["off"]) < 7 or groups["off"].keys() != groups["on"].keys():
            raise RuntimeError("incomplete paired samples")
        deltas = [(groups["on"][i]/groups["off"][i]-1)*100 for i in sorted(groups["off"])]
        estimates = sorted(statistics.median(rng.choices(deltas, k=len(deltas))) for _ in range(10000))
        comparisons.append(dict(timer=timer, kind=kind, backend=backend, pairs=len(deltas),
                                paired_changes_percent=deltas,
                                median_paired_change_percent=statistics.median(deltas),
                                bootstrap_median_95_percent=[estimates[249], estimates[9749]],
                                bootstrap_note="small-sample exploratory interval, not proof of equivalence",
                                median_ratio_change_percent=(statistics.median(groups["on"].values())/
                                                             statistics.median(groups["off"].values())-1)*100))
    with (out/"performance.csv").open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=list(rows[0]))
        writer.writeheader(); writer.writerows(rows)
    static = []
    for mode in MODES:
        b = builds[mode]
        static.append(dict(mode=mode, **{key: b[key] for key in
                           ("file_bytes", "text_bytes", "object_text_bytes", "load_file_bytes",
                            "load_memory_bytes", "load_memory_pages", "unwind_bytes")},
                           helpers=len(b["outlined_symbols"]), call_sites=len(b["outlined_call_sites"])))
    with (out/"size.csv").open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=list(static[0]))
        writer.writeheader(); writer.writerows(static)
    save(out/"comparison.json", {"size": static, "performance": comparisons,
                               "limitations": ["RISC-V subset of C units; mixed GCC/Clang build",
                                               "kernel .eh_frame absent; user unwinder unchanged",
                                               "QEMU TCG timing is not hardware timing",
                                               "no full official platform rerun or new score; basic is a separate regression",
                                               "default build unchanged"]})


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--stage", choices=("build", "functional", "basic", "perf", "workload", "analyze"), required=True)
    p.add_argument("--output", required=True)
    p.add_argument("--disk", type=Path, help="verified official RISC-V disk; basic stage only")
    p.add_argument("--runs", type=int, default=7)
    a = p.parse_args()
    if a.runs < 7:
        p.error("at least seven measured runs required")
    if a.stage == "basic" and (a.disk is None or not a.disk.is_file()):
        p.error("basic stage requires --disk")
    if a.stage != "analyze" and (ROOT/".git").exists():
        p.error("build and guest stages require a private source snapshot without .git")
    os.chdir(ROOT)
    os.environ["QEMU_RISCV"] = "/qemu-9.2.1/bin/qemu-system-riscv64"
    out = Path(a.output).resolve(); out.mkdir(parents=True, exist_ok=True)
    if a.stage == "build": build(out)
    elif a.stage == "functional": functional(out)
    elif a.stage == "basic": basic(out, a.disk.resolve())
    elif a.stage == "perf": perf(out, a.runs)
    elif a.stage == "workload": workload(out, a.runs)
    else: analyze(out)


if __name__ == "__main__":
    main()
