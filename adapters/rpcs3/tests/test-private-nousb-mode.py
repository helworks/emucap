#!/usr/bin/env python3
from pathlib import Path
import os,subprocess,tempfile
HERE=Path(__file__).resolve().parent;EXP=HERE.parent/'experimental'
if not Path('/.dockerenv').is_file():raise SystemExit('Docker runner required')
with tempfile.TemporaryDirectory(prefix='private-nousb-mode.') as temporary:
    binary=Path(temporary)/'mode'
    subprocess.run(['clang++','-std=c++20','-Wall','-Wextra','-Werror','-I'+str(EXP),
        str(HERE/'private_nousb_mode_test.cpp'),str(EXP/'private_nousb.cpp'),'-o',str(binary)],check=True)
    for mode,expected in [(None,False),('digital-v1',False),('digital-nousb-v1',True)]:
        env=dict(os.environ);env.pop('EMUCAP_RPCS3_PRIVATE_INPUT',None)
        if mode is not None:env['EMUCAP_RPCS3_PRIVATE_INPUT']=mode
        subprocess.run([str(binary),str(int(expected))],env=env,check=True)
    for mode in ['', 'digital-nousb-v2','digital-nousb-v1 ']:
        result=subprocess.run([str(binary),'0'],env=dict(os.environ,EMUCAP_RPCS3_PRIVATE_INPUT=mode),capture_output=True,text=True)
        assert result.returncode!=0 and 'unknown input mode before effect' in result.stderr
print('NoUSB actual rejection-only mode helper: 6 fresh-process checks PASS; no Native proof')
