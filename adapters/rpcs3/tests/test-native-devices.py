#!/usr/bin/env python3
"""Generic Native device source guard and optional real-SDK syntax checks.
Requires repository test-native-generic.py/native_generic_guard.cpp in this folder.
No SPU execution, physical exclusion, guest progress, or general support claim.
"""
from pathlib import Path
import argparse, ast, importlib.util, re, shlex, subprocess, tempfile

def main():
    here=Path(__file__).resolve().parent
    spec=importlib.util.spec_from_file_location('generic_tests',here/'test-native-generic.py')
    generic=importlib.util.module_from_spec(spec);spec.loader.exec_module(generic)
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--adapter',type=Path,default=here.parent)
    parser.add_argument('--candidate',type=Path,help='optional isolated experimental delta')
    parser.add_argument('--native',action='store_true')
    args=parser.parse_args();adapter=args.adapter.resolve()
    files=generic.selected(adapter)
    if args.candidate:
        for path in args.candidate.glob('*'):
            if path.suffix in ('.h','.cpp'):files['experimental/'+path.name]=(path,path.read_bytes(),0o644)
    header=files['experimental/native_cpu_source.h'][1].decode()
    actual=generic.function(header,'inline bool valid(')
    actual+='\nstatic bool supported_source(cpu_thread&source,std::string&error){return valid(source,error);}'
    # Verify selected generic public wrappers call admission before shared bodies.
    for filename,names in [('native_vblank.cpp',('synchronize','deliver')),
        ('native_rsx_turn.cpp',('prepare','deliver')),('native_hle_commands.cpp',('synchronize',))]:
        source=files['experimental/'+filename][1].decode()
        for name in names:
            body=generic.function(source,'bool '+name+'(cpu_thread&')
            if 'native_cpu_source::valid(source,error)&&' not in body:
                raise RuntimeError(filename+': '+name+' bypassed actual-source admission')
    fixture=(here/'native_generic_guard.cpp').read_text()
    with tempfile.TemporaryDirectory(prefix='emucap-native-devices-') as directory:
        tmp=Path(directory)
        def run(name,body,expected):
            path=tmp/(name+'.cpp');path.write_text(fixture.replace('// ACTUAL_SOURCE_GUARD',body))
            binary=tmp/name
            subprocess.run(['c++','-std=c++20','-pthread','-Wall','-Wextra','-Werror',
                '-fsanitize=address,undefined','-fno-sanitize-recover=all','-I',str(adapter/'experimental'),
                str(path),'-o',str(binary)],check=True)
            result=subprocess.run([str(binary)],capture_output=True,text=True)
            print(name,result.stdout.strip() or result.stderr.strip(),flush=True)
            if result.returncode!=expected:raise RuntimeError((name,result.returncode,result.stdout,result.stderr))
        run('device_actual',actual,0)
        old='if(!native_scheduler::physical_owner(source.id))'
        if actual.count(old)!=1:raise RuntimeError('physical owner seam changed')
        run('device_missing_owner',actual.replace(old,'if(false)'),1)
        old='if(kind!=thread_class::ppu&&kind!=thread_class::spu)'
        if actual.count(old)!=1:raise RuntimeError('Native kind seam changed')
        run('device_missing_kind',actual.replace(old,'if(false && kind!=thread_class::ppu)'),1)
        if args.native:
            native=adapter/'work/rpcs3';build=native/'build-emucap'
            subprocess.run(['python3',str(adapter/'experimental/apply-ppu-state-hooks.py'),str(native),str(tmp)],check=True)
            # Reuse the exact existing RSX pure-peek observer hunk, not runtime hooks.
            tree=ast.parse((adapter/'experimental/apply-rsx-turn-hooks.py').read_text())
            edits=[node for node in ast.walk(tree) if isinstance(node,ast.Call) and isinstance(node.func,ast.Name) and node.func.id=='edit' and len(node.args)==3 and isinstance(node.args[2],ast.BinOp) and isinstance(node.args[2].left,ast.Constant) and 'thread_state emucap_peek_state()' in str(node.args[2].left.value)]
            if len(edits)!=1:raise RuntimeError('existing RSX observer hook ambiguous')
            original=(native/'Utilities/Thread.h').read_text();anchor='\t// Get thread id\n'
            if original.count(anchor)!=1:raise RuntimeError('Native Thread observer seam changed')
            thread=tmp/'Utilities/Thread.h';thread.parent.mkdir(exist_ok=True)
            thread.write_text(original.replace(anchor,edits[0].args[2].left.value+anchor,1))
            (tmp/'rpcs3').mkdir()
            ninja=(build/'build.ninja').read_text()
            block=ninja.split('build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/Cell/SPUThread.cpp.o: ',1)[1].split(chr(10)*2,1)[0]
            opts=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',block,re.M))
            compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
            checks=['native_boundary.cpp','native_replay.cpp','native_vblank.cpp',
                'native_hle_commands.cpp','native_rsx_turn.cpp','native_scheduler.cpp']
            headers=tmp/'Emu/emucap';headers.mkdir(parents=True)
            for name,(_,data,_) in files.items():
                if Path(name).suffix=='.h' or name in ['experimental/'+x for x in checks]:
                    (headers/Path(name).name).write_text(data.decode().replace('../host/',''))
            (headers/'api.cpp').write_bytes((here/'native_device_api.cpp').read_bytes())
            flags=['-I'+str(headers),'-I'+str(tmp/'rpcs3'),'-I'+str(tmp),'-I'+str(adapter.parent/'_common')]
            for key in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(opts[key])
            flags+=['-O0','-fno-lto','-fexceptions','-Wno-old-style-cast']
            for name in checks+['api.cpp']:
                subprocess.run([compiler,*flags,'-fsyntax-only',str(headers/name)],cwd=build,check=True)
            print('PASS selected Native 6 TU syntax + preserved/generic device API types; no link/runtime proof',flush=True)
    print('PASS device admission: actual Core + rejected owner/kind mutants + selected wrapper guards',flush=True)

if __name__=='__main__':main()
