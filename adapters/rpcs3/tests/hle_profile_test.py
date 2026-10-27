from pathlib import Path
import importlib.util,tempfile
p=Path(__file__).resolve().parent.parent/'experimental/hle-profile-exec.py'
spec=importlib.util.spec_from_file_location('hle_profile',p);module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
base='Core:\n  PPU Decoder: Interpreter (static)\n  SPU Decoder: Interpreter (static)\n  LLVM Precompilation: false\n  SPU Cache: false\nVideo:\n  Renderer: Null\n'
checks=0
def reject(fn):
 global checks
 try:fn()
 except ValueError:checks+=1;return
 raise AssertionError('invalid HLE profile accepted')
with tempfile.TemporaryDirectory(prefix='rpcs3-hle-profile-') as tmp:
 root=Path(tmp);generation=root/'generation';generation.mkdir();config=generation/'emucap-rpcs3.yml';config.write_text(base)
 module.prepare(['--config',str(config)],generation);text=config.read_text()
 assert '    - "libgcm_sys.sprx:hle"\n' in text and '  SPU Cache: false\n' in text;checks+=2
 reject(lambda:module.prepare(['--config',str(config)],generation))
 reject(lambda:module.prepare([],generation));reject(lambda:module.prepare(['--config'],generation))
 for field in ('PPU Decoder: Interpreter (static)','SPU Decoder: Interpreter (static)','LLVM Precompilation: false','SPU Cache: false'):
  bad=base.replace(field,'invalid');config.write_text(bad);reject(lambda:module.prepare(['--config',str(config)],generation));assert config.read_text()==bad;checks+=1
 outside=root/'emucap-rpcs3.yml';outside.write_text(base);config.unlink();config.symlink_to(outside)
 reject(lambda:module.prepare(['--config',str(config)],generation));assert outside.read_text()==base;checks+=1
 print(checks,'private GCM HLE pre-entry config checks PASS')
