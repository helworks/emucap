#!/usr/bin/env python3
"""Exercise the production selector on three actual Native objects, no link."""
from pathlib import Path
import ast,hashlib,json,shutil,subprocess,sys
if not Path('/.dockerenv').is_file():raise SystemExit('Docker actual object validation only')
adapter=Path(__file__).resolve().parents[1];builder=adapter/'experimental/check-native.py'
tree=ast.parse(builder.read_text());node=next(n for n in tree.body if isinstance(n,ast.FunctionDef) and n.name=='select_raw_endpoint')
ns={};exec(compile(ast.Module(body=[node],type_ignores=[]),str(builder),'exec'),ns);select=ns['select_raw_endpoint']
nm=shutil.which('llvm-nm-21') or shutil.which('llvm-nm');checks=0;observed=[]
for unit,symbol in [('raw_spu_lease.cpp','try_hold_raw_class'),('sys_spu.cpp','try_lock_limits_v1'),('RawSPUThread.cpp','loader_entries_enrolled_v1')]:
    obj=adapter/'work/scheduler/objects'/(unit+'.o');rows=subprocess.check_output([nm,'--defined-only',str(obj)],text=True).splitlines()
    match=select(rows,symbol);assert match[-2]=='T';checks+=1
    observed.append({'unit':unit,'sha256':hashlib.sha256(obj.read_bytes()).hexdigest(),'symbol':match[-1]})
    local=[line for line in rows if line.split()[-1]!=match[-1]]
    for counterfeit in [local,local+['- W '+match[-1]],local+['- U '+match[-1]],
                        local+['- T _ZN5other'+str(len(symbol))+symbol+'Ev'],rows+['- T '+match[-1]]]:
        try:select(counterfeit,symbol)
        except AssertionError:checks+=1
        else:raise AssertionError('weak/undefined/local/wrong namespace/duplicate accepted: '+symbol)
out=Path(sys.argv[1]);out.write_text(json.dumps({'checks':checks,'objects':observed,'native_link_or_run':False},indent=2)+'\n')
print('Actual Raw object symbol selector',checks,'checks PASS; locals/RTTI/weak/undefined/duplicate rejected')
