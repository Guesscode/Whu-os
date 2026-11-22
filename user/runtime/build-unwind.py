#!/usr/bin/env python3
"""Build the vendored GNU C unwinder offline for the original glibc ABI.

This builds actual DWARF2/FDE/forced-unwind and C-personality code. Arithmetic
libgcc helpers are outside this resource's contract. Source and license hashes
are checked before building; installed libgcc binaries are never linked/copied.
The output directory is a generated build/cache directory, not a source tree.
"""
from pathlib import Path, PurePosixPath
import argparse
import fcntl
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parent
UPSTREAM_COMMIT = 'c891d8dc23e1a46ad9f3e757d09e57b500d40044'
PROFILES = {
    'riscv-qemu': ('riscv64-linux-gnu-', ['-march=rv64gc', '-mabi=lp64d']),
    'loongarch-qemu': ('loongarch64-linux-gnu-', ['-mabi=lp64d', '-mfpu=64']),
}
SOURCES = ['unwind-dw2.c', 'unwind-dw2-fde-dip.c', 'unwind-c.c']
BUILD_ENV = dict(os.environ, LC_ALL='C', LANG='C', SOURCE_DATE_EPOCH='0')


def sha(path):
    digest = hashlib.sha256()
    with Path(path).open('rb') as stream:
        for block in iter(lambda: stream.read(256 * 1024), b''):
            digest.update(block)
    return digest.hexdigest()


def stable_json(value):
    return json.dumps(value, sort_keys=True, separators=(',', ':')).encode()


def atomic_json(path, value):
    # Publish complete metadata only; success.json is always published last.
    fd, temporary = tempfile.mkstemp(prefix='record-', dir=path.parent)
    try:
        with os.fdopen(fd, 'w') as stream:
            stream.write(json.dumps(value, indent=2) + '\n')
        os.replace(temporary, path)
    finally:
        if os.path.exists(temporary):
            os.unlink(temporary)


def command_output(argv):
    result = subprocess.run(argv, env=BUILD_ENV, stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE)
    if result.returncode:
        raise RuntimeError('tool identity query failed: ' + repr(argv) + '\n' +
                           result.stderr.decode(errors='replace'))
    return result.stdout


def executable_path(command):
    path = shutil.which(command)
    if path is None:
        raise RuntimeError('missing runtime build tool: ' + command)
    return Path(path).resolve()


def tool_identity(profile):
    """Read-only identity query: no mkdir, compilation or generated files."""
    prefix, arch = PROFILES[profile]
    cc = prefix + 'gcc'
    tools = {}
    for name, command in [('cc', cc), ('ld', command_output(
            [cc, '-print-prog-name=ld']).decode().strip()),
            ('cc1', command_output([cc, '-print-prog-name=cc1']).decode().strip()),
            ('collect2', command_output([cc, '-print-prog-name=collect2']).decode().strip()),
            ('nm', prefix + 'nm'), ('readelf', prefix + 'readelf'),
            ('strip', prefix + 'strip'), ('awk', 'awk')]:
        path = executable_path(command)
        item = {'command': path.name, 'sha256': sha(path)}
        if name not in ('cc1', 'collect2', 'awk'):
            item['version'] = command_output([str(path), '--version']).decode().splitlines()[0]
        tools[name] = item
    identity = {'profile': profile, 'abi_flags': arch, 'tools': tools,
                'gcc_target': command_output([cc, '-dumpmachine']).decode().strip(),
                'gcc_version': command_output([cc, '-dumpfullversion']).decode().strip()}
    return identity, hashlib.sha256(stable_json(identity)).hexdigest()


def checked_sources(source_root):
    manifest_path = source_root / 'SOURCE.json'
    manifest = json.loads(manifest_path.read_text())
    if manifest['commit'] != UPSTREAM_COMMIT or len(manifest['files']) != 30:
        raise RuntimeError('unexpected vendored unwinder source manifest')
    src = source_root / 'source'
    for name, info in manifest['files'].items():
        relative = PurePosixPath(name)
        path = src / relative
        if relative.is_absolute() or '..' in relative.parts or src not in path.resolve().parents:
            raise RuntimeError('invalid source manifest path: ' + name)
        if not path.is_file() or sha(path) != info['sha256'] or path.stat().st_size != info['bytes']:
            raise RuntimeError('vendored GCC source hash mismatch: ' + name)
    return src, manifest, sha(manifest_path)


