#!/usr/bin/env python3
"""Isolated rejection-only NoWatchdog birth overlay; no admission/Core wiring."""
from pathlib import Path
import argparse,hashlib,json,re,subprocess
from overlay_files import TemporaryOverlay
HERE=Path(__file__).resolve().parent
PIN='2d103407f8715a4feff64012bd2d195878965822'
GAME=Path('rpcs3/Emu/Cell/lv2/sys_game.cpp');LV2=Path('rpcs3/Emu/Cell/lv2/lv2.cpp');SYSTEM=Path('rpcs3/Emu/System.cpp')
TARGETS=(GAME,LV2,SYSTEM)
HASHES={GAME:'3bb18c6e9fdfb1385069371e0c543a2fc897392f7846d3a7fcc8dc00d3b35d03',LV2:'aaf99d9972d84ba3c837c262fc28ed210617cb3095c36831cc387e658f523c82',SYSTEM:'fc4811472eb12f796f0b66239106f691d5df842c539e70b9c6cec1d5a0912f27'}
TAG='EMUCAP_PRIVATE_WATCHDOG:';NS='emucap_rpcs3::private_watchdog::'
INCLUDE='#include "native_watchdog_profile.h" // '+TAG+'include\n'
LEAN='#include "private_watchdog.h" // '+TAG+'include\n'
GUARD='\tif ('+NS+'guest_unavailable_v1()) return not_an_error(CELL_ENOTSUP);\n'
CTOR='''\t// EMUCAP_PRIVATE_WATCHDOG:ctor-dtor
\twatchdog_t() { emucap_rpcs3::private_watchdog::constructor_v1(this); }
\t~watchdog_t() { emucap_rpcs3::private_watchdog::destructor_v1(this); }
'''
PRE='\t// '+TAG+'pre-fxo\n\t'+NS+'before_fxo_v1(ar);\n'
CALLABLE='''// EMUCAP_PRIVATE_WATCHDOG:callables-begin
#define BIND_PRIVATE_WATCHDOG_SYSC(func) {+[](ppu_thread& ppu, ppu_opcode_t op, be_t<u32>* this_op, ppu_intrp_func* next) { \\
\tif (emucap_rpcs3::private_watchdog::guest_unavailable_v1()) { \\
\t\tppu.gpr[3]=static_cast<u64>(static_cast<s32>(CELL_ENOTSUP)); \\
\t\tppu.cia=vm::get_addr(this_op)+4; return; \\
\t} \\
\tBIND_FUNC(func)(ppu,op,this_op,next); \\
}, #func}
// EMUCAP_PRIVATE_WATCHDOG:callables-end

'''
EXEC='''\t// EMUCAP_PRIVATE_WATCHDOG:execute
\tif (code>=372 && code<=374 && emucap_rpcs3::private_watchdog::guest_unavailable_v1()) {
\t\tppu.gpr[3]=static_cast<u64>(static_cast<s32>(CELL_ENOTSUP)); ppu.cia+=4; return;
\t}
'''
def sha(raw):return hashlib.sha256(raw).hexdigest()
def edits(relative,original):
 result=[]
 if relative==GAME:
  result.append(('struct watchdog_t\n{\n','struct watchdog_t\n{\n'+CTOR,'ctor-dtor'))
  # Bound the exact watchdog operator; do not touch other sys_game classes.
  old='\tvoid operator()()\n\t{\n\t\tu64 start_time = get_system_time();'
  result.append((old,old.replace('\t\tu64 start_time','\t\tif ('+NS+'worker_v1(this)) return; // '+TAG+'entry\n\t\tu64 start_time',1),'entry'))
  for signature in ('error_code _sys_game_watchdog_start(u32 timeout)','error_code _sys_game_watchdog_stop()','error_code _sys_game_watchdog_clear()'):
   old=signature+'\n{\n';result.append((old,old+GUARD+'\t// '+TAG+signature.split('(')[0].split()[-1]+'\n','api'))
  old='void abort_lv2_watchdog()\n{\n';result.append((old,old+'\tif ('+NS+'abort_v1()) return; // '+TAG+'abort\n','abort'))
  old='\t\t\t\tsys_game.success("Watchdog timeout! Restarting the game...");'
  result.append((old,'\t\t\t\t'+NS+'reject_restart_post_v1(); // '+TAG+'before-post\n'+old,'before-post'))
  old='\t\t\t\t\tEmu.Restart(false);'
  result.append((old,'\t\t\t\t\t'+NS+'reject_restart_post_v1(); // '+TAG+'restart-callback\n'+old,'restart-callback'))
 elif relative==LV2:
  result.append(('// Bind Syscall\n',CALLABLE+'// Bind Syscall\n','callables'))
  for name in ('start','stop','clear'):
   old='BIND_SYSC(_sys_game_watchdog_'+name+')';result.append((old,old.replace('BIND_SYSC','BIND_PRIVATE_WATCHDOG_SYSC'),'slot-'+name))
  old='\tif (code < g_ppu_syscall_table.size())\n\t{\n\t\tg_fxo->get<named_thread<ppu_syscall_usage>>().stat[code]++;'
  result.append((old,EXEC+old,'execute'))
  result.append(('#undef BIND_SYSC\n','#undef BIND_PRIVATE_WATCHDOG_SYSC // '+TAG+'undef\n#undef BIND_SYSC\n','undef'))
 else:
  old='void init_fxo_for_exec(utils::serial* ar, bool full = false)\n{\n'
  result.append((old,old+PRE,'pre-fxo'))
 return result
