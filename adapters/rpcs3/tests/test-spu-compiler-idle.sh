#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'run through harness/continuation/linux-run.sh rpcs3-spu-compiler-idle' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-spu-compiler-idle.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib,importlib.util,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]);adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
paths=[source/'rpcs3/Emu/Cell/SPUCommonRecompiler.cpp',source/'rpcs3/Emu/Cell/SPURecompiler.h',source/'Utilities/Thread.h',
       source/'rpcs3/Emu/Cell/lv2/sys_spu.h',
       source/'Utilities/Thread.cpp',source/'Utilities/lockless.h',source/'Utilities/File.h',source/'rpcs3/util/shared_ptr.hpp',
       source/'Utilities/mutex.cpp',source/'Utilities/mutex.h',
       source/'rpcs3/stdafx.h',build/'build.ninja',build/'CMakeCache.txt']
before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
recipe=adapter/'experimental/apply-spu-compiler-idle-hooks.py';sys.dont_write_bytecode=True
spec=importlib.util.spec_from_file_location('idle_recipe',recipe);module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
overlay=out/'overlay';unit=overlay/module.UNIT;unit.parent.mkdir(parents=True)
prior=(source/'rpcs3'/module.UNIT).read_bytes()+b'\n// preserve prior EOF observer\n';unit.write_bytes(prior)
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
unit.write_bytes(unit.read_bytes()+b'\n// preserve subsequent EOF observer\n')
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
snapshot={p:(p.read_bytes(),p.stat().st_mtime_ns) for p in [unit,overlay/'Utilities/Thread.h',overlay/'Emu/Cell/SPURecompiler.h',overlay/'spu-compiler-idle-manifest.json']}
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
assert all((p.read_bytes(),p.stat().st_mtime_ns)==s for p,s in snapshot.items()),'non-idempotent idle overlay'
patched=unit.read_text().replace(module.BODY,'',1)
for old,new in reversed(module.EDITS):patched=patched.replace(new,old,1)
assert patched.encode()==prior+b'\n// preserve subsequent EOF observer\n','native bodies/prior/subsequent EOF not preserved'
ninja=(build/'build.ninja').read_text();target='build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/Cell/SPUCommonRecompiler.cpp.o: '
assert ninja.count(target)==1
settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',ninja.split(target,1)[1].split('\n\n',1)[0],re.M));assert len(settings)==3
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
flags=['-I'+str(overlay/'rpcs3'),'-I'+str(overlay),'-I'+str(adapter/'host'),'-I'+str((source/'rpcs3'/module.UNIT).parent)]
for key in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(settings[key])
flags+=['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections']
# Small isolated SDK executable first; never build the full SPU/LLVM object.
subprocess.run([compiler,*flags,str(here/'spu_compiler_idle_test.cpp'),str(adapter/'host/emucap_rpcs3_spu_compiler_idle.cpp'),
                str(source/'Utilities/mutex.cpp'),
                '-Wl,--gc-sections','-latomic','-lpthread','-o',str(out/'test')],cwd=build,check=True)
subprocess.run([str(out/'test')],check=True)
print('isolated actual SDK types/project guard tests PASS; no LIVE private profile run',flush=True)
layout=out/'layout.cpp'
layout.write_text('#include "stdafx.h"\n#include "Emu/Cell/SPURecompiler.h"\n#include "util/sysinfo.hpp"\n#include <iostream>\n'
 'namespace logs { registerer::registerer(channel&) {} }\nnamespace utils {u64 _get_main_tid(){return 1;}}\n'
 'struct LayoutContext {void operator()(){}};\n'
 'int main(){std::cout<<sizeof(spu_cache)<<" "<<alignof(spu_cache)<<" "<<sizeof(thread_base)<<" "<<alignof(thread_base)<<" "'
 '<<sizeof(named_thread<LayoutContext>)<<" "<<alignof(named_thread<LayoutContext>)<<" "'
 '<<std::is_trivially_default_constructible_v<spu_cache><<"\\n";}\n')
layouts=[]
for mode,args in [('original',flags[2:]),('overlay',flags)]:
    binary=out/('layout-'+mode)
    subprocess.run([compiler,*args,str(layout),'-Wl,--gc-sections','-latomic','-lpthread','-o',str(binary)],cwd=build,check=True)
    layouts.append(subprocess.check_output([str(binary)],text=True))
assert layouts[0]==layouts[1],'native cache/thread/named-thread data layout or ctor trait changed'
print('actual SDK original/overlay layout+ctor trait identical:',layouts[0].strip(),flush=True)
subprocess.run([compiler,*flags,'-fsyntax-only',str(unit)],cwd=build,check=True)
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==h for p,h in before.items()),'native/cache input changed'
print('one full actual SPUCommonRecompiler TU syntax PASS; no full native object build')
print('native pin',module.PIN)
print('native/cache SHA256 unchanged; /tmp-only products; no wall timeout, join/wake/service or cache write; SDK-only PASS')
PY
