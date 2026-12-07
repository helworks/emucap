#!/usr/bin/env python3
"""Real Host recipe chain, both physical inputs; no Native execution."""
from pathlib import Path
import hashlib,importlib.util,json,tempfile
root=Path(__file__).resolve().parents[1]
base=root
owned=base/'experimental/mcp_owned'
def load(p,n):
 spec=importlib.util.spec_from_file_location(n,p);m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m);return m
hooks=load(owned/'experimental/apply-native-hooks.py','native_actual')
replay=load(owned/'experimental/apply-mcp-replay-bridge.py','replay_actual')
vfspre=load(base/'experimental/apply-native-vfs-preflight.py','vfs_pre')
spupre=load(root/'experimental/apply-native-spu-preflight.py','spu_pre')
checks=0;rows=[]
def check(value):
 global checks
 assert value;checks+=1
with tempfile.TemporaryDirectory(prefix='spu-vfs-host-') as tmp:
 tmp=Path(tmp)
 (tmp/'apply-native-vfs.py').write_bytes((owned/'experimental/apply-native-vfs.py').read_bytes())
 (tmp/'apply-native-vfs-preflight.py').write_bytes((base/'experimental/apply-native-vfs-preflight.py').read_bytes())
 vfs=load(tmp/'apply-native-vfs.py','vfs_actual_patched')
 for layout,source in [('flat',base/'host/emucap_rpcs3.cpp'),('owned',owned/'host/emucap_rpcs3.cpp')]:
  hooks=load((owned if layout=='owned' else base)/'experimental/apply-native-hooks.py','hooks_'+layout)
  initial=source.read_text()
  for path,old,new,count in hooks.edits:
   if path!=hooks.bridge:continue
   check(initial.count(old)==count);initial=initial.replace(old,new)
  if layout=='owned':initial=hooks._mcp_bridge(initial)
  for spu in (False,True):
   for active in (False,True):
    for order in ('before-vfs','after-vfs'):
     text=vfspre.transform(initial)
     if spu and order=='before-vfs':text=spupre.transform(text)
     if layout=='owned':text=replay.transform(text)
     if active and layout=='flat':
      try:vfs.bridge(text)
      except ValueError as error:check('capture_runtime' in str(error))
      else:raise AssertionError('MCP-only VFS accepted an unselected flat Host')
      rows.append({'layout':layout,'spu_preflight':spu,'vfs_native':active,'order':order,'expected_rejection':'MCP-only VFS requires selected owned Host'})
      continue
     if active:text=vfs.bridge(text)
     if spu and order=='after-vfs':text=spupre.transform(text)
     check(vfspre.transform(text)==text)
     if spu:check(spupre.transform(text)==text)
     start=text.index(spupre.START);end=text.index('\n}',start);entry=text[start:end]
     check(entry.count('emucap_rpcs3_check_vfs_build_v1();')==1)
     check(entry.count('emucap_rpcs3_check_spu_build_v1();')==int(spu))
     check(entry.count('native_vfs::initialize(error)')==int(active))
     check(entry.index('emucap_rpcs3_check_vfs_build_v1();')<entry.index('if (g_producer) return;'))
     if spu:check(entry.index('emucap_rpcs3_check_spu_build_v1();')<entry.index('if (g_producer) return;'))
     rows.append({'layout':layout,'spu_preflight':spu,'vfs_native':active,'order':order,'sha256':hashlib.sha256(text.encode()).hexdigest()})
  if layout=='flat':continue
print('PASS',checks,'real Host recipe checks, flat+owned, VFS/SPU off+on, both orders')
