#!/usr/bin/env python3
"""Select RPCS3's existing libgcm HLE loader policy before native process entry."""
from pathlib import Path
import os,sys

def prepare(argv,generation):
    if argv.count('--config')!=1:raise ValueError('HLE profile requires one generated config')
    index=argv.index('--config')+1
    if index>=len(argv):raise ValueError('HLE profile config is missing')
    path=Path(argv[index]).resolve();root=Path(generation).resolve()
    if not path.is_relative_to(root) or path.name!='emucap-rpcs3.yml':
        raise ValueError('HLE profile only edits its generated private config')
    text=path.read_text()
    required=('Core:\n','  PPU Decoder: Interpreter (static)\n','  SPU Decoder: Interpreter (static)\n',
              '  LLVM Precompilation: false\n','  SPU Cache: false\n')
    if any(text.count(field)!=1 for field in required) or 'Libraries Control:' in text:
        raise ValueError('HLE profile requires sealed static preparation and no library override')
    path.write_text(text.replace('Core:\n','Core:\n  Libraries Control:\n    - "libgcm_sys.sprx:hle"\n',1))

if __name__=='__main__':
    prepare(sys.argv[1:],os.environ['EMUCAP_GENERATION_HOME'])
    executable=os.environ['EMUCAP_RPCS3_HLE_NATIVE_EXE']
    if Path(executable).resolve()==Path(__file__).resolve():raise SystemExit('recursive HLE profile executable')
    os.execv(executable,[executable,*sys.argv[1:]])
