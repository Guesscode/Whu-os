#!/usr/bin/env python3
"""Dual-profile guest tests. Uses canonical make paths and snapshot disks."""
import argparse, json, os, re, selectors, subprocess, time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def expected_linux_faults(profile, body):
    """Match each test-reaped SIGSEGV to the corresponding kernel trap."""
    body = body.replace(b'\r\n', b'\n')
    reported = re.findall(rb'^EXPECTED-USER-FAULT ([0-9]+) (r|w) ([0-9a-f]+)$', body, re.M)
    expected = {(int(pid), int(address, 16)): access for pid, access, address in reported}
    if len(expected) != len(reported) or len(reported) != body.count(b'EXPECTED-USER-FAULT '):
        return False
    if profile == 'riscv-qemu':
        traps = re.findall(
            rb'^usertrap\(\): unexpected scause 0x([0-9a-f]+) pid=([0-9]+)\n'
            rb' +sepc=0x[0-9a-f]+ stval=0x([0-9a-f]+)$', body, re.M)
        allowed = {b'r': {b'd'}, b'w': {b'f'}}
    else:
        traps = [
            (cause, pid, address) for cause, address, pid in re.findall(
                rb'^usertrap: ecode=([0-9]+) era=[0-9a-f]+ badv=([0-9a-f]+) '
                rb'pid=([0-9]+) instruction=[0-9a-f]+$', body, re.M)
        ]
        # A page privilege violation can be reported for either data access.
        allowed = {b'r': {b'1', b'5', b'7'}, b'w': {b'2', b'4', b'7'}}
    if len(traps) != len(expected) or len(traps) != len(re.findall(rb'usertrap(?:\(\))?:', body)):
        return False
    for cause, pid, address in traps:
        access = expected.pop((int(pid), int(address, 16)), None)
        if access is None or cause not in allowed[access]:
            return False
    return True


class Guest:
    def __init__(self, command, log):
        self.p = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, bufsize=0)
        self.sel = selectors.DefaultSelector()
        self.sel.register(self.p.stdout, selectors.EVENT_READ)
        self.data = bytearray(); self.cursor = 0
        self.log = Path(log).open('wb')
    def expect(self, token, timeout=35, allow_failure=False):
        end = time.monotonic()+timeout
        while True:
            if not allow_failure and (b'panic:' in self.data or b'BOOT-FAIL:' in self.data):
                raise RuntimeError(self.data[-1500:].decode(errors='replace'))
            pos = self.data.find(token, self.cursor)
            if pos >= 0:
                self.cursor = pos+len(token); return
            if time.monotonic() >= end:
                raise RuntimeError(f'timeout {token!r}: {self.data[-1000:]!r}')
            for key, _ in self.sel.select(.1):
                b = os.read(key.fd, 65536)
                if not b: raise RuntimeError(f'QEMU exited {self.p.poll()}: {self.data[-1000:]!r}')
                self.data.extend(b); self.log.write(b); self.log.flush()
    def send(self, command):
        self.p.stdin.write(command.encode()+b'\n'); self.p.stdin.flush()
    def close(self):
        if self.p.poll() is None: self.p.terminate()
        try: self.p.wait(timeout=2)
        except subprocess.TimeoutExpired: self.p.kill(); self.p.wait()
        self.sel.close(); self.p.stdin.close(); self.p.stdout.close(); self.log.close()

def command(profile, cpus, args='', disk=None, sstc=True, memory=None):
    manifest=ROOT/'build'/profile/'run.conf'
    if not manifest.exists():raise RuntimeError('run make build for this profile first')
    config=dict(x.split('=',1) for x in manifest.read_text().splitlines())
    rv = profile == 'riscv-qemu'
    qemu = os.environ.get('QEMU_RISCV' if rv else 'QEMU_LOONGARCH',
                          'qemu-system-riscv64' if rv else 'qemu-system-loongarch64')
    c = [qemu,'-machine','virt','-kernel',config['KERNEL'],'-m',memory or ('128M' if rv else '256M'),
         '-smp',str(cpus),'-nographic','-net','none','-snapshot',
         '-drive',f"file={config['FS_IMAGE']},if=none,format=raw,id=x0"]
    if rv:
        c += ['-bios','default','-cpu','rv64' if sstc else 'rv64,sstc=false',
              '-global','virtio-mmio.force-legacy=false',
              '-device','virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0']
    else: c += ['-device','virtio-blk-pci,drive=x0,romfile=']
    if disk:
        c += ['-drive',f'file={disk},if=none,format=raw,readonly=on,id=x1','-device',
              'virtio-blk-device,drive=x1,bus=virtio-mmio-bus.1' if rv else 'virtio-blk-pci,drive=x1,romfile=']
    if args: c += ['-append',args]
    return c

