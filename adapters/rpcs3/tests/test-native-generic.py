#!/usr/bin/env python3
"""Test selected Native CPU admission with the real portable scheduler.
Default: ASan/UBSan guard + rejected mutants; --native: existing SDK syntax only.
No guest execution, link, or physical Native all-writer exclusion is claimed.
"""
from pathlib import Path
import argparse, hashlib, importlib.util, re, shlex, subprocess, tempfile

def selected(adapter):
    spec=importlib.util.spec_from_file_location('native_generic_selected',adapter/'experimental/mcp_owned_builder.py')
    module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
    return {**module._scan(adapter),**module._scan(adapter/'experimental/mcp_owned')}

def function(source,signature):
    start=source.index(signature);brace=source.index('{',start);depth=1;end=brace+1
    while depth:
        depth+=(source[end]=='{')-(source[end]=='}');end+=1
    return source[start:end]

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--adapter',type=Path,default=Path(__file__).resolve().parents[1])
    parser.add_argument('--native',action='store_true')
    args=parser.parse_args();adapter=args.adapter.resolve();here=Path(__file__).resolve().parent
    files=selected(adapter);key='experimental/native_boundary.cpp'
    origin,raw,_=files[key]
    source=raw.decode();actual=function(source,'static bool supported_source(')
    # Assert the selected public CPU overloads actually call the tested guard.
    for name in ('visit','visit_wait'):
        body=function(source,'bool '+name+'(cpu_thread&')
        if 'supported_source(source,error)&&visit_impl' not in body:
            raise RuntimeError('selected '+name+' bypassed generic source guard')
    print('selected guard:',origin,hashlib.sha256(raw).hexdigest(),flush=True)
    fixture=(here/'native_generic_guard.cpp').read_text()
    with tempfile.TemporaryDirectory(prefix='emucap-native-generic-') as tmp:
        tmp=Path(tmp)
        def run(name,body,expected):
            path=tmp/(name+'.cpp');path.write_text(fixture.replace('// ACTUAL_SOURCE_GUARD',body))
            binary=tmp/name
            subprocess.run(['c++','-std=c++20','-pthread','-Wall','-Wextra','-Werror',
                '-fsanitize=address,undefined','-fno-sanitize-recover=all',
                '-I',str(adapter/'experimental'),str(path),'-o',str(binary)],check=True)
            result=subprocess.run([str(binary)],capture_output=True,text=True)
            print(name,result.stdout.strip() or result.stderr.strip(),flush=True)
            if result.returncode!=expected:
                raise RuntimeError((name,result.returncode,result.stdout,result.stderr))
        run('actual',actual,0)
        old='if(!native_scheduler::physical_owner(source.id))'
        if actual.count(old)!=1:raise RuntimeError('physical-owner seam changed')
        run('missing_physical_owner',actual.replace(old,'if(false)'),1)
        old='if(kind!=thread_class::ppu && kind!=thread_class::spu)'
        if actual.count(old)!=1:raise RuntimeError('Native-kind seam changed')
        run('missing_native_kind',actual.replace(old,'if(false && kind!=thread_class::ppu)'),1)
        if args.native:
            native=adapter/'work/rpcs3';build=native/'build-emucap'
            ninja=(build/'build.ninja').read_text()
            block=ninja.split('build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/Cell/SPUThread.cpp.o: ',1)[1].split(chr(10)*2,1)[0]
            opts=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',block,re.M))
            compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
            headers=tmp/'Emu/emucap';headers.mkdir(parents=True)
            for name,(_,data,_) in files.items():
                if Path(name).suffix=='.h':
                    (headers/Path(name).name).write_text(data.decode().replace('../host/',''))
            for name in ('native_boundary.cpp','native_replay.cpp'):
                (headers/name).write_text(files['experimental/'+name][1].decode().replace('../host/',''))
            (headers/'api.cpp').write_bytes((here/'native_generic_api.cpp').read_bytes())
            flags=['-I'+str(headers),'-I'+str(tmp),'-I'+str(adapter.parent/'_common')]
            for key in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(opts[key])
            flags+=['-O0','-fno-lto','-fexceptions','-Wno-old-style-cast']
            for name in ('native_boundary.cpp','native_replay.cpp','api.cpp'):
                subprocess.run([compiler,*flags,'-fsyntax-only',str(headers/name)],cwd=build,check=True)
            print('PASS selected Native 2 TU syntax + PPU/CPU API types; no link/runtime claim',flush=True)
    print('PASS generic guard: actual Core + physical/kind mutant rejection',flush=True)

if __name__=='__main__':main()
