"""Run maintained Xenia adapter regressions without building the emulator."""
from pathlib import Path
import argparse,hashlib,json,os,subprocess,time
p=argparse.ArgumentParser();p.add_argument('--evidence',type=Path,required=True);a=p.parse_args()
out=a.evidence.resolve();out.mkdir(parents=True,exist_ok=False)
here=Path(__file__).resolve().parent;env=os.environ.copy();env['CXX']='clang++'
commands=[]
for name in ['test-replay.sh','test-digest.sh','test-entry.sh','test-scheduler.sh','test-scheduler-hooks.py','test-wait-failclosed.py','test-signal-fallback.py','test-native-mutex.py','test-poll-abi.py','test-code-cache.py']:
 commands.append((name,['bash' if name.endswith('.sh') else 'python3',str(here/name)]))
commands.append(('test-demodisc-protocol.py',['python3',str(here/'test-demodisc-protocol.py')]))
commands.append(('test-outcome-publish.py',['python3',str(here/'test-outcome-publish.py')]))
commands.append(('test-input-journal-failure.py',['python3',str(here/'test-input-journal-failure.py'),'--evidence',str(out/'input-journal')]))
commands.append(('test-memory-journal-failure.py',['python3',str(here/'test-memory-journal-failure.py'),'--evidence',str(out/'memory-journal')]))
commands.append(('test-restart-rollback.py',['python3',str(here/'test-restart-rollback.py'),'--evidence',str(out/'restart')]))
rows=[]
for name,command in commands:
 began=time.monotonic();path=out/(name+'.log')
 with path.open('w') as log:run=subprocess.run(command,env=env,stdout=log,stderr=subprocess.STDOUT,cwd=here.parent)
 row={'test':name,'exit_code':run.returncode,'seconds':round(time.monotonic()-began,3),'log':str(path),'sha256':hashlib.sha256(path.read_bytes()).hexdigest()}
 rows.append(row);print(json.dumps(row),flush=True)
 print(path.read_text(errors='replace')[-1400:],flush=True)
receipt={'passed':all(x['exit_code']==0 for x in rows),'tests':rows,'native_build':False,'native_guest':False}
(out/'receipt.json').write_text(json.dumps(receipt,indent=2)+'\n')
print('adapter_tests='+str(len(rows))+' failed='+str(sum(x['exit_code']!=0 for x in rows)),flush=True)
raise SystemExit(0 if receipt['passed'] else 1)
