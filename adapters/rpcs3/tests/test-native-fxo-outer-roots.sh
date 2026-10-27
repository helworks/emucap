#!/bin/bash
# Actual SDK whole-TU SYNTAX only; no Native object/link/run or cache writes.
set -euo pipefail
test -f /.dockerenv
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
python3 -B - "$HERE" "${1:-}" <<'PY'
from pathlib import Path
import hashlib,importlib.util,json,shlex,shutil,subprocess,sys,tempfile

sys.dont_write_bytecode=True
here=Path(sys.argv[1]);adapter=here.parent;source=adapter/'work/rpcs3'
experimental=adapter/'experimental';build=source/'build-emucap'
sys.path.insert(0,str(experimental))
spec=importlib.util.spec_from_file_location('outer_recipe',experimental/'apply-fxo-lifetime-hooks.py')
recipe=importlib.util.module_from_spec(spec);spec.loader.exec_module(recipe)
roots={
    Path('rpcs3/Emu/System.cpp'):
        ('void init_fxo_for_exec(utils::serial* ar, bool full = false)\n{\n','init_fxo_for_exec','// Some settings are not allowed'),
    Path('rpcs3/Emu/Cell/lv2/sys_mmapper.cpp'):
        ('void init_system_shared_memory()\n{\n','init_system_shared_memory','template <>'),
}
def digest(path):return hashlib.sha256(path.read_bytes()).hexdigest()
watched=[build/'compile_commands.json',source/'rpcs3/util/fixed_typemap.hpp',*(source/p for p in roots)]
before={str(p):digest(p) for p in watched}
commands=json.loads((build/'compile_commands.json').read_text())
evidence=Path(sys.argv[2]) if sys.argv[2] else None
if evidence:evidence.mkdir(parents=True,exist_ok=False)
with tempfile.TemporaryDirectory(prefix='rpcs3-fxo-outer-sdk-') as td:
    overlay=Path(td)
    for subtree in ('Utilities','rpcs3'):
        for original in (source/subtree).rglob('*'):
            if not original.is_file() or original.suffix not in ('.h','.hpp','.inl'):continue
            target=overlay/original.relative_to(source);target.parent.mkdir(parents=True,exist_ok=True)
            shutil.copyfile(original,target)
    originals={}
    for relative in roots:
        original=(source/relative).read_text()
        originals[relative]=original
        target=overlay/relative;target.parent.mkdir(parents=True,exist_ok=True)
        target.write_text(original+'\n// FOREIGN_OUTER_ROOT_SDK_EOF_KEEP\n')
        if evidence:
            out=evidence/'source-originals'/relative
            out.parent.mkdir(parents=True,exist_ok=True);out.write_bytes((source/relative).read_bytes())
    recipe.apply(source,overlay)
    manifest=json.loads((overlay/'fxo-lifetime-manifest.json').read_text())
    records={r['symbol']:r for r in manifest['outer_roots']}
    assert set(records)=={r[1] for r in roots.values()}
    for relative,(signature,symbol,next_anchor) in roots.items():
        # Independent exact pin seam, not a second brace parser/wrapper.
        tail=originals[relative].split(signature,1)[1]
        original_body=tail[:tail.index('\n}\n\n'+next_anchor)]+'\n'
        composed_body=original_body.replace('g_fxo->init',
            'emucap_rpcs3::native_fxo_lifetime::access_v1(g_fxo).init')
        prefix=('\t// EMUCAP_FXO_OUTER_ROOT_V1:'+symbol+'\n'
            '\treturn emucap_rpcs3::native_fxo_lifetime::outer_root_v1(g_fxo, [&]() {\n')
        generated=(overlay/relative).read_text()
        assert signature+prefix+composed_body+'\n\t});\n}' in generated,('original Native body bytes changed',symbol)
        assert records[symbol]['body_sha256']==hashlib.sha256(composed_body.encode()).hexdigest()
        assert generated.endswith('// FOREIGN_OUTER_ROOT_SDK_EOF_KEEP\n')
        print('Actual SDK whole original body preserved:',symbol,records[symbol]['body_sha256'],flush=True)
    assert manifest['complete_hook_coverage'] is False
    first={str(p.relative_to(overlay)):digest(p) for p in overlay.rglob('*') if p.is_file()}
    recipe.apply(source,overlay)
    assert first=={str(p.relative_to(overlay)):digest(p) for p in overlay.rglob('*') if p.is_file()}
    print('Actual SDK recipe twice byte-identical; foreign EOF preserved; complete coverage false',flush=True)
    def flags_for(entry):
        raw=shlex.split(entry['command']);compiler=raw.pop(0);flags=[];i=0
        while i<len(raw):
            item=raw[i]
            if item in ('-o','-c','-MF','-MT','-MQ'):i+=2;continue
            if item in ('-MD','-MMD') or item.startswith('@'):i+=1;continue
            flags.append(item);i+=1
        return compiler,flags
    for relative in roots:
        entry=next(e for e in commands if Path(e['file'])==source/relative)
        compiler,flags=flags_for(entry)
        includes=['-I'+str(overlay),'-I'+str(overlay/'rpcs3'),'-I'+str(experimental),'-I'+str(adapter/'host')]
        for directory in (overlay/relative.parent,overlay/'rpcs3',overlay,source/relative.parent):
            includes+=['-iquote',str(directory)]
        subprocess.run([compiler,*includes,*flags,'-O0','-fno-lto','-fsyntax-only',str(overlay/relative)],
                       cwd=entry['directory'],check=True)
        print('Complete actual SDK TU syntax PASS:',relative,'(Native -fno-exceptions preserved)',flush=True)
    entry=next(e for e in commands if e['file'].endswith('/emucap/emucap_rpcs3.cpp'))
    compiler,flags=flags_for(entry)
    includes=['-I'+str(overlay),'-I'+str(overlay/'rpcs3'),'-I'+str(experimental),'-I'+str(adapter/'host')]
    subprocess.run([compiler,*includes,*flags,'-DEMUCAP_RPCS3_FXO_LIFETIME_HOOKS=1','-fexceptions',
        '-O0','-fno-lto','-fsyntax-only',str(experimental/'native_fxo_lifetime.cpp')],
        cwd=entry['directory'],check=True)
    print('Actual out-of-line facade SDK syntax PASS with exceptions; no Native caller-unwind claim',flush=True)
    if evidence:
        for relative in roots:
            target=evidence/'generated'/relative;target.parent.mkdir(parents=True,exist_ok=True)
            shutil.copyfile(overlay/relative,target)
        shutil.copyfile(overlay/'fxo-lifetime-manifest.json',evidence/'fxo-lifetime-manifest.json')
        (evidence/'sdk-inputs.json').write_text(json.dumps(before,indent=2)+'\n')
assert before=={str(p):digest(p) for p in watched},'Native SDK/cache inputs changed'
print('SDK/cache inputs unchanged; no Native object/link/run, full lifetime or all-writer claim',flush=True)
PY
