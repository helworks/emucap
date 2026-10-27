from pathlib import Path
import importlib.util,tempfile
import sys,hashlib
from os import link

adapter=Path(__file__).resolve().parent.parent
sys.path.insert(0,str(adapter/'experimental'))
spec=importlib.util.spec_from_file_location('static_profile',adapter/'experimental/static-profile-exec.py')
module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
spec=importlib.util.spec_from_file_location('static_hooks',adapter/'experimental/apply-static-profile-hooks.py')
hooks=importlib.util.module_from_spec(spec);spec.loader.exec_module(hooks)
checks=0
base='Core:\n  PPU Decoder: Interpreter (static)\n  SPU Decoder: Interpreter (static)\nVideo:\n  Renderer: Null\n'
def reject(fn):
    global checks
    try:fn()
    except ValueError:checks+=1;return
    raise AssertionError('invalid private configuration accepted')
def reject_recipe(fn):
    global checks
    try:fn()
    except (SystemExit,OSError):checks+=1;return
    raise AssertionError('unsafe overlay recipe accepted')
with tempfile.TemporaryDirectory(prefix='rpcs3-static-profile-') as tmp:
    root=Path(tmp);generation=root/'generation';generation.mkdir();config=generation/'emucap-rpcs3.yml'
    config.write_text(base);module.prepare(['--no-gui','--config',str(config),'guest.elf'],generation)
    text=config.read_text()
    assert '  LLVM Precompilation: false\n' in text and 'Video:\n  Renderer: Null\n' in text;checks+=2
    assert '  SPU Cache: false\n' in text;checks+=1
    reject(lambda:module.prepare(['--config',str(config)],generation))
    reject(lambda:module.prepare([],generation))
    reject(lambda:module.prepare(['--config'],generation))
    reject(lambda:module.prepare(['--config',str(config),'--config',str(config)],generation))
    for bad in (base.replace('SPU Decoder: Interpreter (static)','SPU Decoder: Recompiler (LLVM)'),base+'Core:\n',base.replace('Core:\n','')):
        config.write_text(bad);reject(lambda:module.prepare(['--config',str(config)],generation));assert config.read_text()==bad;checks+=1
    outside=root/'emucap-rpcs3.yml';outside.write_text(base)
    reject(lambda:module.prepare(['--config',str(outside)],generation))
    config.unlink();config.symlink_to(outside)
    reject(lambda:module.prepare(['--config',str(config)],generation))
    overlay=root/'overlay';source=adapter/'work/rpcs3'
    source_file=source/'rpcs3/Emu/System.cpp';source_hash=hashlib.sha256(source_file.read_bytes()).hexdigest()
    hooks.apply(source,overlay);path=overlay/'rpcs3/Emu/System.cpp';first=path.read_bytes()
    hooks.apply(source,overlay);assert path.read_bytes()==first;checks+=1
    native=path.read_text();assert native.count('EMUCAP_STATIC_PROFILE_SEAL')==1;checks+=1
    assert native.index('EMUCAP_STATIC_RESTORE_REJECT')<native.index('const auto header = m_ar->try_read<savestate_header>()');checks+=1
    directory=native.index('EMUCAP_STATIC_DIRECTORY_REJECT')
    assert directory<native.index('// Force LLVM recompiler',directory);checks+=1
    assert directory<native.index('m_state = system_state::ready',directory);checks+=1
    # Preserve independently appended reader bodies while composing the recipe.
    path.write_text(native+'\n// retained foreign reader\n');hooks.apply(source,overlay)
    assert path.read_text().endswith('// retained foreign reader\n');checks+=1
    stable=path.read_text();bad=stable.replace(hooks.DIRECTORY,'\t\tif (false)\n\t\t{',1)
    path.write_text(bad);reject_recipe(lambda:hooks.apply(source,overlay));assert path.read_text()==bad;checks+=1
    path.write_text(stable)
    reject_recipe(lambda:hooks.apply(source,adapter/'work/profile-invalid-root'))
    reject_recipe(lambda:hooks.apply(source,source))
    canary=root/'outside';canary.mkdir();target=canary/'System.cpp';target.write_text(native);before_target=target.read_bytes()
    leaf=root/'leaf';(leaf/'rpcs3/Emu').mkdir(parents=True);(leaf/'rpcs3/Emu/System.cpp').symlink_to(target)
    reject_recipe(lambda:hooks.apply(source,leaf));assert target.read_bytes()==before_target;checks+=1
    parent=root/'parent';(parent/'rpcs3').mkdir(parents=True);(parent/'rpcs3/Emu').symlink_to(canary,target_is_directory=True)
    reject_recipe(lambda:hooks.apply(source,parent));assert target.read_bytes()==before_target;checks+=1
    from overlay_files import TemporaryOverlay
    import overlay_files
    batch=root/'batch';batch.mkdir();(batch/'first').write_text('unchanged');(batch/'last').symlink_to(target)
    reject_recipe(lambda:TemporaryOverlay(batch).commit({'first':'changed','last':'unsafe'}))
    assert (batch/'first').read_text()=='unchanged' and target.read_bytes()==before_target;checks+=1
    hard=root/'hard';hard.mkdir();link(target,hard/'System.cpp')
    reject_recipe(lambda:TemporaryOverlay(hard).commit({'System.cpp':'unsafe'}))
    assert target.read_bytes()==before_target;checks+=1
    race=root/'race';race.mkdir();(race/'System.cpp').write_text('original')
    replace=overlay_files.os.replace
    def swap_before_replace(*args,**kwargs):
        race.rename(root/'anchored');race.symlink_to(canary,target_is_directory=True)
        return replace(*args,**kwargs)
    try:
        overlay_files.os.replace=swap_before_replace
        TemporaryOverlay(race).commit({'System.cpp':'anchored write'})
    finally:overlay_files.os.replace=replace
    assert (root/'anchored/System.cpp').read_text()=='anchored write' and target.read_bytes()==before_target;checks+=1
    assert hashlib.sha256(source_file.read_bytes()).hexdigest()==source_hash;checks+=1
    if __name__=='__main__' and '--native' in __import__('sys').argv:
        import json,shlex,subprocess
        build=source/'build-emucap';commands=json.loads((build/'compile_commands.json').read_text())
        for unit,suffix in ((adapter/'experimental/native_profile.cpp','/emucap/emucap_rpcs3.cpp'),(path,'/System.cpp')):
            entry=next(x for x in commands if x['file'].endswith(suffix));args=shlex.split(entry['command'])
            for flag in ('-o','-c'):
                index=args.index(flag);del args[index:index+2]
            args[1:1]=['-I'+str(adapter/'experimental'),'-I'+str(adapter/'host'),'-iquote',str(Path(entry['file']).parent)]
            args+=['-fsyntax-only',str(unit)]
            subprocess.run(args,cwd=entry['directory'],check=True);checks+=1
            print('actual SDK syntax PASS',unit.name,flush=True)
print('private static profile configuration/recipe',checks,'checks PASS')
