#!/bin/bash
# Typed real SDK syntax only; private headers, no Native build/cache writes.
set -euo pipefail
test -f /.dockerenv
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
python3 -B - "$HERE" "${1:-}" "${2:-}" <<'PY'
from pathlib import Path
import hashlib,importlib.util,json,shlex,shutil,subprocess,sys,tempfile
here=Path(sys.argv[1]);adapter=here.parent;source=adapter/'work/rpcs3';exp=adapter/'experimental'
build=source/'build-emucap';commands=json.loads((build/'compile_commands.json').read_text())
sys.dont_write_bytecode=True;sys.path.insert(0,str(exp))
spec=importlib.util.spec_from_file_location('input_recipe',exp/'apply-native-input-hooks.py')
recipe=importlib.util.module_from_spec(spec);spec.loader.exec_module(recipe)
watched=[build/'compile_commands.json',*(source/p for p in recipe.TARGETS),
    source/'rpcs3/Emu/Io/pad_types.h',source/'rpcs3/Emu/Io/ps_move_data.h',
    source/'Utilities/Thread.h',source/'Utilities/Thread.cpp']
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
before={str(p):sha(p) for p in watched}
only=Path(sys.argv[3]) if sys.argv[3] else None
evidence=Path(sys.argv[2]) if sys.argv[2] else None
if evidence:evidence.mkdir(parents=True,exist_ok=False)
with tempfile.TemporaryDirectory(prefix='rpcs3-private-pad-sdk-') as td:
    overlay=Path(td)
    for root in ('Utilities','rpcs3'):
        for original in (source/root).rglob('*'):
            if not original.is_file() or original.suffix not in ('.h','.hpp','.inl'):continue
            target=overlay/original.relative_to(source);target.parent.mkdir(parents=True,exist_ok=True)
            shutil.copyfile(original,target)
    recipe.apply(source,overlay)
    def compile_syntax(entry,path):
        raw=shlex.split(entry['command']);compiler=raw.pop(0);flags=[];i=0
        while i<len(raw):
            flag=raw[i]
            if flag in ('-o','-c','-MF','-MT','-MQ'):i+=2;continue
            if flag in ('-MD','-MMD') or flag.startswith('@'):i+=1;continue
            flags.append(flag);i+=1
        includes=['-I'+str(overlay),'-I'+str(overlay/'rpcs3'),'-I'+str(exp),'-I'+str(adapter/'host')]
        for root in (path.parent,overlay/'rpcs3',overlay,source/'emucap'):
            includes+=['-iquote',str(root)]
        subprocess.run([compiler,*includes,*flags,'-DEMUCAP_RPCS3_PRIVATE_INPUT=1','-O0','-fno-lto',
            '-fsyntax-only',str(path)],cwd=entry['directory'],check=True)
    entry=next(e for e in commands if e['file'].endswith('/emucap/emucap_rpcs3.cpp'))
    if only is None or only==Path('experimental/native_input_profile.cpp'):
        compile_syntax(entry,exp/'native_input_profile.cpp')
        print('Native Pad/thread/gyro/metadata readers + private profile SDK syntax PASS (not linked/run)',flush=True)
    for relative in recipe.TARGETS:
        if relative.suffix!='.cpp' or (only is not None and relative!=only):continue
        entry=next(e for e in commands if Path(e['file'])==source/relative)
        compile_syntax(entry,overlay/relative)
        print('Complete actual Native TU syntax PASS:',relative,flush=True)
    if evidence:
        (evidence/'sdk-inputs.json').write_text(json.dumps(before,indent=2)+'\n')
        (evidence/'profile-source-sha256.txt').write_text(sha(exp/'native_input_profile.cpp')+'\n')
        for relative in (*recipe.TARGETS,recipe.MANIFEST):
            target=evidence/'generated'/relative;target.parent.mkdir(parents=True,exist_ok=True)
            shutil.copyfile(overlay/relative,target)
assert before=={str(p):sha(p) for p in watched},'SDK/cache changed'
print('SDK/cache inputs unchanged; capture admission remains unsupported',flush=True)
PY
