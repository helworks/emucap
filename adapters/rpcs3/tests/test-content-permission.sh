#!/bin/bash
set -euo pipefail
ulimit -c 0
test -f /.dockerenv || { echo 'use linux-run.sh rpcs3-content-permission' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-content-permission.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
python3 - "$HERE" "$OUT" "$@" <<'PY'
from pathlib import Path
import hashlib,importlib,json,os,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:3]);adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
if sys.argv[3:] not in ([],['--matrix-only'],['--recipe-only']):raise SystemExit('optional: --matrix-only or --recipe-only')
matrix_only=sys.argv[3:]==['--matrix-only'];recipe_only=sys.argv[3:]==['--recipe-only']
if not (adapter/'host/emucap_rpcs3_content_permission.cpp').exists():
    raise SystemExit('RED: content_permission lacks typed pure native projection')
sys.dont_write_bytecode=True;sys.path.insert(0,str(adapter/'experimental'))
hooks=importlib.import_module('apply-content-permission-hooks')
paths=[source/'rpcs3'/p for p in hooks.FILES]+[source/'rpcs3/Loader/PSF.cpp',build/'build.ninja',build/'CMakeCache.txt']
before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
overlay=out/'native';tu=overlay/'Emu/Cell/Modules/cellGame.cpp'
# A foreign registrar must stay ahead of our EOF registrar, byte-for-byte.
foreign='\n// content-permission fixture preceding foreign EOF registrar\nnamespace {[[maybe_unused]] const int content_fixture_foreign=17;}\n'
tu.parent.mkdir(parents=True);preceding=(source/'rpcs3/Emu/Cell/Modules/cellGame.cpp').read_text()+foreign;tu.write_text(preceding)
hooks.apply(source,overlay);patched={p:p.read_bytes() for p in overlay.rglob('*') if p.is_file()}
hooks.apply(source,overlay);assert all(p.read_bytes()==b for p,b in patched.items())
assert hooks.unpatch_tu(tu.read_text())==preceding
for relative in hooks.HEADERS:
    assert hooks.unpatch_header((overlay/relative).read_text())==(source/'rpcs3'/relative).read_text()
normal={relative:hashlib.sha256((overlay/relative).read_bytes()).hexdigest() for relative in hooks.FILES}
baseline=here.parents[3]/'harness/evidence/rpcs3-content-permission-overlay-baseline.json'
if recipe_only and not baseline.exists():baseline.write_text(json.dumps(normal,sort_keys=True,indent=2)+'\n')
if baseline.exists():assert json.loads(baseline.read_text())==normal,'normal native output changed; full-TU proof no longer reusable'
elif matrix_only:raise SystemExit('matrix-only requires recorded normal native output baseline')
print('normal generated native output SHA256',json.dumps(normal,sort_keys=True),flush=True)
# Every write destination is preflighted before even the first header is changed.
for relative in hooks.FILES:
    bad=out/('escape-'+str(list(hooks.FILES).index(relative)));bad.mkdir()
    for rel in hooks.FILES:
        p=bad/rel;p.parent.mkdir(parents=True,exist_ok=True)
        p.write_bytes((source/'rpcs3'/rel).read_bytes())
    target=bad/relative;target.unlink();target.symlink_to(source/'rpcs3'/relative)
    snapshot={p:p.read_bytes() for p in bad.rglob('*') if p.is_file()}
    try:hooks.apply(source,bad)
    except SystemExit:pass
    else:raise AssertionError('escaping destination accepted: '+relative)
    assert all(p.read_bytes()==b for p,b in snapshot.items())
print('foreign-first/idempotence/friend-only/ALL destination preflight PASS',flush=True)
# Attack only disposable byte-exact /tmp source copies, NEVER hardlink/cache.
# Their Git-pin input is the already verified actual pin; no test Git index or
# synthetic native object layout is created.
recipe_checks=0;failures=[];copy_roots=set();probe=hooks.subprocess.check_output
def copied_source(root):
    for relative in hooks.FILES:
        p=root/'rpcs3'/relative;p.parent.mkdir(parents=True,exist_ok=True);p.write_bytes((source/'rpcs3'/relative).read_bytes())
    copy_roots.add(str(root.resolve()));return root
def copied_pin(args,*a,**kw):
    if len(args)==6 and args[:3]==['git','--no-optional-locks','-C'] and args[3] in copy_roots and args[4:]==['rev-parse','HEAD']:
        return hooks.PIN if kw.get('text') else hooks.PIN.encode()
    return probe(args,*a,**kw)
def populate(root,native):
    for relative in hooks.FILES:
        p=root/relative;p.parent.mkdir(parents=True,exist_ok=True);p.write_bytes((native/'rpcs3'/relative).read_bytes())
def contents(root):return {p:p.read_bytes() for p in root.rglob('*') if p.is_file()}
def unchanged(snapshot):return all(p.read_bytes()==b for p,b in snapshot.items())
def case(name,run):
    global recipe_checks
    recipe_checks+=1
    try:run()
    except AssertionError as e:failures.append(name+': '+str(e));print('recipe RED',name,str(e),flush=True)
    else:print('recipe PASS',name,flush=True)
