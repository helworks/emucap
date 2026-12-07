#!/usr/bin/env python3
"""Exercise actual builder cache statements with tiny real EH/NoEH objects."""
from pathlib import Path
import ast,hashlib,json,subprocess,tempfile,textwrap
root=Path(__file__).resolve().parents[1]
source=(root/'experimental/check-native.py').read_text()
tree=ast.parse(source)
function=next(n for n in tree.body if isinstance(n,ast.FunctionDef) and n.name=='spu_cached_compile_command')
ns={'Path':Path,'json':json};exec(compile(ast.Module(body=[function],type_ignores=[]),'<actual-cache-function>','exec'),ns)
start=source.index('        reuse = False\n')
end=source.index('        if reuse and not syntax_sdk:',start)
selection=textwrap.dedent(source[start:end])
start=source.index('        metadata_value=')
end=source.index('\n        if record_build:',start)
store=textwrap.dedent(source[start:end])
reuse_if=next(n for n in ast.walk(tree) if isinstance(n,ast.If) and ast.unparse(n.test)=='reuse and (not syntax_sdk)')
append=next(n for n in ast.walk(reuse_if) if isinstance(n,ast.Call) and isinstance(n.func,ast.Attribute) and ast.unparse(n.func)=='private_records.append')
record=compile(ast.Expression(body=append.args[0]),'<actual-reused-receipt>','eval')
checks=0;rows=[]
def check(v):
 global checks
 assert v;checks+=1
with tempfile.TemporaryDirectory(prefix='spu-effective-cache-') as tmp:
 tmp=Path(tmp)
 for eh in (False,True):
  unit=tmp/('eh.cpp' if eh else 'noeh.cpp');unit.write_text('int fixture(){return 17;}\n')
  out=tmp/(unit.stem+'.o');metadata=tmp/(unit.stem+'.json')
  args=['c++','-std=c++20','-fexceptions' if eh else '-fno-exceptions','-c',str(unit),'-o',str(out)]
  subprocess.run(args,check=True)
  legacy={'signature':'same','headers':{},'overlay_headers':{}}
  environment=dict(ns,output=out,metadata=metadata,signature='same',generated={},digest=lambda p:hashlib.sha256(p.read_bytes()).hexdigest(),
   native_spu_vertical=True,overlay=tmp,root=tmp,source=unit,args=args,headers_used={},overlays_used={},
   entry={'command':'ORIGINAL COMPILER STRING MUST NOT BE ACCEPTED'})
  for command in (None,'c++ -fno-exceptions original.cpp',[]):
   value=dict(legacy)
   if command is not None:value['native_spu_compile_command']=command
   metadata.write_text(json.dumps(value));exec(selection,environment)
   check(environment['reuse'] is False)
  # Same old metadata remains reusable when the opt-in is absent.
  environment['native_spu_vertical']=False;metadata.write_text(json.dumps(legacy));exec(selection,environment);check(environment['reuse'] is True)
  environment['native_spu_vertical']=True;exec(selection,environment);check(environment['reuse'] is False)
  # Actual cache store statements after a real replacement compilation.
  subprocess.run(args,check=True);exec(store,environment);exec(selection,environment);check(environment['reuse'] is True)
  receipt=eval(record,environment)
  wanted=[x.replace(str(tmp),'$PRIVATE_OVERLAY') for x in args]
  check(receipt['command']==wanted)
  check([x for x in receipt['command'] if x in ('-fexceptions','-fno-exceptions')][-1]==('-fexceptions' if eh else '-fno-exceptions'))
  check(receipt['metadata']==json.loads(metadata.read_text()))
  check(receipt['object_sha256']==hashlib.sha256(out.read_bytes()).hexdigest())
  rows.append({'eh':eh,'actual_command':args,'receipt_command':receipt['command'],'metadata_sha256':hashlib.sha256(metadata.read_bytes()).hexdigest()})
print('PASS',checks,'actual SPU builder cache checks; old metadata recompiles, effective EH list reused, default unchanged')
print(json.dumps(rows,indent=2))
