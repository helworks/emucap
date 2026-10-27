#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'run in project Docker' >&2;exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-jit-idle.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
if [ "${1:-}" != --unit-only ];then
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib,json,os,subprocess,sys
here,out=map(Path,sys.argv[1:]);adapter=here.parent;source=adapter/'work/rpcs3'
recipe=adapter/'experimental/apply-jit-idle-hooks.py'
relative=['rpcs3/Emu/Cell/PPUThread.cpp','rpcs3/util/fixed_typemap.hpp','rpcs3/stdafx.h','rpcs3/Emu/IdManager.h','jit-idle-manifest.json']
source_paths=[source/p for p in relative[:-1]]
source_before={str(p):hashlib.sha256(p.read_bytes()).hexdigest() for p in source_paths}
def run(destination):
    return subprocess.run(['python3',str(recipe),str(source),str(destination)],capture_output=True,text=True)
normal=out/'normal';result=run(normal);assert result.returncode==0,result.stderr
normal_hashes={p:hashlib.sha256((normal/p).read_bytes()).hexdigest() for p in relative}
baseline=os.environ.get('EMUCAP_JIT_IDLE_PATH_BASELINE')
if baseline:
    baseline=Path(baseline)
    if os.environ.get('EMUCAP_JIT_IDLE_RECORD_BASELINE')=='1':
        baseline.write_text(json.dumps({'normal':normal_hashes,'source':source_before},indent=2)+'\n')
    else:
        expected=json.loads(baseline.read_text())
        assert expected['source']==source_before,'source inputs changed since pre-fix baseline'
        assert expected['normal']==normal_hashes,'ordinary output bytes changed'
normal_snapshot={p:(p.read_bytes(),p.stat().st_mtime_ns) for p in normal.rglob('*') if p.suffix in ('.cpp','.h','.hpp')}
result=run(normal);assert result.returncode==0,result.stderr
assert all((p.read_bytes(),p.stat().st_mtime_ns)==value for p,value in normal_snapshot.items()),'ordinary overlay not idempotent'
def tree(root):
    result={}
    if not root.exists():return result
    for p in root.rglob('*'):
        key=str(p.relative_to(root))
        if p.is_symlink():result[key]=('link',os.readlink(p))
        elif p.is_file():result[key]=('file',hashlib.sha256(p.read_bytes()).hexdigest(),p.stat().st_mtime_ns)
        elif p.is_dir():result[key]=('dir',)
    return result
checks=2;failures=[]
def reject(label,destination,outside=None):
    global checks
    before=tree(destination);foreign=tree(outside) if outside else None
    result=run(destination);checks+=1
    if result.returncode==0 or tree(destination)!=before or (outside and tree(outside)!=foreign):
        failures.append(label)
        print('FAIL rejected-before-any-write:',label,flush=True)
    else:print('PASS rejected-before-any-write:',label,flush=True)
for index,(label,path,directory) in enumerate([
    ('CPP leaf symlink','rpcs3/Emu/Cell/PPUThread.cpp',False),
    ('fixed header leaf symlink','rpcs3/util/fixed_typemap.hpp',False),
    ('header directory symlink','rpcs3/util',True),
    ('CPP directory symlink','rpcs3/Emu/Cell',True),
    ('copied stdafx symlink','rpcs3/stdafx.h',False),
    ('copied IdManager symlink','rpcs3/Emu/IdManager.h',False),
    ('manifest symlink','jit-idle-manifest.json',False),
]):
    destination=out/('case-'+str(index));outside=out/('sdk-sentinel-'+str(index));outside.mkdir();destination.mkdir()
    target=destination/path;target.parent.mkdir(parents=True,exist_ok=True)
    if directory:
        # Existing header directory imitates a staged SDK link; sentinel writes
        # stay in this isolated container's test tree even against old recipes.
        leaf='fixed_typemap.hpp' if path.endswith('util') else 'PPUThread.cpp'
        native=source/('rpcs3/util/fixed_typemap.hpp' if path.endswith('util') else 'rpcs3/Emu/Cell/PPUThread.cpp')
        (outside/leaf).write_bytes(native.read_bytes());target.symlink_to(outside,target_is_directory=True)
    else:
        sentinel=outside/'target'
        sentinel.write_bytes((source/path).read_bytes() if path!='jit-idle-manifest.json' else b'original manifest sentinel\n')
        target.symlink_to(sentinel)
    reject(label,destination,outside)
# /tmp is isolated per Docker invocation. A legacy recipe can only corrupt this
# disposable container's /tmp; the mounted SDK is never used as a write target.
reject('/tmp root',Path('/tmp'))
alias=out/'tmp-alias';alias.symlink_to('/tmp',target_is_directory=True)
reject('/tmp root alias',alias)
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==value for p,value in ((Path(p),v) for p,v in source_before.items())),'native source changed'
if failures:raise SystemExit('path guard failures: '+', '.join(failures))
print('jit-idle path guards:',checks,'checks PASS; normal bytes identical; source unchanged',flush=True)
PY
  if [ "${1:-}" = --path-only ];then exit 0;fi
