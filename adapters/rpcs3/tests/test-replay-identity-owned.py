from pathlib import Path
import subprocess,tempfile,json,hashlib,struct,re,os
import argparse,shlex
HERE=Path(__file__).resolve().parent
A=HERE.parent
M=A/'experimental/mcp_owned/experimental'
parser=argparse.ArgumentParser()
parser.add_argument('--common',type=Path,default=A.parent/'_common')
parser.add_argument('--evidence',type=Path)
arguments=parser.parse_args()
COMMON=arguments.common.resolve()
EVIDENCE=arguments.evidence.resolve() if arguments.evidence else None
if EVIDENCE:EVIDENCE.mkdir(parents=True,exist_ok=False)
prefix=(HERE/'replay_identity_owned_fixture.inc').read_text()
# End the fixture namespace before defining Native adapter names.
prefix=prefix.replace('mcp::Gate gate;Cut cut;','mcp::Gate& gate=mcp::gate();Cut cut;')
prefix+='}\n'
source=(M/'native_replay.cpp').read_text()
def function(marker):
 start=source.index(marker);brace=source.index('{',start);depth=1;at=brace+1
 while depth:
  depth+=(source[at]=='{')-(source[at]=='}');at+=1
 return source[start:at]+'\n'
runtime=source[source.index('struct OwnedCallbacks {'):source.index('\nbool same(',source.index('struct OwnedCallbacks {'))]
functions='\n'.join(function(x) for x in [
 'bool configure_owned(','bool begin_owned(','bool save_owned(','bool admit_identity(','bool evaluate_owned(','bool restart(','bool begin(const std::vector<uint8_t>&','bool save(uint64_t,'])
setup=r'''
#include <filesystem>
#include <fstream>
#include <charconv>
#include <limits>
#include <sys/wait.h>
#include "emucap_rpcs3_replay_identity.h"
namespace emucap_rpcs3::native_boundary {
using Frozen=::Cut;
inline bool retain(Frozen& cut,mcp::Target,std::string& error){return cut.actual(error);}
}
namespace emucap_rpcs3::native_mcp_input { inline bool selected=true;inline bool requested(){return selected;} }
namespace emucap_rpcs3::native_scheduler {inline bool enabled(){return true;}}
// Explicit health fixture for production preflight WIRING only. Native's real
// poison/Frame/DMA predicate is covered separately by mixed-EH component tests.
namespace emucap_rpcs3::native_spu_vertical {
inline bool healthy=true;inline unsigned health_probes=0;
inline bool capture_allowed(std::string& error){
 ++health_probes;if(healthy)return true;error="controlled SPU health fixture rejected";return false;
}
}
struct EmulatorFixture {bool IsReady()const{return true;}} Emu;
namespace emucap_rpcs3::native_replay {
using namespace emucap_rpcs3_replay;
using CaptureIdentity=std::function<bool(identity::Identity&,std::string&)>;
using OwnedCapture=std::function<bool(const native_boundary::Frozen&,const mcp::ReadBorrow&,ObservedWitness&,std::string&)>;
using OwnedValidated=std::function<bool(const mcp::ReadBorrow&,const emucap_producer::InputReceipt&,std::string&)>;
CaptureIdentity capture_identity;
std::optional<identity::Identity> bound_identity;
enum class Result{live,pending,restored,failed,cancelled};
Result result=Result::live;
std::mutex publication;
unsigned publication_calls=0;
void publish(Result value,std::string={}){++publication_calls;result=value;}
'''
# gate pointer is the actual Gate used by existing Common fixture.
body=(HERE/'replay_identity_owned_cases.inc').read_text()

