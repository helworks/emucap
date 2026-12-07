"""Independent artifact comparison; preserves raw driver errors and operational verdicts."""
from pathlib import Path
import argparse,hashlib,json
P=argparse.ArgumentParser();P.add_argument('--main',type=Path,required=True);P.add_argument('--cross',type=Path,required=True);P.add_argument('--output',type=Path,required=True);A=P.parse_args()
HERE=Path(__file__).resolve().parent;ROOT=HERE.parents[3];ADAPTER=HERE.parent
checks=[]
def check(value,label):
 checks.append({'check':label,'passed':bool(value)})
 if not value:raise AssertionError(label)
def sha(p):return hashlib.sha256(Path(p).read_bytes()).hexdigest()
main=json.loads((A.main/'result.json').read_text());cross=json.loads((A.cross/'result.json').read_text())
receipt={'scope':'bounded DemoDisc frame445/447 Native control and strict restart/cross comparison; not all-console/ISA/new-code proof','passed':False,'checks':checks,'raw_main':str(A.main/'result.json'),'raw_cross':str(A.cross/'result.json'),'raw_main_error':main.get('error'),'raw_main_passed':main.get('passed'),'raw_cross_error':cross.get('error'),'operational_inconclusive':bool(main.get('operational_inconclusive') or cross.get('operational_inconclusive'))}
try:
 expected='9b734b048dd60c7849174f62a18add38d385fb60e976ddfb7c61894e47236266'
 bundle=ADAPTER/'work/proof-binaries'/expected
 check(sha(bundle/'xenia_canary')==expected,'actual immutable native binary')
 for j in [main,cross]:
  check(j['binary_sha256']==expected,'result native binary binding')
  check(j['title_sha256']=='e63b390111bd44cbecf702938ffb3cedcfd9611fdb0fc5b824114d7695e302a4','same actual DemoDisc')
  check(j.get('stop_completed') is True,'managed stop complete')
  check(not j.get('operational_inconclusive'),'no operational timeout in planned protocol')
  check(j.get('checkpoint_frame')==445,'executed nonzero checkpoint445')
 manifest=json.loads((bundle/'inputs.json').read_text())
 source=next(x for x in manifest['copied_files'] if x['source'].endswith('/emucap_xenia_replay.h'))
 codec=ROOT/source['source']
 check(sha(codec)==source['sha256'],'EXRPLY2 fixed-field interpretation bound to actual codec source')
 def endpoint(folder,name,row,frame):
  check(row['full_guest_witness'] is not None,'real full guest witness present '+name)
  check(sha(folder/(name+'.png'))==row['screenshot'],'actual PNG SHA '+name)
  check((folder/(name+'.png')).read_bytes()==(folder/(name+'-after-save.png')).read_bytes(),'save preserves image '+name)
  values=[]
  for suffix in ['full-check','full-check-repeat']:
   raw=(folder/(name+'-'+suffix+'.mss')).read_bytes()
   check(raw[:8]==b'EMUCAPP1','outer actual producer framing '+name)
   at=9+raw[8];check(int.from_bytes(raw[at:at+8],'little')==frame,'outer expected frame '+name)
   body=raw[at+8:];check(body[:8]==b'EXRPLY2\0' and len(body)>=32,'current replay codec '+name)
   check(int.from_bytes(body[8:16],'little')==frame,'inner expected frame '+name)
   values.append(body[16:24].hex())
  check(values[0]==values[1]==row['full_guest_witness'],'two real saved full witnesses agree '+name)
 for name,field,frame in [('origin','origin',445),('live-end','live_end',447),('load1','load1',445),('load1-end','load1_end',447),('load2','load2',445),('load2-end','load2_end',447)]:
  endpoint(A.main,name,main[field],frame)
 endpoint(A.cross,'cross-origin',cross['origin'],445);endpoint(A.cross,'cross-end',cross['end'],447)
 for n in [1,2]:
  check(main['load'+str(n)]==main['origin'],'load'+str(n)+' exact origin witness/CPU/RAMsample/PNG')
  check(main['load'+str(n)+'_end']==main['live_end'],'load'+str(n)+' exact continued endpoint')
  check(main['load'+str(n)+'_input']==main['held_input'],'load'+str(n)+' observable held input restored')
 check(cross['origin']==main['origin'],'independent process exact origin')
 check(cross['end']==main['live_end'],'independent process exact continuation')
 check(main['live_input']['pressed_mask']==16 and main['live_input']['engaged'],'real live UP input')
 check(main['cleared_input']['pressed_mask']==0 and not main['cleared_input']['engaged'],'real native input release')
 check(main['held_input']['pressed_mask']==3,'real held AB input')
 check(cross.get('passed') is True and cross.get('error') is None,'corrected cross driver clean completion')
 error=main.get('error')
 if error is not None:
  known=json.loads((HERE/'evidence/protocol-native4-pre-success-fix/receipt.json').read_text())
  check(error=="AssertionError('operational cancellation precludes PASS')",'only the diagnosed Outcome None-return false-negative')
  check(main.get('driver_sha256')==known['before_driver_sha256'],'known actually executed pre-fix driver bound')
  check(main.get('passed') is True and main.get('control_scope_passed') is True,'all comparisons reached success publication before faulty assert')
  receipt['main_driver_classification']='all Native comparisons completed; diagnosed post-comparison harness false-negative; raw error retained'
 else:
  check(main.get('passed') is True,'main driver completion')
  receipt['main_driver_classification']='clean'
 receipt['passed']=True;receipt['raw_main_sha256']=sha(A.main/'result.json');receipt['raw_cross_sha256']=sha(A.cross/'result.json')
 receipt['full_console_determinism']=False;receipt['instruction_step']=False;receipt['code_rerun']=False
except Exception as e:
 receipt['failure']=repr(e);raise
finally:
 A.output.write_text(json.dumps(receipt,indent=2)+'\n')
print(json.dumps({'passed':receipt['passed'],'checks':len(checks),'raw_main_error_retained':receipt['raw_main_error'],'receipt':str(A.output)}))
