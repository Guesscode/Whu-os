#!/usr/bin/env python3
"""Synthetic bounds/topology/resource fixtures, portable ASan/UBSan parser."""
import json, os, struct, subprocess, tempfile
from pathlib import Path
ROOT=Path(__file__).resolve().parents[2]
I=lambda *v: struct.pack('>'+'I'*len(v),*v)
Q=lambda *v: struct.pack('>'+'Q'*len(v),*v)
def z(s): return s.encode()+b'\0'
def align(b): return b+b'\0'*((-len(b))%4)
def node(name, props=(), children=()):return (name,list(props),list(children))
def fixture(tree,reserves=()):
    strings=bytearray();offset={}
    def emit(n):
        name,props,children=n;b=I(1)+align(z(name))
        for key,value in props:
            if key not in offset:offset[key]=len(strings);strings.extend(z(key))
            b+=I(3,len(value),offset[key])+align(value)
        return b+b''.join(emit(c) for c in children)+I(2)
    st=emit(tree)+I(9);rs=b''.join(Q(a,n) for a,n in reserves)+Q(0,0)
    so=40+len(rs);ss=so+len(st);total=ss+len(strings)
    return I(0xd00dfeed,total,so,ss,40,17,16,0,len(strings),len(st))+rs+st+strings

def root(cpus=(0,7),extra=(),memory=None):
    return node('',[('#address-cells',I(2)),('#size-cells',I(2))],[
      node('cpus',[('#address-cells',I(1)),('#size-cells',I(0)),('timebase-frequency',I(10000000))],
           [node('cpu@'+str(c),[('reg',I(c))]) for c in cpus]),
      node('memory@80000000',[('device_type',z('memory')),('reg',memory or Q(0x80000000,0x8000000))]),*extra])