# Inject actual production ingress after native facade functions exist.
bridge='\n}\nnamespace native=emucap_rpcs3::native_replay;\n#include "mcp_replay_ingress.h"\nnamespace mcp_bridge=emucap_rpcs3::mcp_replay_ingress;\nnamespace {\n'
modes=['missing','zero','read-failure','save','missing-domain','save-mutate','content','firmware','build','profile','policy','malformed','legacy','ram','begin-mutate','checkpoint-mutate','final-mutate','restore','restart-bad','restart-good','checkpoint-zero','checkpoint-fail','identity-oracle','identity-oracle-order','wire-oracle','codec-negatives','frame-mutate','notify-mutate','save-final-revoke','save-count','save-last-revoke','restart-other-content','profile-args','runtime-profile','legacy-facades','spu-health-save','spu-health-begin','spu-health-evaluate']
with tempfile.TemporaryDirectory(prefix='ps3-owned-identity-') as tmp:
 d=Path(tmp);(d/'native_replay.h').write_text('#pragma once\n')
 (d/'mcp_replay_ingress.h').write_bytes((M/'mcp_replay_ingress.h').read_bytes())
 cpp=d/'check.cpp';cpp.write_text(prefix+setup+runtime+functions+bridge+body)
 args=['c++','-std=c++17','-Wall','-Wextra','-Werror','-pthread','-I'+str(d),'-I'+str(M),'-I'+str(A/'host'),'-I'+str(COMMON)]
 compile_commands=[
  [*args,'-MD','-MF',str(d/'owned.d'),'-c',str(cpp),'-o',str(d/'owned.o')],
  [*args,'-MD','-MF',str(d/'common.d'),'-c',str(COMMON/'emucap_producer.cpp'),'-o',str(d/'common.o')],
  ['c++','-pthread',str(d/'owned.o'),str(d/'common.o'),'-lz','-o',str(d/'check')]]
 for command in compile_commands:subprocess.run(command,check=True)
 receipt={'schema':1,'passed':False,'scope':'actual maintained Native owned function extraction + real Common/Gate/Replay + real files; controlled Cut/domain/SPU-health fixture, no Native emulator proof','sources':{},'extractions':[],'cases':[],'compile_commands':compile_commands}
 tracked=[HERE/'test-replay-identity-owned.py',HERE/'replay_identity_owned_fixture.inc',HERE/'replay_identity_owned_cases.inc',M/'native_replay.cpp',M/'mcp_replay_ingress.h',A/'host/emucap_rpcs3_replay_identity.h',M/'mcp_transaction.h',COMMON/'emucap_producer.cpp',COMMON/'emucap_producer.h',COMMON/'emucap_front_auth.h']
 for p in tracked:receipt['sources'][str(p)]=hashlib.sha256(p.read_bytes()).hexdigest()
 for marker in ['bool configure_owned(','bool begin_owned(','bool save_owned(','bool admit_identity(','bool evaluate_owned(','bool restart(','bool begin(const std::vector<uint8_t>&','bool save(uint64_t,']:
  extracted=function(marker);at=source.index(marker)
  receipt['extractions'].append({'marker':marker,'start_byte':at,'end_byte':at+len(extracted.rstrip(chr(10))),'sha256':hashlib.sha256(extracted.encode()).hexdigest()})
 receipt['runtime_source_sha256']=hashlib.sha256(runtime.encode()).hexdigest()
 receipt['generated_translation_unit_sha256']=hashlib.sha256(cpp.read_bytes()).hexdigest()
 receipt['test_executable_sha256']=hashlib.sha256((d/'check').read_bytes()).hexdigest()
 if EVIDENCE:(EVIDENCE/'owned-compiled.cpp').write_bytes(cpp.read_bytes())
 oracle={};wire=None;last_provider=None
 for mode in modes:
  env=dict(os.environ)
  if mode=='save-last-revoke':
   assert last_provider is not None
   env['PS3_TEST_REVOKE_AT']=str(last_provider)
  extra=['--config',str(d/mode/'private-selected/emucap-rpcs3.yml')] if mode=='runtime-profile' else []
  result=subprocess.run([str(d/'check'),mode,str(d/mode),*extra],env=env,capture_output=True,text=True)
  print(result.stdout,end='');print(result.stderr,end='')
  if result.returncode:raise SystemExit(result.returncode)
  receipt['cases'].append({'mode':mode,'returncode':result.returncode,'checks':int(re.search(r'checks=(\d+)',result.stdout).group(1)),'stdout_sha256':hashlib.sha256(result.stdout.encode()).hexdigest()})
  for line in result.stdout.splitlines():
   if line.startswith('IDENTITYv1 '):oracle[mode]=line.split()[1:]
   if line.startswith('WIREv1 '):wire=bytes.fromhex(line.split()[1])
   if line.startswith('IDENTITYCALLS '):last_provider=int(line.split()[1])
 def field(x):
  x=x.encode() if isinstance(x,str) else x
  return struct.pack('>Q',len(x))+x
 digest=lambda x:hashlib.sha256(x).digest()
 firmware=field('RPC-firmware-tree-v1')
 for name,isdir,data in [('empty',True,b''),('sys',True,b''),('sys/a.sprx',False,b'firmware-a'),('sys/b.sprx',False,b'firmware-b')]:
  firmware+=field('directory' if isdir else 'file')+field(name)
  if not isdir:firmware+=digest(data)
 expected=[digest(b'real-file-fixture-content'),digest(firmware),digest(b'real-file-fixture-build'),digest(field('RPC-semantic-profile-v2')+field('selected-config')+digest(b'PPU: interpreter\nRenderer: Null\n')+field('policy')+field('native-profile')+field('fixture-v1'))]
 assert oracle['identity-oracle']==oracle['identity-oracle-order']==[v.hex() for v in expected],'independent SHA256/canonical profile/tree oracle mismatch'
 raw=b'RPCRPL2\0'+struct.pack('<4Q',0,20,7,2)+struct.pack('<4Q',11,22,33,44)+struct.pack('<Q',1)+struct.pack('<4QBBQQ',0,10,7,1,0,0,1,0)
 expected_wire=b'RPCRPI1\0'+struct.pack('<I',1)+b''.join(expected)+struct.pack('<Q',len(raw))+raw
 assert wire==expected_wire,'independent bound-journal wire oracle mismatch'
 for p,expected_sha in receipt['sources'].items():assert hashlib.sha256(Path(p).read_bytes()).hexdigest()==expected_sha,'source changed during extraction/compile/test'
 receipt.update(passed=True,independent_identity_oracle=True,independent_wire_oracle=True,relocated_root_and_creation_order_equal=True,total_checks=sum(x['checks'] for x in receipt['cases']))
 receipt['physical_dependencies']={}
 for dep in [d/'owned.d',d/'common.d']:
  for token in shlex.split(dep.read_text().split(':',1)[1].replace('\\\n',' ')):
   path=Path(token).resolve()
   if path==cpp:continue
   receipt['physical_dependencies'][str(path)]=hashlib.sha256(path.read_bytes()).hexdigest()
 for path,expected in receipt['physical_dependencies'].items():
  assert hashlib.sha256(Path(path).read_bytes()).hexdigest()==expected,'physical dependency changed: '+path
 if EVIDENCE:(EVIDENCE/'receipt.json').write_text(json.dumps(receipt,indent=2)+'\n')
print('Owned identity production-body gate complete:',len(modes),'modes; real-file and wire oracles PASS')