hooks.subprocess.check_output=copied_pin
try:
    for i,relative in enumerate(hooks.FILES):
        def hardlink(i=i,relative=relative):
            native=copied_source(out/('hardlink-input-'+str(i)));root=out/('hardlink-output-'+str(i));populate(root,native)
            leaf=root/relative;leaf.unlink();os.link(native/'rpcs3'/relative,leaf)
            inputs=contents(native);outputs=contents(root);rejected=False
            try:hooks.apply(native,root)
            except (SystemExit,OSError):rejected=True
            assert unchanged(inputs),'hardlink changed copied native input bytes'
            assert unchanged(outputs),'preflight changed an earlier overlay output'
            assert rejected,'hardlink accepted'
        case('hardlink '+relative,hardlink)
    for variant in ('source-inside','destination-inside','source-inside-parent-links'):
        def ancestry(variant=variant):
            base=out/variant;base.mkdir()
            if variant=='destination-inside':native=copied_source(base/'input');root=native/'output'
            else:
                root=base;native=copied_source(root/'input')
                if variant.endswith('parent-links'):
                    for part in ('Loader','util','Emu'):(root/part).symlink_to(native/'rpcs3'/part,target_is_directory=True)
            inputs=contents(native);rejected=False
            try:hooks.apply(native,root)
            except (SystemExit,OSError):rejected=True
            assert unchanged(inputs),'ancestral root changed copied native input bytes'
            assert rejected,'overlapping source/destination roots accepted'
        case(variant,ancestry)
    for variant in ('leaf-swap','parent-swap','parent-swap-after-dirfd'):
        def race(variant=variant):
            native=copied_source(out/(variant+'-input'));root=out/(variant+'-output');populate(root,native)
            relative=hooks.FILES[0];target=root/relative;inputs=contents(native);fired=False
            def swap():
                nonlocal fired
                fired=True
                if variant=='leaf-swap':target.unlink();target.symlink_to(native/'rpcs3'/relative)
                else:
                    target.parent.rename(root/'pinned-private-parent')
                    target.parent.symlink_to((native/'rpcs3'/relative).parent,target_is_directory=True)
            if hasattr(hooks,'TemporaryOverlay'):
                original=hooks.TemporaryOverlay._parent
                def parent(self,rel,create):
                    if self.root==root and str(rel)==relative and create and not fired:
                        if variant=='parent-swap-after-dirfd':
                            fd=original(self,rel,create);swap();return fd
                        swap()
                    return original(self,rel,create)
                hooks.TemporaryOverlay._parent=parent
                try:
                    try:hooks.apply(native,root)
                    except (SystemExit,OSError):pass
                finally:hooks.TemporaryOverlay._parent=original
            else:
                original=Path.write_text
                def write(self,*args,**kw):
                    if self==target and not fired:swap()
                    return original(self,*args,**kw)
                Path.write_text=write
                try:
                    try:hooks.apply(native,root)
                    except (SystemExit,OSError):pass
                finally:Path.write_text=original
            assert fired,'write race injection did not execute'
            assert unchanged(inputs),'check/write race changed copied native input bytes'
        case(variant,race)
finally:hooks.subprocess.check_output=probe
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==h for p,h in before.items()),'real native/cache input changed'
if failures:raise SystemExit('recipe review RED: '+'; '.join(failures))
print('recipe review',recipe_checks,'regressions PASS; real/native-copy input bytes unchanged',flush=True)
if recipe_only:raise SystemExit(0)
ninja=(build/'build.ninja').read_text();target='build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/Cell/Modules/cellGame.cpp.o: '
assert ninja.count(target)==1
settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',ninja.split(target,1)[1].split('\n\n',1)[0],re.M))
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
flags=['-I'+str(overlay),'-I'+str(adapter/'host'),'-I'+str(source/'rpcs3/Emu/Cell/Modules')]
for key in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(settings[key])
flags+=['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections']
subprocess.run([compiler,'--version'],check=True)
if matrix_only:print('matrix-only: normal native output/header-access unchanged; prior full TU proof retained',flush=True)
else:
    subprocess.run([compiler,*flags,'-fsyntax-only',str(tu)],cwd=build,check=True)
    print('full actual cellGame.cpp + foreign-first EOF + native friend headers syntax PASS',flush=True)
subprocess.run([compiler,*flags,'-c',str(adapter/'host/emucap_rpcs3_content_permission.cpp'),'-o',str(out/'helper.o')],cwd=build,check=True)
unit=out/'native-test.cpp';unit.write_text(hooks.test_unit(source,here))
subprocess.run([compiler,*flags,'-DEMUCAP_CONTENT_PERMISSION_TEST=1',str(unit),str(out/'helper.o'),'-Wl,--gc-sections','-latomic','-pthread','-o',str(out/'test')],cwd=build,check=True)
# Actual backing preparation occurs BEFORE capture; the resolver only reads a
# frozen exact-registration table and these already sealed tree descriptors.
payload=b'guest-content\x00\xfflast'
manifest=b'content-permission-fixture-tree-v1\0USRDIR\0D\0USRDIR/data.bin\0F\0'+len(payload).to_bytes(8,'big')+payload
digest=hashlib.sha256(manifest).hexdigest()
backings=[]
for name in ('backing-a','backing-b'):
    root=out/name;(root/'USRDIR').mkdir(parents=True);file=root/'USRDIR/data.bin';file.write_bytes(payload);backings.append(root)
missing=Path(str(backings[0])+'-known-absent');assert not missing.exists()
subprocess.run([str(out/'test'),*map(str,backings),digest,str(len(payload))],check=True)
assert all((root/'USRDIR/data.bin').read_bytes()==payload for root in backings)
assert not missing.exists()
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==h for p,h in before.items())
print('read-only native/cache SHA256',len(before),'inputs unchanged; no native constructor/service in capture')
PY