def canonical_version_map(raw):
    """Retain upstream symbol/version assignments with deterministic ordering."""
    text = raw.decode('ascii')
    blocks = {}
    pattern = re.compile(r'([A-Za-z0-9_.]+)\s*\{(.*?)\}\s*([A-Za-z0-9_.]+)?\s*;', re.S)
    matches = list(pattern.finditer(text))
    if not matches or pattern.sub('', text).strip():
        raise RuntimeError('unrecognized upstream version-map output')
    for match in matches:
        version, body, parent = match.groups()
        if version in blocks or 'global:' not in body:
            raise RuntimeError('invalid upstream version block: ' + version)
        global_part = body.split('global:', 1)[1].split('local:', 1)[0]
        symbols = [line.strip() for line in global_part.split(';') if line.strip()]
        if any(not re.fullmatch(r'[A-Za-z0-9_]+', symbol) for symbol in symbols):
            raise RuntimeError('invalid upstream export symbol')
        local = body.split('local:', 1)[1].strip() if 'local:' in body else None
        if local is not None and local != '*;':
            raise RuntimeError('unrecognized upstream local export mask')
        blocks[version] = {'parent': parent, 'symbols': sorted(set(symbols)), 'local': local}
    done, visiting, output = set(), set(), []
    def emit(version):
        if version in done:
            return
        if version in visiting or version not in blocks:
            raise RuntimeError('invalid version inheritance graph')
        visiting.add(version)
        block = blocks[version]
        if block['parent']:
            emit(block['parent'])
        output.extend([version + ' {', '  global:'])
        output.extend('    ' + symbol + ';' for symbol in block['symbols'])
        if block['local']:
            output.extend(['  local:', '    *;'])
        output.append('} ' + block['parent'] + ';' if block['parent'] else '};')
        visiting.remove(version)
        done.add(version)
    for version in sorted(blocks):
        emit(version)
    return ('\n'.join(output) + '\n').encode(), blocks


def round_page(n):return (n+4095)&~4095

def elf_layout(data,expected_machine):
 # Read the actual ELF64 little-endian layout. Padding never changes a header,
 # section, LOAD byte, ALLOC byte or CFI byte; it only extends physical EOF.
 eh=struct.Struct('<16sHHIQQQIHHHHHH');ph=struct.Struct('<IIQQQQQQ');sh=struct.Struct('<IIQQQQIIQQ')
 assert len(data)>=eh.size
 ident,kind,machine,version,entry,phoff,shoff,flags,ehsize,phsize,phnum,shsize,shnum,shstr=eh.unpack_from(data)
 assert ident[:7]==b'\x7fELF\x02\x01\x01' and kind==3 and machine==expected_machine and version==1
 assert ehsize==64 and phsize==56 and 0<phnum<64 and phoff+phsize*phnum<=len(data)
 assert (flags&6)==4 if machine==243 else (flags&7)==3
 loads=[]
 for i in range(phnum):
  t,f,o,v,p,fs,ms,align=ph.unpack_from(data,phoff+i*phsize)
  if t!=1:continue
  assert fs<=ms and o<=len(data) and fs<=len(data)-o and v+ms<1<<64
  assert align and not (align&(align-1)) and align<=4096
  assert (v-o)%4096==0
  loads.append({'index':i,'flags':f,'offset':o,'vaddr':v,'filesz':fs,'memsz':ms,'align':align})
 assert loads
 loads.sort(key=lambda x:x['vaddr']);first=loads[0]
 low=first['vaddr']&~4095;high=round_page(max(x['vaddr']+x['memsz'] for x in loads));span=high-low
 # dl_map_segments reserves this span from the first mapping's file offset.
 # Current builds use first_map_offset=0; the formula also handles nonzero it.
 first_map_offset=first['offset']&~4095;required=first_map_offset+span
 assert 0<span<=32*1024*1024 and required<=32*1024*1024
 assert shsize==64 and 0<shnum<65536 and shstr<shnum and shoff+shsize*shnum<=len(data)
 sections=[sh.unpack_from(data,shoff+i*shsize) for i in range(shnum)]
 names=sections[shstr];assert names[4]+names[5]<=len(data);strings=data[names[4]:names[4]+names[5]]
 allocated=[];cfi={}
 for i,section in enumerate(sections):
  name,t,f,v,o,n,link,info,align,entsize=section
  assert name<len(strings);end=strings.find(b'\0',name);assert end>=name
  label=strings[name:end].decode('ascii','strict')
  if t!=8:assert o+n<=len(data)
  digest=hashlib.sha256(data[o:o+n]).hexdigest() if t!=8 else None
  if f&2:allocated.append({'index':i,'name':label,'type':t,'flags':f,'addr':v,'offset':o,'size':n,'sha256':digest})
  if label in ('.eh_frame','.eh_frame_hdr','.gcc_except_table'):cfi[label]={'offset':o,'bytes':n,'sha256':digest}
 assert '.eh_frame' in cfi and '.eh_frame_hdr' in cfi
 return {'machine':machine,'flags':flags,'first_load_page':low,'last_load_memory_page':high,'load_memory_span':span,'first_map_offset':first_map_offset,'native_required_rounded_file_bytes':required,'program_headers_sha256':hashlib.sha256(data[phoff:phoff+phsize*phnum]).hexdigest(),'load_program_headers':loads,'allocated_sections':allocated,'cfi_sections':cfi}

