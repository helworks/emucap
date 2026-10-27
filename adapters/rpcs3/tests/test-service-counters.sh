#!/bin/bash
set -euo pipefail
ulimit -c 0
test -f /.dockerenv || { echo 'run through harness/continuation/linux-run.sh rpcs3-service-counters' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-service-counters.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
python3 - "$HERE" "$OUT" "${1:-}" <<'PY'
from pathlib import Path
import hashlib,importlib.util,json,re,shlex,subprocess,sys
sys.dont_write_bytecode=True
here,out=map(Path,sys.argv[1:3]);adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
ninja=(build/'build.ninja').read_text()
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
overlay=out/'overlay'
def flags_for(relative):
    marker='build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/'+relative.removeprefix('rpcs3/Emu/')+'.o: '
    assert ninja.count(marker)==1
    settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',ninja.split(marker,1)[1].split('\n\n',1)[0],re.M));assert len(settings)==3
    flags=['-I'+str(overlay/'rpcs3'),'-I'+str(overlay),'-I'+str(adapter/'host'),'-I'+str((source/relative).parent)]
    for key in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(settings[key])
    return flags+['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections']
flags=flags_for('rpcs3/Emu/Cell/PPUThread.cpp')
def compile_run(unit,helper,name,expected=None):
    binary=out/name
    subprocess.run([compiler,*flags,str(unit),str(helper),'-Wl,--gc-sections','-latomic','-lpthread','-o',str(binary)],cwd=build,check=True)
    if expected is None:subprocess.run([str(binary)],check=True)
    else:
        result=subprocess.run([str(binary)],text=True,capture_output=True)
        assert result.returncode==1 and expected in result.stderr,(name,result.returncode,result.stdout,result.stderr)
        print('semantic mutation rejected:',name,':',result.stderr.strip(),flush=True)
helper=adapter/'host/emucap_rpcs3_service_counters.cpp'
compile_run(here/'service_counters_test.cpp',helper,'contract-test')
if sys.argv[3]=='--unit-only':sys.exit(0)
recipe=adapter/'experimental/apply-service-counters-hooks.py'
spec=importlib.util.spec_from_file_location('counter_hooks',recipe);hooks=importlib.util.module_from_spec(spec);spec.loader.exec_module(hooks)
paths=[source/relative for relative in hooks.UNITS]
paths += [source/'rpcs3/Emu/Cell/PPUThread.h',source/'rpcs3/util/atomic.hpp',source/'rpcs3/util/fixed_typemap.hpp',
          source/'Utilities/Thread.h',build/'build.ninja',build/'CMakeCache.txt']
before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}

# Rejection must precede every mkdir/write, including a late unsafe header or
# manifest after all native destinations have already been considered.
def tree_snapshot(root):
    return {str(p.relative_to(root)):(p.lstat().st_mode,p.lstat().st_mtime_ns,
            ('link',str(p.readlink())) if p.is_symlink() else ('file',p.read_bytes()) if p.is_file() else ('dir',None))
            for p in root.rglob('*')}
def rejects_unchanged(root):
    snapshot=tree_snapshot(root)
    result=subprocess.run(['python3',str(recipe),str(source),str(root)],capture_output=True,text=True)
    assert result.returncode!=0 and tree_snapshot(root)==snapshot,(root,result.stdout,result.stderr)
for position,relative in enumerate([*hooks.UNITS,hooks.HEADER,hooks.MANIFEST]):
    root=out/('unsafe-'+str(position));target=root/relative;target.parent.mkdir(parents=True,exist_ok=True)
    target.symlink_to(source/'rpcs3/Emu/Cell/PPUThread.cpp')
    rejects_unchanged(root)
root=out/'unsafe-parent';root.mkdir();(root/'rpcs3').symlink_to(source/'rpcs3',target_is_directory=True);rejects_unchanged(root)
root=out/'collision';root.mkdir();(root/hooks.HEADER).write_text('conflicting prior header');rejects_unchanged(root)
root=out/'blocked-parent';root.mkdir();(root/'rpcs3').write_text('not a directory');rejects_unchanged(root)
root=out/'bad-final-definition'
for relative in hooks.UNITS:
    target=root/relative;target.parent.mkdir(parents=True,exist_ok=True);target.write_bytes((source/relative).read_bytes())
last=root/'rpcs3/Emu/Cell/lv2/sys_config.h';last.write_text(last.read_text().replace('atomic_t<u32> next_id = 0;','atomic_t<u32> next_id = 1;'))
rejects_unchanged(root)
print('all-destination/header/manifest/parent/definition preflight rejects BEFORE writes PASS',flush=True)

