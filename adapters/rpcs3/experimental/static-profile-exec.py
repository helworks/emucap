#!/usr/bin/env python3
"""Finalize only the newly generated private YAML before actual process entry."""
from pathlib import Path
import os,sys
def prepare(argv,generation):
    if argv.count('--config')!=1:raise ValueError('private static profile requires one generated configuration')
    index=argv.index('--config')+1
    if index>=len(argv):raise ValueError('private static profile configuration is missing')
    path=Path(argv[index]).resolve();root=Path(generation).resolve()
    if not path.is_relative_to(root) or path.name!='emucap-rpcs3.yml':
        raise ValueError('private static profile can only edit its generated runtime configuration')
    text=path.read_text()
    if text.count('Core:\n')!=1 or text.count('  PPU Decoder: Interpreter (static)\n')!=1 or text.count('  SPU Decoder: Interpreter (static)\n')!=1:
        raise ValueError('private static profile requires the generated static PPU/SPU selectors')
    fields=('LLVM Precompilation','SPU Cache','PPU Profiler','SPU Profiler','PPU Debug','SPU Debug','PPU Calling History')
    extra=''.join('  '+key+': false\n' for key in fields)
    if any('  '+key+':' in text for key in fields):
        raise ValueError('private generated configuration already has a conflicting policy field')
    path.write_text(text.replace('Core:\n','Core:\n'+extra,1))
if __name__=='__main__':
    prepare(sys.argv[1:],os.environ['EMUCAP_GENERATION_HOME'])
    executable=os.environ['EMUCAP_RPCS3_PROFILE_NATIVE_EXE']
    if Path(executable).resolve()==Path(__file__).resolve():raise SystemExit('recursive private profile executable')
    os.execv(executable,[executable,*sys.argv[1:]])