def package_native_eof(lib,expected_machine):
 before=lib.read_bytes();layout=elf_layout(before,expected_machine)
 required=layout['native_required_rounded_file_bytes']
 padding=required-len(before) if round_page(len(before))<required else 0
 assert padding>=0
 after=before+b'\0'*padding
 assert after[:len(before)]==before and not any(after[len(before):])
 assert round_page(len(after))>=required
 assert elf_layout(after,expected_machine)==layout
 if padding:lib.write_bytes(after)
 return {'purpose':'native mmap initial LOAD reservation EOF contract; no ELF or CFI changes','before_bytes':len(before),'before_sha256':hashlib.sha256(before).hexdigest(),'before_rounded_bytes':round_page(len(before)),'padding_zero_bytes':padding,'after_bytes':len(after),'after_sha256':hashlib.sha256(after).hexdigest(),'unchanged_original_prefix':True,'layout':layout}


def target_define(header, name):
    """Copy a complete upstream macro, including continuation lines."""
    lines = iter(header.splitlines(keepends=True))
    definitions = set()
    for line in lines:
        if re.match(r'^#define ' + re.escape(name) + r'(?:\s|\()', line):
            while line.rstrip('\n').endswith('\\'):
                line += next(lines)
            definitions.add(line)
    if len(definitions) != 1:
        raise RuntimeError('missing or conflicting target definition: ' + name)
    return definitions.pop()


def write_column_headers(src, gen, target, predefines):
    macros = dict(re.findall(r'^#define (\w+) (\d+)$', predefines, re.M))
    frames = int(macros['__LIBGCC_DWARF_FRAME_REGISTERS__'])
    return_column = int(macros['__LIBGCC_DWARF_ALT_FRAME_RETURN_COLUMN__'])
    stack_column = int(macros['__LIBGCC_STACK_POINTER_REGNUM__'])
    header = 'gcc/defaults.h'
    names = ['DWARF_REG_TO_UNWIND_COLUMN']
    hook = ''
    if target == 'riscv':
        # GCC's scalar layout uses the default identity map. The newer layout
        # adds a column for the VLENB CSR and must use its matching value hook.
        if frames not in (66, 129) or (return_column, stack_column) != (64, 2):
            raise RuntimeError(f'unsupported RISC-V unwind layout: frame registers={frames}, '
                               f'alternate return column={return_column}, stack column={stack_column}')
        if frames == 129:
            header = 'gcc/config/riscv/riscv.h'
            names = ['FIRST_PSEUDO_REGISTER', 'RISCV_DWARF_VLENB',
                     'DWARF_FRAME_REGISTERS', 'DWARF_REG_TO_UNWIND_COLUMN']
            hook = 'config/riscv/value-unwind.h'

    upstream = (src / header).read_text()
    tm = ''.join(target_define(upstream, name) for name in names)
    if hook:
        tm += ('#if DWARF_FRAME_REGISTERS != __LIBGCC_DWARF_FRAME_REGISTERS__\n'
               '#error "compiler and vendored RISC-V unwind layouts differ"\n#endif\n')
    (gen / 'tm.h').write_text(tm)
    (gen / 'libgcc_tm.h').write_text(f'#include "{hook}"\n' if hook else '')
    return {'frame_registers': frames, 'alternate_return_column': return_column,
            'stack_column': stack_column, 'column_header': header, 'value_hook': hook or None}