prior={}
for relative in hooks.UNITS:
    target=overlay/relative;target.parent.mkdir(parents=True,exist_ok=True)
    data=(source/relative).read_bytes()+b'\n// prior owner EOF observer preserved\n';target.write_bytes(data);prior[relative]=data
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
for relative in hooks.UNITS:
    target=overlay/relative
    assert hooks.unpatch(target.read_text(),relative).encode()==prior[relative]
    target.write_bytes(target.read_bytes()+b'\n// subsequent owner EOF observer preserved\n')
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
snapshot=tree_snapshot(overlay)
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
assert tree_snapshot(overlay)==snapshot,'idempotent run changed bytes or mtimes'
manifest=json.loads((overlay/hooks.MANIFEST).read_text())
assert manifest['pin']==hooks.PIN and not manifest['data_layout_change']
assert manifest['include_roots']==[str(overlay/'rpcs3'),str(overlay)]
assert all(Path(row['overlay']).resolve().is_relative_to(overlay) for row in manifest['files'])
print('whole-root composition, prior/subsequent source bytes and idempotence PASS',flush=True)

# The native header itself defines/exposes the service local type. Only the
# PPU local declaration is extracted verbatim into its original local form;
# the complete PPU TU compile below proves exposure at the actual scope.
definition=hooks.DEFINITIONS['rpcs3/Emu/Cell/PPUThread.cpp'][2]
unit=out/'native-test.cpp'
unit.write_text('#include "stdafx.h"\n#include "Emu/IdManager.h"\n#include "Emu/Cell/lv2/sys_event.h"\n'
  '#include "Emu/Cell/lv2/sys_config.h"\n#include "emucap_rpcs3_service_counters.h"\n'
  'namespace c=emucap_rpcs3::service_counters;\n'
  'void expose_fixture_ppu(){\n'+definition+'\n static_assert(sizeof(c::ppu_index::ExposeLocalType<thread_index_allocator>)>0);\n}\n'
  '#define EMUCAP_SERVICE_COUNTERS_NATIVE_TEST\n#include "'+str(here/'service_counters_test.cpp')+'"\n'
  'namespace logs {registerer::registerer(channel&) {}}\n'
  'namespace fmt {[[noreturn]] void raw_verify_error(std::source_location,const char8_t*,usz){std::abort();}}\n'
  'void native_counter_checks(const c::FrozenBoundary& boundary){\n'
  'using Ppu=typename decltype(expose_type(c::ppu_index::Tag{}))::type;\n'
  'using Event=typename decltype(expose_type(c::event_id::Tag{}))::type;\n'
  'static_assert(sizeof(Ppu)==sizeof(atomic_t<u64>)&&alignof(Ppu)==alignof(atomic_t<u64>));\n'
  'static_assert(sizeof(Event)==sizeof(atomic_t<u32>)&&alignof(Event)==alignof(atomic_t<u32>));\n'
  'Ppu ppu;Event event;c::View view;c::State out,zero;std::string error;\n'
  'auto read=[&]{c::detail::read_ppu(&ppu,view);c::detail::read_config(&event,view);};\n'
  'read();check(view.thread_index_present&&view.service_event_id_present&&view.thread_index==0&&view.next_service_event_id==0,"actual native local defaults/presence");\n'
  'check(c::project(view,boundary,zero,error),"actual typed zeros admit");\n'
  'for(unsigned bit=0;bit<64;++bit){ppu.index=std::uint64_t{1}<<bit;read();\n'
  'check(view.thread_index==(std::uint64_t{1}<<bit)&&c::project(view,boundary,out,error)&&value(out,"thread_index_allocator.index")==view.thread_index&&out!=zero,"genuine atomic u64 each bit reaches witness");\n'
  'check(ppu.index.load()==(std::uint64_t{1}<<bit),"actual PPU counter not incremented by read");}\n'
  'ppu.index=0;for(unsigned bit=0;bit<32;++bit){event.next_id=std::uint32_t{1}<<bit;read();\n'
  'check(view.next_service_event_id==(std::uint32_t{1}<<bit)&&c::project(view,boundary,out,error)&&value(out,"service_event_id.next_id")==view.next_service_event_id&&out!=zero,"genuine atomic u32 each bit reaches witness");\n'
  'check(event.next_id.load()==(std::uint32_t{1}<<bit),"actual service counter not incremented by read");}\n'
  'ppu.index=UINT64_MAX;event.next_id=UINT32_MAX;read();\n'
  'check(c::project(view,boundary,out,error)&&value(out,"thread_index_allocator.index")==UINT64_MAX&&value(out,"service_event_id.next_id")==UINT32_MAX,"actual full width maxima");\n'
  'Ppu relocated;Event moved;relocated.index=ppu.index.load();moved.next_id=event.next_id.load();c::View copied;\n'
  'c::detail::read_ppu(&relocated,copied);c::detail::read_config(&moved,copied);c::State relocated_out;\n'
  'check(c::project(copied,boundary,relocated_out,error)&&relocated_out==out,"host relocation cannot change witness");\n'
  'c::detail::read_ppu<Ppu>(nullptr,view);c::detail::read_config<Event>(nullptr,view);\n'
  'check(!view.thread_index_present&&!view.service_event_id_present&&!view.thread_index&&!view.next_service_event_id,"typed absence clears previous values");\n'
  'check(c::project(view,boundary,relocated_out,error)&&relocated_out!=zero,"actual absence differs from initialized zero");\n'
  'std::cout<<"native layouts PPU="<<sizeof(Ppu)<<"/"<<alignof(Ppu)<<" event="<<sizeof(Event)<<"/"<<alignof(Event)<<"\\n";\n'
  '}\n')
