#!/usr/bin/env python3
"""Preflight the explicit experimental SPU binary before invoking Native."""
from pathlib import Path
import argparse,hashlib,json,os,sys
import spu_vertical_builder as policy
def digest(path):return hashlib.sha256(Path(path).read_bytes()).hexdigest()
def preflight(binary,binding,environment):
 binary=Path(binary).resolve();receipt=json.loads(Path(binding).read_text())
 selected=receipt.get('native_spu_vertical',{})
 if receipt.get('sdk_only') is not False or selected.get('compiled') is not True or selected.get('mode')!=policy.MODE:
  raise ValueError('SPU requires an actual linked source-bound Native receipt')
 if receipt.get('binary_sha256')!=digest(binary):raise ValueError('SPU binary identity differs from actual linked receipt')
 hooks=selected.get('source_hooks') or {}
 if {x.get('relative') for x in hooks.get('units',[])}!=set(policy.UNITS):
  raise ValueError('SPU actual Native source-hook set incomplete')
 records=receipt.get('compiler_records',[])
 for unit in hooks['units']:
  rows=[r for r in records if Path(r.get('source','')).name==Path(unit['relative']).name]
  if len(rows)!=1 or rows[0].get('source_sha256')!=unit['sha256']:
   raise ValueError('SPU actual Native compiled source binding mismatch: '+unit['relative'])
  eh=[x for x in rows[0].get('command',[]) if x in ('-fexceptions','-fno-exceptions')]
  if not eh or eh[-1]!='-fno-exceptions':raise ValueError('SPU Native source EH flags were changed')
 for name in ('native_scheduler.cpp','native_replay.cpp'):
  rows=[r for r in records if Path(r.get('source','')).name==name]
  if len(rows)!=1:raise ValueError('SPU EH owner defining unit absent/ambiguous')
  eh=[x for x in rows[0].get('command',[]) if x in ('-fexceptions','-fno-exceptions')]
  if not eh or eh[-1]!='-fexceptions':raise ValueError('SPU guard owner is not compiled with EH')
 policy.require_abi(binary)
 if environment.get('EMUCAP_RPCS3_NATIVE_PROFILE')!='static-ppu-spu-v2' or environment.get('EMUCAP_RPCS3_NATIVE_SCHEDULER')!='development-static-ppu':
  raise ValueError('SPU requires the existing actual static-from-birth scheduler profile')
 if 'EMUCAP_RPCS3_NATIVE_SPU_VERTICAL' in environment and environment['EMUCAP_RPCS3_NATIVE_SPU_VERTICAL']!=policy.MODE:
  raise ValueError('invalid SPU runtime mode; no Native process launched')
 return binary
def main():
 parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('--binding',required=True)
 parser.add_argument('binary');parser.add_argument('native_args',nargs=argparse.REMAINDER)
 args=parser.parse_args();binary=preflight(args.binary,args.binding,os.environ)
 os.environ['EMUCAP_RPCS3_NATIVE_SPU_VERTICAL']=policy.MODE
 os.execv(str(binary),[str(binary),*args.native_args])
if __name__=='__main__':
 try:main()
 except (ValueError,OSError,KeyError) as error:raise SystemExit('SPU preflight rejected before Guest: '+str(error))
