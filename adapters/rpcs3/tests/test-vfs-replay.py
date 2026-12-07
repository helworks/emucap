#!/usr/bin/env python3
"""Actual C++/POSIX component gate; this does not execute Native Guest code."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile

def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()

def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--evidence',type=Path,required=True)
    parser.add_argument('--common',type=Path)
    parser.add_argument('--scheduler',type=Path)
    parser.add_argument('--identity-host',type=Path)
    args=parser.parse_args()
    tests=Path(__file__).resolve().parent
    adapter=tests.parent
    candidate=adapter/'host'
    common=(args.common or adapter.parent/'_common').resolve()
    scheduler=(args.scheduler or adapter/'experimental').resolve()
    identity_host=(args.identity_host or adapter/'host').resolve()
    assert (scheduler/'scheduler.h').is_file(), scheduler
    assert (identity_host/'emucap_rpcs3_replay_identity.h').is_file(), identity_host
    evidence=args.evidence.resolve()
    evidence.mkdir(parents=True,exist_ok=False)
    receipt={'schema':1,'scope':'Linux C++ component, actual POSIX; not Native Guest/FS integration',
             'passed':False,'native_guest':False,'public_full_state':False,
             'compiler':subprocess.check_output(['c++','--version'],text=True),
             'sources':{},'units':[]}
    paths=[Path(__file__).resolve(),*(tests.glob('vfs_replay_*.cpp')),
           *(candidate/name for name in ['emucap_rpcs3_vfs_base.h','emucap_rpcs3_vfs_session.h','emucap_rpcs3_vfs_codec.h']),
           scheduler/'scheduler.h',identity_host/'emucap_rpcs3_replay_identity.h']
    receipt['sources']={str(p):sha(p) for p in sorted(paths)}
    status=0
    try:
        for name,expected,exec_expected in [('base',54,4),('session',74,8),('codec',13,None)]:
            binary=evidence/(name+'-test')
            dep=evidence/(name+'.d')
            command=['c++','-std=c++17','-Wall','-Wextra','-Werror','-MD','-MF',str(dep),
                     '-I'+str(candidate),'-I'+str(identity_host),
                     '-I'+str(scheduler),'-I'+str(common),
                     str(tests/('vfs_replay_'+name+'.cpp')),'-o',str(binary)]
            if name=='session':
                command+=['-Wl,--wrap='+call for call in ('open','pread','close','fstat','fcntl')]
            row={'name':name,'command':command,'compile_returncode':None,'run_returncode':None}
            receipt['units'].append(row)
            build=subprocess.run(command,text=True,stdout=subprocess.PIPE,stderr=subprocess.STDOUT)
            row['compile_returncode']=build.returncode
            (evidence/(name+'-compile.log')).write_text(build.stdout)
            if build.returncode:
                status=1
                continue
            row['binary_sha256']=sha(binary)
            raw=dep.read_text().replace('\\\n',' ')
            # GCC's escaped make paths are interpreted without executing a shell.
            dependencies=shlex.split(raw.split(':',1)[1])
            row['physical_dependencies']={str(Path(p).resolve()):sha(Path(p).resolve())
                                          for p in sorted(set(dependencies))}
            with tempfile.TemporaryDirectory(prefix='emucap-vfs-'+name+'-') as temporary:
                run=subprocess.run([str(binary),temporary] if name!='codec' else [str(binary)],
                                   text=True,stdout=subprocess.PIPE,stderr=subprocess.STDOUT)
            row['run_returncode']=run.returncode
            row['stdout']=run.stdout
            (evidence/(name+'-run.log')).write_text(run.stdout)
            found=re.search(r'VFS '+name+r' checks=(\d+) PASS',run.stdout)
            row['checks']=int(found.group(1)) if found else None
            child=re.search(r'VFS '+name+r' exec checks=(\d+) PASS',run.stdout)
            row['exec_checks']=int(child.group(1)) if child else None
            row['passed']=(run.returncode==0 and row['checks']==expected and
                           (exec_expected is None or row['exec_checks']==exec_expected))
            if not row['passed']:
                status=1
        receipt['source_bindings_unchanged']=all(Path(p).is_file() and sha(p)==h for p,h in receipt['sources'].items())
        receipt['physical_bindings_unchanged']=all(Path(p).is_file() and sha(p)==h
            for row in receipt['units'] for p,h in row.get('physical_dependencies',{}).items())
        receipt['passed']=(status==0 and receipt['source_bindings_unchanged'] and receipt['physical_bindings_unchanged']
                           and len(receipt['units'])==3 and all(r.get('passed') for r in receipt['units']))
    finally:
        (evidence/'receipt.json').write_text(json.dumps(receipt,sort_keys=True,indent=2)+'\n')
    print(json.dumps({'passed':receipt['passed'],'units':[
        {k:r.get(k) for k in ('name','passed','checks','exec_checks','compile_returncode','run_returncode')}
        for r in receipt['units']],'receipt':str(evidence/'receipt.json')}))
    return 0 if receipt['passed'] else 1

if __name__=='__main__':
    sys.exit(main())
