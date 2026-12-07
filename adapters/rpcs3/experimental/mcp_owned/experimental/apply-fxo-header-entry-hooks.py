#!/usr/bin/env python3
from pathlib import Path
import argparse,hashlib,json
CASES={'sys_mutex.cpp':'lv2_mutex','sys_cond.cpp':'lv2_cond','sys_rwlock.cpp':'lv2_rwlock','sys_semaphore.cpp':'lv2_sema','sys_event_flag.cpp':'lv2_event_flag','sys_mmapper.cpp':'lv2_memory'}
DIRECTORY=Path('rpcs3/Emu/Cell/lv2')
MARKER='// EMUCAP_FXO_HEADER_LOAD_ENTRY_V1'
def patch(text,kind):
    if MARKER in text:raise ValueError('duplicate header emitter entry guard')
    include='#include "native_fxo_lifetime.h"\n'
    if include not in text:
        anchor='#include "stdafx.h"\n'
        if text.count(anchor)!=1:raise ValueError('missing CPP include seam')
        text=text.replace(anchor,anchor+include,1)
    anchor='std::function<void(void*)> '+kind+'::load(utils::serial& ar)\n{'
    if text.count(anchor)!=1:raise ValueError('missing concrete restore entry: '+kind)
    return text.replace(anchor,anchor+'\n\temucap_rpcs3::native_fxo_lifetime::Operation emucap_header_load(g_fxo); '+MARKER+'\n',1)
def main():
    p=argparse.ArgumentParser();p.add_argument('--sdk',type=Path,required=True);p.add_argument('--overlay',type=Path,required=True);a=p.parse_args()
    prepared={};rows=[]
    for filename,kind in CASES.items():
        rel=DIRECTORY/filename;target=a.overlay/rel;original=target if target.exists() else a.sdk/rel
        text=original.read_text();result=patch(text,kind);prepared[target]=result
        rows.append({'path':str(rel),'kind':kind,'before_sha256':hashlib.sha256(text.encode()).hexdigest(),'after_sha256':hashlib.sha256(result.encode()).hexdigest(),'outer_entry_guard':True})
    for target,result in prepared.items():target.parent.mkdir(parents=True,exist_ok=True);target.write_text(result)
    (a.overlay/'fxo-header-entry-manifest.json').write_text(json.dumps({'entries':rows,'complete_hook_coverage':False,'global_admission':False},indent=2)+'\n')
    print('six actual restore CPP entries fenced before constructor/header effects; global coverage remains unproved')
if __name__=='__main__':main()
