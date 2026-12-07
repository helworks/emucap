#!/usr/bin/env python3
"""Compile and test actual extracted VFS build/preflight/policy functions.
This gate does not execute a Native Guest or certify a full Native link.
"""
import argparse
import ast
import hashlib
import json
import os
from pathlib import Path
import subprocess

def digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()

def function(text, signature):
    begin=text.index(signature)
    brace=text.index('{',begin)
    depth=1;at=brace+1
    # Selected functions have no braces in strings/comments. Source binding is
    # recorded and the complete actual bodies, rather than substitutes, compile.
    while depth:
        if text[at]=='{':depth+=1
        elif text[at]=='}':depth-=1
        at+=1
    return text[begin:at],begin,at

def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--adapter',type=Path,default=Path(__file__).resolve().parent.parent)
    parser.add_argument('--evidence',type=Path,required=True)
    args=parser.parse_args()
    adapter=args.adapter.resolve();out=args.evidence.resolve();out.mkdir(parents=True,exist_ok=False)
    builder=adapter/'experimental/check-native.py'
    default=adapter/'host/emucap_rpcs3.cpp'
    owned=adapter/'experimental/mcp_owned/host/emucap_rpcs3.cpp'
    native=adapter/'experimental/mcp_owned/experimental/native_vfs.cpp'
    paths=[Path(__file__).resolve(),builder,default,owned,native]
    receipt={'schema':1,'scope':'actual extracted policy functions; no Native Guest/full link',
             'passed':False,'native_guest':False,'public_state':False,
             'sources':{str(p):digest(p) for p in paths},'extractions':[],'commands':[],'runs':[]}
    checks=0
    def check(value,why):
        nonlocal checks
        checks+=1
        if not value:raise AssertionError(why)
    def execute(binary,env,expected):
        result=subprocess.run([str(binary)],env=env,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True)
        receipt['runs'].append({'binary':str(binary),'returncode':result.returncode,'expected':expected,'output':result.stdout})
        check(result.returncode==expected,'actual extracted function result differs')
    def compile_unit(name,text,flags=()):
        source=out/(name+'.cpp');binary=out/name;source.write_text(text)
        command=['c++','-std=c++17','-Wall','-Wextra','-Werror',*flags,str(source),'-Wl,--no-undefined','-o',str(binary)]
        result=subprocess.run(command,text=True,stdout=subprocess.PIPE,stderr=subprocess.STDOUT)
        receipt['commands'].append({'command':command,'returncode':result.returncode,'output':result.stdout,'source_sha256':digest(source)})
        if result.returncode:raise RuntimeError(result.stdout)
        receipt['commands'][-1]['binary_sha256']=digest(binary)
        return binary
    try:
        tree=ast.parse(builder.read_text())
        node=next(node for node in tree.body if isinstance(node,ast.FunctionDef) and node.name=='native_vfs_plan')
        space={};exec(compile(ast.Module(body=[node],type_ignores=[]),str(builder),'exec'),space)
        plan=space['native_vfs_plan']
        check(not plan([])['enabled'],'off plan changed')
        for argv in [['--native-vfs-sdk'],['--native-vfs'],['--native-vfs','--native-mcp']]:
            try:plan(argv)
            except ValueError:check(True,'negative selected flags')
            else:check(False,'incomplete flags accepted')
        flags=['--native-vfs','--native-mcp','--static-profile','--fxo-lifetime',
               '--private-input','--rsx-turns','--cold-controller','--private-nousb']
        check(plan(flags)['enabled'],'full actual selected plan rejected')
        check(plan(flags+['--native-vfs-sdk'])['sdk_only'],'actual SDK plan rejected')
        sections=[]
        for source in [default,owned]:
            text=source.read_text()
            start=text.index('// EMUCAP_VFS_BUILD_PREFLIGHT_V1_BEGIN')
            stop=text.index('// EMUCAP_VFS_BUILD_PREFLIGHT_V1_END',start)+len('// EMUCAP_VFS_BUILD_PREFLIGHT_V1_END')
            sections.append(text[start:stop])
            receipt['extractions'].append({'path':str(source),'start':start,'stop':stop,
                                          'sha256':hashlib.sha256(sections[-1].encode()).hexdigest()})
        check(sections[0]==sections[1],'flat/owned preflight differ')
        clean={key:value for key,value in os.environ.items()
               if key not in ['EMUCAP_RPCS3_VFS_PROFILE','EMUCAP_RPCS3_VFS_BASE','EMUCAP_RPCS3_VFS_HANDOFF']}
        for enabled in [False,True]:
            text='#include <cstdlib>\n#include <stdexcept>\n'+sections[0]+'''
int main(){try{emucap_rpcs3_check_vfs_build_v1();return emucap_rpcs3_vfs_build_v1()?10:0;}catch(const std::exception&){return 23;}}
'''
            binary=compile_unit('preflight-on' if enabled else 'preflight-off',text,
                                ['-DEMUCAP_RPCS3_NATIVE_VFS_V1=1'] if enabled else [])
            execute(binary,clean,10 if enabled else 0)
            for key,value in [('EMUCAP_RPCS3_VFS_PROFILE','sealed-readonly-direct-v1'),
                              ('EMUCAP_RPCS3_VFS_PROFILE',''),('EMUCAP_RPCS3_VFS_BASE','base'),
                              ('EMUCAP_RPCS3_VFS_HANDOFF','fd')]:
                execute(binary,{**clean,key:value},10 if enabled else 23)
            undefined=subprocess.check_output(['nm','-u',str(binary)],text=True)
            check('native_vfs' not in undefined,'default preflight unexpectedly needs optional module')
        text=native.read_text();extracted=[]
        for signature in ['[[noreturn]] void reject(','bool requested()','bool allowed_syscall(']:
            body,start,stop=function(text,signature);extracted.append(body)
            receipt['extractions'].append({'path':str(native),'signature':signature,'start':start,'stop':stop,
                                          'sha256':hashlib.sha256(body.encode()).hexdigest()})
        policy='#include <cstdlib>\n#include <cstdint>\n#include <cstring>\n#include <stdexcept>\n'+'\n'.join(extracted)+'''
int main(){
 try{
  const bool on=requested();
  for(uint64_t code=0;code<1025;++code){
   const bool expected=!on||code==3||code==41||code==801||code==802||code==804;
   if(allowed_syscall(code)!=expected)return 31;
  }
  return on?10:0;
 }catch(const std::exception&){return 23;}
}
'''
        binary=compile_unit('actual-policy',policy)
        execute(binary,clean,0)
        execute(binary,{**clean,'EMUCAP_RPCS3_VFS_PROFILE':'sealed-readonly-direct-v1'},10)
        execute(binary,{**clean,'EMUCAP_RPCS3_VFS_PROFILE':'unknown'},23)
        execute(binary,{**clean,'EMUCAP_RPCS3_VFS_PROFILE':''},23)
        execute(binary,{**clean,'EMUCAP_RPCS3_VFS_BASE':'base'},23)
        execute(binary,{**clean,'EMUCAP_RPCS3_VFS_HANDOFF':'fd'},23)
        check(all(digest(path)==value for path,value in receipt['sources'].items()),'actual source changed')
        receipt['passed']=True
    finally:
        receipt['checks']=checks
        (out/'receipt.json').write_text(json.dumps(receipt,sort_keys=True,indent=2)+'\n')
    print(json.dumps({'passed':receipt['passed'],'checks':checks,'receipt':str(out/'receipt.json')}))
    return 0

if __name__=='__main__':
    raise SystemExit(main())