def main():
    os.chdir(ROOT);out=Path('logs/run/implementation/fdt-tests');out.mkdir(parents=True,exist_ok=True)
    compiler=os.environ.get('HOST_CC','gcc')
    subprocess.run([compiler,'-std=gnu11','-Wall','-Wextra','-Werror','-fno-builtin','-g',
      '-fsanitize=address,undefined','-fno-pie','-no-pie','-I.','scripts/boot/fdt-probe.c',
      'kernel/boot/fdt.c','-o',str(out/'probe')],check=True)
    tests=[]
    def add(name,b,error=0,contains=None,seed=None): tests.append((name,b,error,contains,seed))
    valid=fixture(root());add('sparse-hardware-ids',valid,contains='cpu=7')
    add('two-ram-regions',fixture(root(memory=Q(0x80000000,0x1000000,0x90000000,0x2000000))),contains='ram=90000000..92000000')
    add('reserved-map',fixture(root(),[(0x80100000,8192)]),contains='usable=80100000:0')
    add('reserved-memory',fixture(root(extra=[node('reserved-memory',[('#address-cells',I(2)),('#size-cells',I(2)),('ranges',b'')],[node('fw',[('reg',Q(0x80200000,4096))])])])))
    r=root();r[2][0][2][1][1].append(('status',z('disabled')))
    add('disabled-cpu',fixture(r),contains='cpus=1')
    add('duplicate-cpu',fixture(root((1,1))),6)
    add('cpu-capacity',fixture(root(tuple(range(65)))),4)
    add('range-overflow',fixture(root(memory=Q(0xfffffffffffff000,0x2000))),5)
    add('zero-range',fixture(root(memory=Q(0x80000000,0))),5)
    add('reserve-overflow',fixture(root(),[(0xfffffffffffff000,8192)]),5)
    add('missing-cpu',fixture(root(())),7)
    add('initrd-outside-ram',fixture(root(extra=[node('chosen',[('linux,initrd-start',Q(0x90000000)),('linux,initrd-end',Q(0x90001000))])])),5)
    add('initrd-valid',fixture(root(extra=[node('chosen',[('linux,initrd-start',Q(0x81000000)),('linux,initrd-end',Q(0x81001000))])])) )
    uart=lambda n,base:node(n,[('compatible',z('ns16550a')),('reg',Q(base,256)),('interrupts',I(10))])
    add('stdout-alias-order-independent',fixture(root(extra=[uart('uart@1000',0x1000),uart('uart@2000',0x2000),node('chosen',[('stdout-path',z('serial1:115200n8'))]),node('aliases',[('serial1',z('/uart@2000'))])])),contains='uart=2000')
    add('stdout-path',fixture(root(extra=[node('chosen',[('stdout-path',z('/uart@2000'))]),uart('uart@2000',0x2000)])),contains='uart=2000')
    add('stdout-missing',fixture(root(extra=[node('chosen',[('stdout-path',z('missing'))])])),7)
    add('duplicate-reg',fixture(root(extra=[node('memory@90000000',[('reg',Q(0x90000000,4096)),('reg',Q(0x90000000,4096))])])),3)
    add('truncated-header',valid[:20],1)
    b=bytearray(valid);b[4:8]=I(len(b)+1);add('oversize',bytes(b),1)
    b=bytearray(valid);b[12:16]=b[8:12];add('overlap-blocks',bytes(b),1)
    b=bytearray(valid);so=struct.unpack_from('>I',b,8)[0];b[so:so+4]=I(99);add('invalid-token',bytes(b),2)
    b=bytearray(valid);b[-1]=255;add('unterminated-property-name',bytes(b),3)
    r=root();r[1].append(('#address-cells',I(2)));add('duplicate-cells',fixture(r),3)
    deep=node('leaf')
    for i in range(33):deep=node('n'+str(i),children=[deep])
    add('depth-limit',fixture(root(extra=[deep])),2)
    add('node-name-limit',fixture(root(extra=[node('x'*256)])),2)
    seed=bytes(range(32))
    seeded=fixture(root(extra=[node('chosen',[('rng-seed',seed)])]))
    add('rng-seed-missing',valid,seed=b'')
    add('rng-seed-chosen-empty',fixture(root(extra=[node('chosen')])),seed=b'')
    add('rng-seed-valid',seeded,seed=seed)
    add('rng-seed-zero-bytes',fixture(root(extra=[node('chosen',[('rng-seed',bytes(32))])])),seed=bytes(32))
    for size in (0,31,33):
        add('rng-seed-length-'+str(size),fixture(root(extra=[node('chosen',[('rng-seed',bytes(size))])])),3)
    b=bytearray(seeded);prop=b.index(I(3,32));b[prop+4:prop+8]=I(len(b))
    add('rng-seed-outside-structure',bytes(b),3)
    add('rng-seed-duplicate-property',fixture(root(extra=[node('chosen',[('rng-seed',seed),('rng-seed',seed)])])),3)
    add('rng-seed-duplicate-chosen',fixture(root(extra=[node('chosen',[('rng-seed',seed)]),node('chosen',[('rng-seed',seed)])])),3)
    ignored=[node('chosen',children=[node('nested',[('rng-seed',b'x'),('rng-seed',b'y')])]),
             node('other',[('rng-seed',b'x'),('rng-seed',b'y')],
                  [node('chosen',[('rng-seed',seed)])])]
    add('rng-seed-nested-and-other-ignored',fixture(root(extra=ignored)),seed=b'')
    add('rng-seed-chosen-after-ignored',fixture(root(extra=ignored+[node('chosen',[('rng-seed',bytes(reversed(seed)))])])),seed=bytes(reversed(seed)))
    result=[]
    for name,b,error,contains,seed in tests:
        path=out/(name+'.dtb');path.write_bytes(b)
        r=subprocess.run([str(out/'probe'),str(path),'0x80100000','0x80000001','0x90000000'],capture_output=True,text=True)
        ok=f'result={error} ' in r.stdout and r.returncode==bool(error) and (not contains or contains in r.stdout)
        if seed is not None:
            offsets=[line.removeprefix('rng-seed-offset=') for line in r.stdout.splitlines()
                     if line.startswith('rng-seed-offset=')]
            offset=int(offsets[0]) if len(offsets)==1 and offsets[0].isdigit() else -1
            if seed:
                so,ss=struct.unpack_from('>II',b,8)
                ok=ok and so<=offset and offset+len(seed)<=ss and b[offset:offset+len(seed)]==seed
            else:ok=ok and offset==0
        result.append(dict(test=name,status='passed' if ok else 'failed',output=r.stdout,stderr=r.stderr))
        print(name+': '+result[-1]['status'],flush=True)
    (out/'results.json').write_text(json.dumps(result,indent=2)+'\n')
    return int(any(r['status']=='failed' for r in result))
if __name__=='__main__':raise SystemExit(main())
