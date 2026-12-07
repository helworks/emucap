"""Strict clean-result verifier for the new Xenia DemoDisc proof; no legacy error exception."""
from pathlib import Path
import argparse,hashlib,json
P=argparse.ArgumentParser()
for k in ['main','cross','bundle','protocol','output']:P.add_argument('--'+k,type=Path,required=True)
A=P.parse_args();checks=[]
def sha(p):return hashlib.sha256(Path(p).read_bytes()).hexdigest()
def check(v,label):
 checks.append({'check':label,'passed':bool(v)})
 if not v:raise AssertionError(label)
main=json.loads((A.main/'result.json').read_text());cross=json.loads((A.cross/'result.json').read_text())
receipt={'passed':False,'checks':checks,'scope':'bounded current DemoDisc clean main/cross; source-bound witness/CPU/RAMsample/PNG/input and public probe when advertised','raw_main':str(A.main/'result.json'),'raw_cross':str(A.cross/'result.json'),'general_console_determinism':False,'changed_code_rerun':False,'instruction_step':False}
try:
 native=sha(A.bundle/'xenia_canary');check(native==A.bundle.name,'immutable binary identity')
 manifest=json.loads((A.bundle/'inputs.json').read_text());check(manifest['binary']['sha256']==native,'native manifest identity')
 protocol=json.loads((A.protocol/'receipt.json').read_text());bound={Path(x['path']).name:x for x in protocol['sources']}
 for x in bound.values():check(sha(x['snapshot'])==x['sha256'],'immutable driver snapshot '+Path(x['path']).name)
 for j in [main,cross]:
  check(j.get('passed') is True and j.get('control_scope_passed') is True,'clean control proof success')
  check(j.get('error') is None,'no main/cross driver exception')
  check(not j.get('operational_inconclusive'),'no operational timeout')
  check(j.get('stop_completed') is True,'stop completed')
  check(j['binary_sha256']==native,'result binary matches actual frozen binary')
  check(j['driver_sha256']==bound['execution-demodisc.py']['sha256'],'actually executed driver binding')
  check(j['watchdog_sha256']==bound['execution_watchdog.py']['sha256'],'actually executed watchdog binding')
  check(j['title_sha256']=='e63b390111bd44cbecf702938ffb3cedcfd9611fdb0fc5b824114d7695e302a4','current DemoDisc identity')
  check(j['control_core_sha256']==sha(A.bundle/'emucap-mcp')=='ec5413a7e05c6af42526722175ed3d7bca8755deaf88f5c25e670410c52a20ae','fixed Control Core identity')
  check(j['checkpoint_frame']==445,'nonzero checkpoint445')
 source=next(x for x in manifest['copied_files'] if x['source'].endswith('/emucap_xenia_replay.h'))
 root=Path('/home/helena/dev/helworks-emu')
 check(sha(root/source['source'])==source['sha256'],'EXRPLY2 codec bound to Native manifest')
 def endpoint(folder,name,row,frame):
  check(sha(folder/(name+'.png'))==row['screenshot'],'actual image SHA '+name)
  check((folder/(name+'.png')).read_bytes()==(folder/(name+'-after-save.png')).read_bytes(),'save preserves image '+name)
  values=[]
  for suffix in ['full-check','full-check-repeat']:
   raw=(folder/(name+'-'+suffix+'.mss')).read_bytes();check(raw[:8]==b'EMUCAPP1','outer producer format '+name)
   at=9+raw[8];check(int.from_bytes(raw[at:at+8],'little')==frame,'actual producer frame '+name)
   body=raw[at+8:];check(body[:8]==b'EXRPLY2\0' and int.from_bytes(body[8:16],'little')==frame,'actual replay frame '+name)
   values.append(body[16:24].hex())
  check(values[0]==values[1]==row['full_guest_witness'] and int(values[0],16)!=0,'two actual full witnesses stable '+name)
 for name,key,f in [('origin','origin',445),('live-end','live_end',447),('load1','load1',445),('load1-end','load1_end',447),('load2','load2',445),('load2-end','load2_end',447)]:
  endpoint(A.main,name,main[key],f)
 endpoint(A.main,'after-negatives',main['origin'],445)
 endpoint(A.cross,'cross-origin',cross['origin'],445);endpoint(A.cross,'cross-end',cross['end'],447)
 for n in [1,2]:
  check(main['load'+str(n)]==main['origin'],'load'+str(n)+' exact checkpoint witness/CPU/RAMsample/image')
  check(main['load'+str(n)+'_end']==main['live_end'],'load'+str(n)+' exact continuation')
  check(main['load'+str(n)+'_input']==main['held_input'],'load'+str(n)+' held buttons restored')
  check(main['load'+str(n)+'_memory']==main['changed_byte'],'load'+str(n)+' nonzero physical write restored')
 check(cross['origin']==main['origin'],'cross-process exact checkpoint')
 check(cross['end']==main['live_end'],'cross-process exact continuation')
 check(main['live_input']['pressed_mask']==16 and main['live_input']['engaged'],'real UP input')
 check(main['cleared_input']['pressed_mask']==0 and not main['cleared_input']['engaged'],'real clear release')
 check(main['held_input']['pressed_mask']==3,'real held AB')
 check(main.get('negative_checks_passed') is True and len(main['negative_checks'])==9 and all(x['rejected'] for x in main['negative_checks']),'nine actual negative requests rejected without endpoint mutation')
 probe=main.get('public_probe',{});receipt['public_probe']=probe
 if probe.get('available'):
  check(probe.get('passed') is True and probe.get('endpoint_frame')==448 and probe.get('frame_offset')==1,'advertised public probe positive frame check')
  description=json.loads((A.main/'public-probe-description.json').read_text());schema=description['operations']['probe']['arguments_schema']
  check(hashlib.sha256(json.dumps(schema,sort_keys=True).encode()).hexdigest()==probe['schema_sha256'],'real public probe schema binding')
  endpoint(A.main,'probe-expected',main['probe_expected'],448);endpoint(A.main,'public-probe-end',main['probe_end'],448)
  check(main['probe_end']==main['probe_expected'],'public probe exact original frame448 endpoint')
 else:
  check(probe.get('available') is False and bool(probe.get('gap')),'unavailable fixed-core probe recorded as gap')
 receipt['passed']=True;receipt['binary_sha256']=native;receipt['raw_main_sha256']=sha(A.main/'result.json');receipt['raw_cross_sha256']=sha(A.cross/'result.json')
except Exception as e:
 receipt['failure']=repr(e);raise
finally:
 A.output.write_text(json.dumps(receipt,indent=2)+'\n')
print(json.dumps({'passed':receipt['passed'],'checks':len(checks),'receipt':str(A.output)}))
