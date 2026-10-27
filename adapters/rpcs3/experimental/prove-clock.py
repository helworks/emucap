"""Six fresh clock proofs using an already linked, SHA-pinned native binary."""
from pathlib import Path
import hashlib,json,os,subprocess,sys
root=Path('/home/helena/dev/helworks-emu')
adapter=root/'emucap/adapters/rpcs3'
binary=adapter/'work/scheduler/rpcs3'
expected=sys.argv[1]
assert hashlib.file_digest(binary.open('rb'),'sha256').hexdigest()==expected
prefix=sys.argv[2]
assert prefix.startswith('rpcs3-')
for source in ('timer','vblank'):
    subprocess.run(['bash',str(root/f'harness/continuation/rpcs3-{source}-build.sh')],check=True)
summary={'passed':True,'executable_sha256':expected,'groups':{}}
for group,driver in [('threaded','native_fixture.py'),('timer','timer_fixture.py'),('vblank','vblank_fixture.py')]:
    results=[]
    for number in (1,2):
        tag=f'{prefix}-{group}-{number}'
        env=dict(os.environ,EMUCAP_RPCS3_FIXTURE_DRIVER=driver)
        subprocess.run(['bash',str(adapter/'experimental/run-native-fixture.sh'),tag],env=env,check=True)
        result=json.loads((root/'evidence/continuation-linux'/tag/'result.json').read_text())
        assert result['passed'] and result['executable_sha256']==expected
        results.append(result)
    for phase in ('initial','workers_started','control_written_frozen','joined'):
        assert results[0][phase]==results[1][phase],('fresh-process native clock divergence',group,phase)
    for field in ('timer_events','oneshot_logical_ticks','vblank_events','vblank_logical_rate'):
        if field in results[0]:assert results[0][field]==results[1][field],(group,field)
    summary['groups'][group]={'tags':[f'{prefix}-{group}-1',f'{prefix}-{group}-2'],'identical':True}
    (root/f'evidence/continuation-linux/{prefix}-comparison.json').write_text(json.dumps(summary,indent=2))
print('six fresh native clock proofs GREEN, identical per fixture and SHA-pinned:',expected,flush=True)