fi
c++ -std=c++20 -O1 -pthread -I"$HERE/../host" -I"$HERE/../../_common" \
  "$HERE/jit_idle_test.cpp" "$HERE/../host/emucap_rpcs3_jit_idle.cpp" -o "$OUT/test"
"$OUT/test"
if [ "${1:-}" = --unit-only ];then exit 0;fi
test -f "$HERE/../experimental/apply-jit-idle-hooks.py"
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib,importlib,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]);adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
sys.path.insert(0,str(adapter/'experimental'));sys.dont_write_bytecode=True
hooks=importlib.import_module('apply-jit-idle-hooks')
paths=[source/'rpcs3/Emu/Cell/PPUThread.cpp',source/'rpcs3/util/fixed_typemap.hpp',source/'Utilities/mutex.cpp',source/'Utilities/mutex.h',source/'Utilities/sema.h',build/'build.ninja',build/'CMakeCache.txt']
before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
overlay=out/'native';recipe=adapter/'experimental/apply-jit-idle-hooks.py'
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
snapshots={p:(p.read_bytes(),p.stat().st_mtime_ns) for p in overlay.rglob('*') if p.suffix in ('.cpp','.h','.hpp')}
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
assert all((p.read_bytes(),p.stat().st_mtime_ns)==s for p,s in snapshots.items()),'non-idempotent JIT idle overlay'
ninja=(build/'build.ninja').read_text();target='build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/Cell/PPUThread.cpp.o: '
assert ninja.count(target)==1
settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',ninja.split(target,1)[1].split('\n\n',1)[0],re.M));assert len(settings)==3
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
flags=['-I'+str(overlay/'rpcs3'),'-I'+str(overlay),'-I'+str(adapter/'host'),'-I'+str((adapter/'../../_common').resolve()),'-I'+str(source/'rpcs3/Emu/Cell')]
for key in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(settings[key])
flags+=['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections']
subprocess.run([compiler,'--version'],check=True)
subprocess.run([compiler,*flags,'-fsyntax-only',str(overlay/'rpcs3/Emu/Cell/PPUThread.cpp')],cwd=build,check=True)
print('full actual PPUThread.cpp constructors/consumers/idle reader syntax PASS',flush=True)
patched=(overlay/'rpcs3/Emu/Cell/PPUThread.cpp').read_text()
def definition(text,name):
    start=text.index('struct '+name+'\n');brace=text.index('{',start);end=brace+1;depth=1
    while depth:depth+=(text[end]=='{')-(text[end]=='}');end+=1
    assert text[end]==';';return text[start:end+1]+'\n'
preamble='''#include "stdafx.h"
#include "Emu/IdManager.h"
#include "Emu/system_config_types.h"
#include "Utilities/JIT.h"
#include "Utilities/Thread.h"
#include "Utilities/mutex.h"
#include "Utilities/sema.h"
#include "util/sysinfo.hpp"
#include "util/fnv_hash.hpp"
#include <unistd.h>
#include "emucap_rpcs3_jit_idle.h"
// Isolated fixture config: original constructor expressions and fields stay
// unchanged; the complete real cfg_root is exercised by the full-TU compile.
struct {struct {s32 llvm_threads=0;ppu_decoder_type ppu_decoder=ppu_decoder_type::_static;} core;} g_cfg;
unsigned fixture_hardware_threads=4;
LOG_CHANNEL(ppu_log);
'''
types='struct jit_core_allocator;void emucap_jit_idle_allocator_birth(const jit_core_allocator*) noexcept;\n'+definition(patched,'jit_core_allocator')
types+='namespace {struct jit_module_manager;void emucap_jit_idle_manager_birth(const jit_module_manager*) noexcept;\n'+definition(patched,'jit_module')+definition(patched,'jit_module_manager')+'}\n'
unit=out/'native-test.cpp';unit.write_text(preamble+types+hooks.BODY+'\n#define EMUCAP_JIT_IDLE_NATIVE_TEST\n#include "'+str(here/'jit_idle_test.cpp')+'"\n')
subprocess.run([compiler,*flags,str(unit),str(adapter/'host/emucap_rpcs3_jit_idle.cpp'),str(source/'Utilities/mutex.cpp'),'-Wl,--gc-sections','-latomic','-lpthread','-o',str(out/'native-test')],cwd=build,check=True)
for mode in ('consumer','scan','teardown','birth'):subprocess.run([str(out/'native-test'),mode],check=True)
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==sha for p,sha in before.items()),'native source/header/cache changed'
print('actual constructors/const descriptors + real 256 bucket mutexes + invalidations PASS; source/header/cache SHA256 unchanged',flush=True)
PY
