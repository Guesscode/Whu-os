"""Input binding and original-output checks for the optional full UnixBench run."""
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess

SORT_SHA = "1feb22f7597b95f7e37f41c36bfe0b713f68cd37666b3125df01e01a875cdf81"
PROGRAM_NAMES = ("dhry2reg", "whetstone-double", "syscall", "context1", "pipe", "spawn", "execl",
                 *("fstime",)*9, *("looper",)*3, "arithoh", "short", "int", "long",
                 "float", "double", "hanoi", "syscall")


def commands(inventory):
    """The only command-local environment assignment in the official script."""
    rows = []
    for index, words in enumerate(inventory["original_argvs"]):
        args = list(words)
        if index == 6:
            if args.pop(0) != "UB_BINDIR=./":
                raise ValueError("missing execl bindir")
        if args[0] != "./" + PROGRAM_NAMES[index] or len(args) > 10:
            raise ValueError("unexpected original invocation")
        rows.append(args)
    return rows


def fnv_bytes(data):
    value = 14695981039346656037
    for byte in data:
        value = ((value ^ byte)*1099511628211) & ((1 << 64)-1)
    return value


def prepare(inv, disk, out, sort_source, machine):
    from busybox import image_cat

    raw = sort_source.read_bytes()
    if hashlib.sha256(raw).hexdigest() != SORT_SHA:
        raise ValueError("expected scripts/unixbench/sort.src from testsuits-for-oskernel 8b58dd16")
    (out / "sort.src").write_bytes(raw)
    env = {**os.environ, "LC_ALL":"C"}
    def filter_cmd(argv, data):
        return subprocess.check_output(argv, input=data, env=env)
    sorted_bytes = filter_cmd(["sort"], raw)
    grep_bytes = filter_cmd(["grep", "the"], sorted_bytes)
    od_bytes = filter_cmd(["sort", "-n", "-k", "1"], filter_cmd(["od"], sorted_bytes))
    wc_bytes = filter_cmd(["wc"], grep_bytes)
    reference = (sorted_bytes, grep_bytes, b" ".join(od_bytes.split()), b" ".join(wc_bytes.split()))
    header = ["static const unsigned long shell_expected_hash[] = {" +
              ",".join(hex(fnv_bytes(data)) + "UL" for data in reference) + "};",
              "static const unsigned long shell_expected_length[] = {" +
              ",".join(str(len(data)) for data in reference) + "};",
              "static char *original_argv[2][27][11] = {"]
    for libc, inventory in inv.items():
        dest = out / libc
        argv = commands(inventory)
        header.append("{")
        for words in argv:
            header.append("{" + ", ".join(json.dumps(s) for s in words) + ", 0},")
        header.append("},")
        for name in sorted(set(PROGRAM_NAMES) | {"busybox", "tst.sh", "multi.sh", "sort.src"}):
            if name in inventory["elfs"]:
                continue
            path = f"/{libc}/{name}"
            stat = subprocess.run(["debugfs", "-R", "stat " + path, str(disk)], capture_output=True,
                                  timeout=30, check=True)
            (dest / (name + ".stat")).write_bytes(stat.stdout + stat.stderr)
            if name == "sort.src" and b"File not found" in stat.stderr:
                inventory["sort_input"] = dict(disk_path=path, disk_present=False,
                    supplied_from="testsuits-for-oskernel 8b58dd16 scripts/unixbench/sort.src",
                    bytes=len(raw), sha256=SORT_SHA)
                continue
            data = image_cat(disk, path, dest / (name + ".debugfs.log"))
            (dest / name).write_bytes(data)
            sha = hashlib.sha256(data).hexdigest()
            if name == "sort.src":
                if data != raw:
                    raise ValueError(f"{path}: different input")
                inventory["sort_input"] = dict(disk_path=path, disk_present=True, bytes=len(data), sha256=sha)
            elif name.endswith(".sh"):
                if not data.startswith(b"#! /bin/sh\n"):
                    raise ValueError(f"unexpected {path} interpreter")
                inventory.setdefault("scripts", {})[name] = dict(path=path, bytes=len(data), sha256=sha)
            else:
                if data[:6] != b"\x7fELF\x02\x01" or int.from_bytes(data[18:20],"little") != machine:
                    raise ValueError(f"{path}: wrong ELF")
                inventory["elfs"][name] = dict(path=path, bytes=len(data), sha256=sha)
    header.append("};")
    (out / "unixbench-cases.h").write_text("\n".join(header) + "\n")
    fixtures = [out / "sort.src"]
    for name in ("multi.sh", "tst.sh"):
        if inv["musl"]["scripts"][name]["sha256"] != inv["glibc"]["scripts"][name]["sha256"]:
            raise ValueError(f"{name}: per-libc scripts differ")
        dest = out / name
        shutil.copyfile(out / "musl" / name, dest)
        fixtures.append(dest)
    return fixtures