compile_run(unit,helper,'native-test')

for relative in ('rpcs3/Emu/Cell/PPUThread.cpp','rpcs3/Emu/Cell/lv2/sys_config.cpp'):
    subprocess.run([compiler,*flags_for(relative),'-fsyntax-only',str(overlay/relative)],cwd=build,check=True)
    print('full actual defining TU syntax-only PASS:',relative,flush=True)

mutants={
 'u64-high-bit':('word("thread_index_allocator.index",view.thread_index);','word("thread_index_allocator.index",view.thread_index & 0x7fffffffffffffffull);','each u64 bit preserved'),
 'u32-high-bit':('word("service_event_id.next_id",view.next_service_event_id);','word("service_event_id.next_id",view.next_service_event_id & 0x7fffffffu);','each u32 bit preserved'),
 'u64-truncate':('word("thread_index_allocator.index",view.thread_index);','word("thread_index_allocator.index",static_cast<std::uint32_t>(view.thread_index));','each u64 bit preserved'),
 'presence':('word("thread_index_allocator.present",view.thread_index_present);','word("thread_index_allocator.present",1);','both exact presences retained'),
 'writers':('!b.all_writers_excluded','false','unknown writers reject'),
 'lifetimes':('!b.fxo_cpu_loader_service_lifetimes_pinned','false','unknown lifetimes reject'),
 'generation':('!pause->is_quiescent(b.generation)','false','stale generation rejects'),
 'identity':('emucap_rpcs3_pause_coordinator()!=initial','false','coordinator identity replacement'),
 'final-check':('if(!same_boundary(b,initial,error))return false;\n  output=std::move(state);','/* final check removed */\n  output=std::move(state);','coordinator identity replacement'),
 'output-atomicity':('State state;','output.words.clear();\n  State state;','coordinator identity replacement'),
}
original=helper.read_text()
for name,(old,new,expected) in mutants.items():
    assert original.count(old)==1,(name,original.count(old))
    mutant=out/(name+'.cpp');mutant.write_text(original.replace(old,new,1))
    compile_run(here/'service_counters_test.cpp',mutant,'mutant-'+name,expected)
# Mutate the actual typed atomic loads too, rather than only normalized views.
for name,old,new,expected in (
 ('native-u64-load','source->index.load():0','static_cast<std::uint32_t>(source->index.load()):0','genuine atomic u64 each bit reaches witness'),
 ('native-u32-load','source->next_id.load():0','(source->next_id.load() & 0x7fffffffu):0','genuine atomic u32 each bit reaches witness')):
    mutant_dir=out/name;mutant_dir.mkdir();header=(adapter/'host'/hooks.HEADER).read_text();assert header.count(old)==1
    (mutant_dir/hooks.HEADER).write_text(header.replace(old,new,1))
    # Override only the copied overlay sidecar. Native sources remain untouched.
    saved=(overlay/hooks.HEADER).read_bytes();(overlay/hooks.HEADER).write_text((mutant_dir/hooks.HEADER).read_text())
    try:compile_run(unit,helper,'mutant-'+name,expected)
    finally:(overlay/hooks.HEADER).write_bytes(saved)
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==sha for p,sha in before.items()),'native/header/cache input changed'
print('12 semantic mutations rejected; native/header/cache SHA256 unchanged; /tmp-only products; no wall timeout/whole build/guest PASS',flush=True)
PY