def main():
    p=argparse.ArgumentParser(); p.add_argument('--profile',default='riscv-qemu')
    p.add_argument('--cpus',type=int,default=3);p.add_argument('--no-sstc',action='store_true')
    p.add_argument('--bootargs',default='');p.add_argument('--logs',required=True)
    p.add_argument('--commands',default='abi_test,linux_p0,linux_static,linux_dyn,usertests -q')
    p.add_argument('--disk');p.add_argument('--memory');a=p.parse_args();os.chdir(ROOT)
    out=Path(a.logs);out.mkdir(parents=True,exist_ok=True)
    cmd=command(a.profile,a.cpus,a.bootargs,a.disk,not a.no_sstc,a.memory)
    (out/'command.json').write_text(json.dumps(cmd,indent=2)+'\n')
    g=Guest(cmd,out/'guest.log');results=[]
    try:
        g.expect(b'$ ')
        online=int(re.search(rb'BOOT: online=0x([0-9a-f]+)',g.data)[1],16)
        if online != (1<<a.cpus)-1: raise RuntimeError('online mask mismatch')
        primary=int(re.search(rb'boot-hwid=(\d+)',g.data)[1])
        cpus=[(int(i),int(h)) for i,h in re.findall(rb'cpu (\d+) hwid=(\d+) online',g.data)]
        if sorted(cpus)!=[(i,i) for i in range(a.cpus)]:raise RuntimeError('CPU IDs are not hardware IDs')
        if not 0<=primary<a.cpus:raise RuntimeError('invalid primary CPU')
        if not re.search(rb'cpu '+str(primary).encode()+rb' hwid='+str(primary).encode()+rb' online timer=',g.data):
            raise RuntimeError('timer owner is not primary CPU')
        if 'boot.selftest=services' in a.bootargs and b'BOOT-SELFTEST: resources/DTB/IPI/fence PASS' not in g.data:
            raise RuntimeError('service selftest did not finish')
        results.append({'test':'boot','status':'passed','mask':online,'boot_hwid':primary})
        for c in filter(None,a.commands.split(',')):
            start=len(g.data)
            g.send(c)
            if c.startswith('linux_run '):
                path=c.split()[1]
                g.expect(f'linux-run: {path} exit='.encode(),300)
                g.expect(b'\n',5)
                body=bytes(g.data[start:])
                match=re.search(rb'linux-run: '+re.escape(path.encode())+rb' exit=(-?\d+)',body)
                if not match: raise RuntimeError(f'{c}: missing child exit record')
                code=int(match[1])
                if code != 0: raise RuntimeError(f'{c}: child exited {code}')
                trap = re.search(rb'usertrap(?:\(\))?:',body)
                known_faults = path in ('/linux_rlimittest', '/linux_cowtest')
                if c == 'linux_run /linux_threadtest clone':
                    known_faults = True
                    if body.count(b'EXPECTED-USER-FAULT ') != 1:
                        raise RuntimeError(f'{c}: expected one invalid stack fault')
                unexpected = (not expected_linux_faults(a.profile, body) if known_faults else trap)
                if unexpected or re.search(rb'panic:|BOOT-FAIL:',body):
                    tail=body[-12000:].decode(errors='replace')
                    raise RuntimeError(f'{c}: guest fault in child output:\n{tail}')
            elif c == 'usertests -q': g.expect(b'ALL TESTS PASSED',240)
            elif c == 'linux_vm': g.expect(b'linux_vm: PASS',240)
            else: g.expect((c.split()[0]+': PASS').encode(),60)
            g.expect(b'$ ')
            results.append({'test':c,'status':'passed'});print(c+': passed',flush=True)
    except Exception as e:
        results.append({'test':'guest','status':'failed','error':str(e)});print(str(e),flush=True)
    finally:
        g.close();(out/'results.json').write_text(json.dumps(results,indent=2)+'\n')
    return 1 if any(r['status']=='failed' for r in results) else 0
if __name__=='__main__': raise SystemExit(main())