def check_output(row, body, argv, index, shell_recheck=False):
    ms = row["elapsed_ms"]
    if re.search(r"didn.t exec|exec /bin/true failed|Bad wait status|failed at iteration|"
                 r"cannot |not found|denied|applet not found|sync error|fstime: |U0-EXEC|"
                 r"no space left|too many open files|can.t (open|create|fork)|wrong answer|"
                 r"resource temporarily unavailable|cannot allocate memory", body, re.I):
        return "workload-error"
    metrics = row["count"]
    times = row["time"]
    if index == 2:
        passes = re.findall(r"^Use (\d+)  passes \(x 100\)$", body, re.M)
        sections = re.findall(r"^N([1-8]) ", body, re.M)
        count = re.fullmatch(r"COUNT\|(\d+\.\d+)\|0\|MWIPS", metrics[0]) if len(metrics)==1 else None
        tm = re.fullmatch(r"TIME\|(\d+\.\d+)", times[0]) if len(times)==1 else None
        if (not count or not tm or not passes or int(passes[0]) <= 0 or float(count[1]) <= 0 or
                not 0 < float(tm[1])*1000 <= ms+1 or sections != list("12345678")):
            return "invalid-whetstone"
        return "verified"
    if 8 <= index <= 16:
        ops = {"-w":["WRITE"], "-r":["WRITE", "READ"], "-c":["WRITE", "READ", "COPY"]}[argv[1]]
        events = re.findall(r"^(?:(?:WRITE|READ|COPY) COUNT\|[^\n]*|TIME\|[^\n]*)$", body, re.M)
        if len(events)!=2*len(ops) or len(metrics)!=len(ops) or len(times)!=len(ops):
            return "missing-file-metric"
        for i, op in enumerate(ops):
            cnt = re.fullmatch(op + r" COUNT\|(\d+)\|0\|KBps", events[2*i])
            tm = re.fullmatch(r"TIME\|(\d+\.\d)", events[2*i+1])
            if not cnt or int(cnt[1])<=0 or not tm or float(tm[1]) < (19.9 if i==len(ops)-1 else 1.9):
                return "invalid-file-metric"
        row["data"] = re.findall(r"^FSTIME-IO .+$", body, re.M)
        if len(row["data"])!=1 or not row["data"][0].endswith(" status=0"):
            return "file-content-or-reclamation-unverified"
        return "verified"
    counts = [re.fullmatch(r"COUNT\|(\d+)\|1\|lps", m) for m in metrics]
    if len(counts)!=(2 if index==4 else 1) or not all(counts):
        return "invalid-count"
    values = [int(c[1]) for c in counts]
    # execl uses differences of integer time(NULL) values, the other integer
    # benchmarks arm a relative alarm. Their lower bounds differ by one second.
    minimum_ms = 9000 if index==7 else 20000 if 17<=index<=19 else 10000
    if ms < minimum_ms:
        return "early-exit"
    if index==4 and abs(values[0]-values[1])>1:
        return "pipe-counters-disagree"
    if shell_recheck:
        cleanup = re.findall(r"^UB-SHELL-CLEANUP residue=(\d+)$", body, re.M)
        row["shell_file_bytes_observed"] = False
        row["shell_residue"] = int(cleanup[0]) if len(cleanup)==1 else None
        if row["shell_residue"] != 0 or row["cwd"] != "/ub-shell/work":
            return "shell-cleanup-or-workdir-error"
        return "count-and-cleanup-ok" if values[0] else "no-complete-iteration"
    if 17<=index<=19:
        obs = re.findall(r"^UB-SHELL verified=(\d+) partial=(\d+) incorrect=(\d+) residue=(\d+)$", body, re.M)
        if len(obs)!=1:
            return "shell-files-unobserved"
        good,partial,bad,residual=map(int,obs[0])
        row["shell_workers"] = dict(completed_seen=good, partially_seen=partial, incorrect=bad, residue=residual,
                                    required_completed=values[0]*int(argv[3]))
        if bad or partial or residual or good < values[0]*int(argv[3]):
            return "shell-work-incomplete"
    if min(values)==0:
        return "no-complete-iteration"
    return "verified"


