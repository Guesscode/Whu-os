#!/usr/bin/env python3
"""Isolated profile build, no-op rebuild, config switching and artifact checks."""
import concurrent.futures, hashlib, json, os, subprocess
from pathlib import Path
ROOT=Path(__file__).resolve().parents[2];os.chdir(ROOT)
out=ROOT/'logs/run/implementation/build-check';out.mkdir(parents=True,exist_ok=True)
profiles=('riscv-qemu','loongarch-qemu');results=[]
def options(profile):
    o=['make','-s','-j4',f'PROFILE={profile}']
    prefix=os.getenv('RISCV_TOOLPREFIX' if profile=='riscv-qemu' else 'LOONGARCH_TOOLPREFIX')
    if prefix:o.append('TOOLPREFIX='+prefix)
    if profile=='riscv-qemu' and os.getenv('RISCV_DYN_LD'):o.append('DYN_LD='+os.environ['RISCV_DYN_LD'])
    return o

def build(profile,extra=(),target='build',name='build'):
    with (out/f'{profile}-{name}.log').open('wb') as f:
        subprocess.run(options(profile)+list(extra)+[target],stdout=f,stderr=subprocess.STDOUT,check=True)
def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()
def mtimes(profile):return {str(p):p.stat().st_mtime_ns for p in (ROOT/'build'/profile).rglob('*') if p.is_file() and p.suffix in ('.o','.elf','.img')}
with concurrent.futures.ThreadPoolExecutor(2) as ex:list(ex.map(build,profiles))
for profile in profiles:
    targets=subprocess.check_output(options(profile)+['print-targets'],text=True).splitlines()
    assert all(Path(t).is_file() for t in targets)
    config=dict(line.split('=',1) for line in (ROOT/'build'/profile/'run.conf').read_text().splitlines())
    native=Path(config['NATIVE_FS_IMAGE']);aux=Path(config['FS_IMAGE'])
    from importlib.util import spec_from_file_location,module_from_spec
    spec=spec_from_file_location('mkaux',ROOT/'scripts/mkaux.py');module=module_from_spec(spec);spec.loader.exec_module(module)
    layout=module.inspect(aux)
    with aux.open('rb') as disk:
        disk.seek(layout['partitions'][0]['start_lba']*512)
        assert hashlib.sha256(disk.read(2000*1024)).hexdigest()==digest(native)
    before=mtimes(profile);build(profile,name='incremental');assert before==mtimes(profile)
    results.append(dict(test=profile+' complete/incremental',status='passed',targets=len(targets)))
profile=profiles[0];kernel=ROOT/'build'/profile/'kernel.elf';before=digest(kernel)
manifest=(ROOT/'build'/profile/'run.conf').read_bytes()
build(profile,['PERF_DIAG=1'],target=str(kernel.relative_to(ROOT)),name='diagnostic')
assert digest(kernel)!=before
build(profile,target=str(kernel.relative_to(ROOT)),name='restore')
assert digest(kernel)==before
assert (ROOT/'build'/profile/'run.conf').read_bytes()==manifest
results.append(dict(test='diagnostic config roundtrip',status='passed'))
(out/'results.json').write_text(json.dumps(results,indent=2)+'\n');print(json.dumps(results,indent=2))