def unpatch(relative,text,original):
 include=LEAN if relative==LV2 else INCLUDE
 if include in text:
  if text.count(include)!=1:raise SystemExit('duplicate watchdog include')
  text=text.replace(include,'',1)
 if relative==GAME:
  tail='\n'+(HERE/'private_watchdog_native.inc').read_text()
  if tail in text:
   if text.count(tail)!=1:raise SystemExit('duplicate watchdog EOF')
   text=text.replace(tail,'',1)
 # USB may have prepended its hook since our previous application. Remove the
 # exact standalone block first, preserving every byte owned by that recipe.
 if relative==SYSTEM and PRE in text:
  if text.count(PRE)!=1:raise SystemExit('duplicate watchdog pre-FXO')
  text=text.replace(PRE,'',1)
 for old,new,tag in reversed(edits(relative,original)):
  if relative==SYSTEM:continue
  if new in text:
   if text.count(new)!=1:raise SystemExit('duplicate watchdog '+tag)
   text=text.replace(new,old,1)
 if TAG in text:raise SystemExit('partial/conflicting watchdog overlay')
 return text
def transform(relative,text,original):
 text=unpatch(relative,text,original)
 for old,new,tag in edits(relative,original):
  if text.count(old)!=1:raise SystemExit('unknown/nonunique watchdog seam '+tag)
  text=text.replace(old,new,1)
 include=LEAN if relative==LV2 else INCLUDE
 # Canonical relative to the retained USB/private-input include group.
 anchor='#include "native_nousb_profile.h" // EMUCAP_PRIVATE_NOUSB:include\n'
 if anchor not in text:anchor='#include "stdafx.h"\n'
 if text.count(anchor)!=1:raise SystemExit('unknown watchdog include seam')
 text=text.replace(anchor,anchor+include,1)
 if relative==GAME:text+='\n'+(HERE/'private_watchdog_native.inc').read_text()
 return text
def apply(source,destination):
 source=Path(source).resolve();destination=Path(destination).absolute()
 for p in (destination,*destination.parents):
  if p==Path('/tmp'):break
  if p.is_symlink():raise SystemExit('watchdog overlay ancestor symlink')
 overlay=TemporaryOverlay(destination,source);overlay.preflight((*TARGETS,Path('private-watchdog-manifest.json')))
 if subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()!=PIN:raise SystemExit('watchdog SDK pin mismatch')
 decl=source/'rpcs3/Emu/Cell/lv2/sys_game.h'
 if sha(decl.read_bytes())!='4fa9795dc97dc0ac9386fa3a3d71a06ff163b77858a8555b5c046776d89e98c5':raise SystemExit('watchdog typed API declarations drift')
 if sha((source/'rpcs3/Emu/Cell/ErrorCodes.h').read_bytes())!='5a43e97e1fc3d43b885d026295e1ddea1b934576bd36c1ca205688b30e937b45':raise SystemExit('watchdog real SDK error codes drift')
 prepared={}
 for p in TARGETS:
  raw=(source/p).read_bytes()
  if sha(raw)!=HASHES[p]:raise SystemExit('watchdog source drift '+str(p))
  original=raw.decode();text=overlay.read_optional(p)
  prepared[p]=transform(p,original if text is None else text,original)
 prepared[Path('private-watchdog-manifest.json')]=json.dumps({'pin':PIN,'policy':'excluded-from-birth-v1','abi':'emucap-private-watchdog-before-fxo-v1','source_sha256':{str(p):h for p,h in HASHES.items()},'overlay_sha256':{str(p):sha(t.encode()) for p,t in prepared.items()},'prerequisites':['native_profile static seal hooks','existing debug+SPU const Thread reader friends'],'capture_wiring':False,'admission':False,'global':False,'public':False,'kernel':False,'devices':False,'fullcaps':False,'native_emulator_link_run':False},indent=2,sort_keys=True)+'\n'
 overlay.commit(prepared);print('NoWatchdog private overlay; census retained; admission/global/fullcaps FALSE')
if __name__=='__main__':
 p=argparse.ArgumentParser();p.add_argument('source',type=Path);p.add_argument('destination',type=Path);a=p.parse_args();apply(a.source,a.destination)