def parse(data, inv, out, shell_recheck=False):
    rows, expected = [], []
    for libc, inventory in inv.items():
        for index, argv in enumerate(commands(inventory), 1):
            if shell_recheck and index not in (17,18,19):
                continue
            key = f"/{libc} item={index}"
            expected.append(key)
            row = dict(libc=libc, item=index, argv=argv, status="not-run")
            rows.append(row)
            match = re.search(r"^UB-BEGIN " + re.escape(key) + r" cwd=(\S+) argv=([^\n]+)\n", data, re.M)
            if not match:
                continue
            tail = re.split(r"^UB-BEGIN ", data[match.end():], maxsplit=1, flags=re.M)[0]
            end = re.search(r"^UB-END " + re.escape(key) +
                r" observe_error=([01]) drain_ms=(\d+) pid=(\d+) waited=(-?\d+) raw=(-?\d+) elapsed_ms=(\d+) timeout=([01]) closed=([01])$",
                tail, re.M)
            body = tail[:end.start()] if end else tail
            (out / libc / f"{index:02}-{argv[0][2:]}.log").write_text(match[0] + (tail[:end.end()]+"\n" if end else tail))
            row.update(cwd=match[1], count=re.findall(r"^(?:[A-Z]+ )?COUNT\|[^\n]*$", body, re.M),
                       time=re.findall(r"^TIME\|[^\n]*$", body, re.M))
            if not end:
                row["status"] = "missing-wait"
                continue
            observer,drain,pid,waited,raw,ms,timeout,closed=map(int,end.groups())
            row.update(pid=pid, waited=waited, raw_wait=raw, elapsed_ms=ms, drain_ms=drain,
                       closed=bool(closed), timed_out=bool(timeout), observe_error=bool(observer))
            if match[2].split()!=argv:
                row["status"]="wrong-argv"
            elif timeout or waited!=pid or not closed:
                row["status"]="timeout" if timeout else "lifetime-error"
            elif raw:
                row["status"]="child-failed"
            else:
                row["status"]=check_output(row,body,argv,index,shell_recheck)
                if observer and row["status"] in ("verified","count-and-cleanup-ok"):
                    row["status"]="observer-error"
    observed = re.findall(r"^UB-BEGIN (/\S+ item=\d+) ", data, re.M)
    errors=[]
    if observed!=expected:
        errors.append("UnixBench invocation order or coverage differs")
    required = "count-and-cleanup-ok" if shell_recheck else "verified"
    if any(row["status"]!=required for row in rows):
        errors.append("shell recheck has missing or invalid iterations" if shell_recheck else
                      "full UnixBench has failed or unverified workloads")
    for libc in inv:
        release = f"UB-SHELL-RELEASE /{libc}\n" if shell_recheck else f"FSTIME-P3 released cwd=/{libc}\n"
        if data.count(release)!=1:
            errors.append(f"missing workload filesystem cleanup for {libc}")
    return rows, errors