def compile_resource(source_root, profile, out, record):
 src=source_root/'source'
 prefix,arch=PROFILES[profile];cc=prefix+'gcc';gen=out/'generated';gen.mkdir()
 def save():(out/'build-record.json').write_text(json.dumps(record,indent=2)+'\n')
 def run(label,argv,data=None):
  record['commands'].append({'label':label,'argv':argv});save()
  r=subprocess.run(argv,input=data,cwd=out,env=BUILD_ENV,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
  (out/(label+'.stdout')).write_bytes(r.stdout);(out/(label+'.stderr')).write_bytes(r.stderr)
  if r.returncode:raise RuntimeError(label+' exit '+str(r.returncode)+'; see '+str(out/(label+'.stderr')))
  return r.stdout
 try:
  record['compiler_version']=run('compiler-version',[cc,'--version']).decode().splitlines()[0]
  defs=run('target-predefines',[cc,*arch,'-fbuilding-libgcc','-DIN_LIBGCC2','-dM','-E','-x','c','-'],b'').decode()
  for name in ['__LIBGCC_DWARF_ALT_FRAME_RETURN_COLUMN__','__LIBGCC_STACK_POINTER_REGNUM__','__LIBGCC_DWARF_FRAME_REGISTERS__']:
   assert '#define '+name+' ' in defs,name
  record['target_predefines_sha256']=hashlib.sha256(defs.encode()).hexdigest()
  # These are compile/link probes only. They are never part of libgcc_s.so.1.
  mcontext_bytes=784 if profile=='riscv-qemu' else 272
  probe=b'''#define _GNU_SOURCE 1\n#include <stddef.h>\n#include <signal.h>\n#include <pthread.h>\n#include <link.h>\n#include <sys/ucontext.h>\n_Static_assert(sizeof(siginfo_t)==128, "Linux LP64 siginfo");\n_Static_assert(offsetof(ucontext_t,uc_mcontext)==176, "Linux LP64 ucontext mcontext offset");\n_Static_assert(sizeof(((ucontext_t *)0)->uc_mcontext)==MCONTEXT_BYTES, "Linux target mcontext size");\nextern void optional_symbol(void) __attribute__((weak));\n__thread int thread_word;\nint probe(void){ return optional_symbol!=0 ? thread_word : (int)sizeof(ucontext_t); }\n'''.replace(b'MCONTEXT_BYTES',str(mcontext_bytes).encode())
  run('platform-probe',[cc,*arch,'-fPIC','-fexceptions','-shared','-nostdlib','-Wl,--eh-frame-hdr','-Wl,-z,max-page-size=4096','-x','c','-','-o',str(out/'platform-probe.so')],probe)
  record['signal_header_abi_compile_checks']={'siginfo_bytes':128,'ucontext_mcontext_offset':176,'mcontext_bytes':mcontext_bytes,'status':'compile-time assertions passed; actual signal unwind still requires original-ELF runtime test'}
  # GCC's libgcc build defines USED_FOR_TARGET/IN_LIBGCC2 and -fbuilding-libgcc.
  # HAVE_LD_EH_FRAME_HDR/SUPPORTS_WEAK are established by the successful probe.
  # HAVE_GETIPINFO is true because the selected upstream unwind-dw2.c supplies it.
  common='''/* Standalone GCC libgcc target configuration; no runtime implementation. */
#ifndef WHU_LIBGCC_CONFIG_H
#define WHU_LIBGCC_CONFIG_H
#define USED_FOR_TARGET 1
#define SUPPORTS_WEAK 1
#define HAVE_LD_EH_FRAME_HDR 1
#define HAVE_GETIPINFO 1
#endif
'''
  # Older GCC emits this factor in .eh_frame but does not predefine it for
  # libgcc. Read the target compiler's own CIE before building the unwinder.
  if '#define __LIBGCC_DWARF_CIE_DATA_ALIGNMENT__ ' not in defs:
   cfi = run('probe-cfi', [prefix+'readelf', '--debug-dump=frames', str(out/'platform-probe.so')])
   factors = set(re.findall(rb'^\s*Data alignment factor:\s*(-?\d+)\s*$', cfi, re.M))
   if len(factors) != 1:
    raise RuntimeError('cannot determine a unique CIE data alignment factor from platform-probe.so')
   factor = int(factors.pop())
   record['probed_cie_data_alignment'] = factor
   common += f'#define __LIBGCC_DWARF_CIE_DATA_ALIGNMENT__ ({factor})\n'
  (gen/'config-common.h').write_text(common)
  (gen/'tconfig.h').write_text('#include "config-common.h"\n');(gen/'auto-target.h').write_text('#include "config-common.h"\n')
  target = 'riscv' if profile == 'riscv-qemu' else 'loongarch'
  record['unwind_columns'] = write_column_headers(src, gen, target, defs)
  (gen/'md-unwind-support.h').write_text('#include "config/'+target+'/linux-unwind.h"\n')
  (gen/'unwind.h').write_text('#include "unwind-generic.h"\n')
  (gen/'gthr-default.h').write_text('#include "gthr-posix.h"\n')
  record['configuration_sources']={'common':'probes + libgcc target compilation role + selected upstream _Unwind_GetIPInfo definition','tm.h and libgcc_tm.h':'see unwind_columns for compiler layout and selected upstream configuration','md-unwind-support.h':'unmodified target Linux sigframe support','gthr-default.h':'unmodified upstream POSIX mutex/once/thread implementation via actual libc'}
  path_flags=['-ffile-prefix-map='+str(source_root)+'=user/runtime/gcc-unwind', '-fmacro-prefix-map='+str(source_root)+'=user/runtime/gcc-unwind', '-ffile-prefix-map='+str(out)+'=build/runtime/gcc-unwind', '-fmacro-prefix-map='+str(out)+'=build/runtime/gcc-unwind']
  flags=[*arch,*path_flags,'-Os','-g0','-fPIC','-fexceptions','-fasynchronous-unwind-tables','-fno-stack-protector','-fbuilding-libgcc','-DIN_LIBGCC2','-DSHARED','-Wall','-Werror=implicit-function-declaration','-Werror=implicit-int','-I'+str(gen),'-I'+str(src/'libgcc'),'-I'+str(src/'gcc'),'-I'+str(src/'include')]
  objects=[]
  for name in SOURCES:
   obj=out/(Path(name).stem+'.o');run('compile-'+Path(name).stem,[cc,*flags,'-frandom-seed=gcc-unwind-'+profile+'-'+name,'-c',str(src/'libgcc'/name),'-o',str(obj)]);objects.append(obj)
  symbols=run('object-symbols',[prefix+'nm','-g','-p',*map(str,objects)])
  # Use GCC's original version-map generator and original export versions.
  raw_map=run('version-map',['awk','-f',str(src/'libgcc/mkmap-symver.awk')],symbols+b'\n%%\n'+(src/'libgcc/libgcc-std.ver.in').read_bytes())
  mapped,versions=canonical_version_map(raw_map)
  record['version_map']={'raw_sha256':hashlib.sha256(raw_map).hexdigest(),'canonical_sha256':hashlib.sha256(mapped).hexdigest(),'assignments':versions}
  (gen/'libgcc.map').write_bytes(mapped)
  lib=out/'libgcc_s.so.1'
  run('link',[cc,*arch,'-nostdlib','-shared','-Wl,--soname=libgcc_s.so.1','-Wl,--version-script='+str(gen/'libgcc.map'),'-Wl,--eh-frame-hdr','-Wl,--build-id=none','-Wl,-z,max-page-size=4096','-Wl,--no-undefined','-o',str(lib),*map(str,objects),'-lc'])
  record['unstripped_sha256']=sha(lib);run('strip',[prefix+'strip','--strip-unneeded',str(lib)])
  record['native_eof_packaging']=package_native_eof(lib,243 if profile=='riscv-qemu' else 258)
  save()
  for label,options in [('elf-header',['-h']),('dynamic',['-d']),('symbols',['-Ws']),('versions',['-V']),('program-headers',['-l'])]:run(label,[prefix+'readelf',*options,str(lib)])
  syms=(out/'symbols.stdout').read_text();expected=['_Unwind_Backtrace','_Unwind_ForcedUnwind','_Unwind_GetCFA','_Unwind_GetIP','_Unwind_Resume','__gcc_personality_v0']
  assert all(re.search(r'\b'+re.escape(x)+r'(?:@@|\s)',syms) for x in expected)
  dynamic=(out/'dynamic.stdout').read_text();assert 'libgcc_s.so.1' in dynamic
  assert 'libgcc_s.so.1' not in '\n'.join(x for x in dynamic.splitlines() if '(NEEDED)' in x)
  record.update(status='built',artifact={'filename':'libgcc_s.so.1','sha256':sha(lib),'bytes':lib.stat().st_size},exported_required_symbols=expected)
 except BaseException as error:
  record['status']='failed';record['error']=repr(error);raise
 finally:
  record['ended']=time.time();save()
 return record


def build_resource(source_root, profile, out):
    src, manifest, manifest_sha = checked_sources(source_root)
    if out == source_root or source_root in out.parents:
        raise RuntimeError('runtime output must not be inside vendored sources')
    identity, tool_id = tool_identity(profile)
    inputs = {'source_manifest_sha256': manifest_sha, 'builder_sha256': sha(__file__),
              'profile': profile, 'tool_id': tool_id}
    input_key = hashlib.sha256(stable_json(inputs)).hexdigest()
    out.mkdir(parents=True, exist_ok=True)
    with (out / 'build.lock').open('a+b') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        success = out / 'success.json'
        lib = out / 'libgcc_s.so.1'
        try:
            previous = json.loads(success.read_text())
            record_path = out / 'build-record.json'
            if (previous['input_key'] == input_key and lib.is_file() and
                    previous['artifact']['filename'] == lib.name and
                    previous['artifact']['bytes'] == lib.stat().st_size and
                    previous['artifact']['sha256'] == sha(lib) and
                    record_path.is_file() and
                    previous['build_record_sha256'] == sha(record_path)):
                # A valid cache hit changes no generated file or timestamp.
                return dict(previous['artifact'], cached=True)
        except (OSError, ValueError, KeyError, TypeError):
            pass
        success.unlink(missing_ok=True)
        attempt = Path(tempfile.mkdtemp(prefix='attempt-', dir=out))
        record = dict(inputs, input_key=input_key, source_commit=manifest['commit'],
                      source_root=str(source_root), tools=identity, started=time.time(),
                      environment={key: BUILD_ENV[key] for key in
                                   ('LC_ALL', 'LANG', 'SOURCE_DATE_EPOCH')},
                      attempt=attempt.name, status='preparing', commands=[])
        try:
            record = compile_resource(source_root, profile, attempt, record)
            if (checked_sources(source_root)[2] != manifest_sha or
                    sha(__file__) != inputs['builder_sha256']):
                raise RuntimeError('runtime source or builder changed during compilation')
            record['input_sources_unchanged_after_build'] = True
            # The artifact is published only after every compile, ABI, ELF,
            # symbol and EOF check passed. Marker publication is the commit.
            os.replace(attempt / 'libgcc_s.so.1', lib)
            atomic_json(out / 'build-record.json', record)
            marker = {'input_key': input_key, 'artifact': record['artifact'],
                      'build_record_sha256': sha(out / 'build-record.json')}
            atomic_json(success, marker)
            return dict(record['artifact'], cached=False)
        except BaseException as error:
            success.unlink(missing_ok=True)
            record.update(status='failed', error=repr(error), ended=time.time())
            atomic_json(out / 'build-record.json', record)
            raise


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--profile', choices=PROFILES, required=True)
    parser.add_argument('--source-root', type=Path, default=ROOT / 'gcc-unwind')
    parser.add_argument('--output', type=Path)
    parser.add_argument('--tool-id', action='store_true',
                        help='print stable 64-hex tool/ABI identity; read-only')
    args = parser.parse_args()
    if args.tool_id:
        print(tool_identity(args.profile)[1])
        return 0
    if args.output is None:
        parser.error('--output is required for a build')
    result = build_resource(args.source_root.resolve(), args.profile,
                            args.output.resolve())
    print(json.dumps(result, sort_keys=True))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
