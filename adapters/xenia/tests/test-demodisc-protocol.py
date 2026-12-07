"""Execute actual driver helper and terminal mainflow bodies against a protocol fixture.
This validates driver ordering/gating, not Native or Guest behavior.
"""
from pathlib import Path
import ast,copy,hashlib,importlib.util,json,tempfile,threading,types,unittest
HERE=Path(__file__).resolve().parent
tree=ast.parse((HERE/'execution-demodisc.py').read_text())
functions=[n for n in tree.body if isinstance(n,ast.FunctionDef) and n.name in ['prepare_public_probe','complete_public_probe','negative_checks']]
main=next(n for n in tree.body if isinstance(n,ast.Try))
start=next(i for i,n in enumerate(main.body) if isinstance(n,ast.Assign) and isinstance(n.targets[0],ast.Subscript) and isinstance(n.targets[0].slice,ast.Constant) and n.targets[0].slice.value=='live_end')
terminal=compile(ast.fix_missing_locations(ast.Module(body=main.body[start:],type_ignores=[])),'actual-driver-terminal','exec')
helper=compile(ast.fix_missing_locations(ast.Module(body=functions,type_ignores=[])),'actual-driver-helpers','exec')
spec=importlib.util.spec_from_file_location('real_watchdog',HERE/'execution_watchdog.py');watch=importlib.util.module_from_spec(spec);spec.loader.exec_module(watch)
RAW=b'\x11'*65536
DIGEST=hashlib.sha256(RAW).hexdigest()
class Fixture:
 def __init__(self,folder):
  self.frame=447;self.calls=[];self.bad_probe=None;self.advertised=True;self.bad_schema=False;self.bad_native=False;self.reject_all=True;self.bad_observe=False;self.closed=0
  self.result={'passed':False,'checkpoint_frame':445,'held_input':{'pressed_mask':3},'origin':self.point(445),'native_pid_binding':{'pid':123,'command':['native','--profile=owned']}}
  self.folder=Path(folder);outer=b'EMUCAPP1'+bytes([5])+b'xenia'+(445).to_bytes(8,'little')+b'EXRPLY2\0'+b'\0'*24
  (self.folder/'origin-full-check.mss').write_bytes(outer)
  self.env={'result':self.result,'out':self.folder,'call':self.call,'observe':self.observe,'save':lambda:None,'hashlib':hashlib,'json':json,'m':self,'watchdog':self,'memory_type':'main','address':1048576,'a':types.SimpleNamespace(public_probe_check=True,held=True,vm_write=False),'state_path':self.folder/'mutated.mss','params':{'memory_type':'main','address':1048576,'length':1},'changed':'ff','write':{'memory_type':'main','address':1048576,'hex':'ff'},'original':'00'}
  self.env['outcome']=watch.Outcome(self.result,lambda:None,threading.RLock());exec(helper,self.env)
 def point(self,frame):return {'ram':DIGEST,'full_guest_witness':str(frame),'state':{'pc':frame},'screenshot':str(frame)}
 def observe(self,name):
  self.calls.append(('observe',name))
  return self.point(self.frame+1 if self.bad_observe else self.frame)
 def native(self):
  f=self
  class Handle:
   pid=456 if f.bad_native else 123
   command=['native','--profile=owned']
   def close(self):f.closed+=1
  return [Handle()]
 def call(self,name,args=None,ok=True):
  self.calls.append((name,args))
  if not ok:return {'error':'expected fixture rejection'},self.reject_all,0
  if name=='debug' and args['operation']=='describe':
   fields=['state','frame','memory_type','address','length'];fields=[] if self.bad_schema else fields
   return {'capability_revision':'fixed-revision','operations':{'probe':{'arguments_schema':{'properties':dict.fromkeys(fields,{})}}} if self.advertised else {}}
  if name=='debug' and args['operation']=='probe':
   self.frame=448
   r={'status':'completed','state':'frozen','requested_frames':1,'completed_frames':1,'hex':RAW.hex(),'composition':'load_state_step_read_memory'}
   if self.bad_probe=='count':r['completed_frames']=0
   if self.bad_probe=='state':r['state']='running'
   if self.bad_probe=='ram':r['hex']=(b'\x22'*65536).hex()
   return r
  if name=='status':return {'frame':self.frame,'input_override':{'pressed_mask':3}}
  if name=='step':self.frame+=args['count'];return {'state':'frozen'}
  if name=='load_state':self.frame=445;return {'state':'frozen'}
  if name=='read_memory':return {'hex':'ff'}
  if name=='write_memory':return {}
  if name=='tap':self.frame+=2;return {}
  raise AssertionError((name,args))
class Protocol(unittest.TestCase):
 def setUp(self):self.tmp=tempfile.TemporaryDirectory();self.f=Fixture(self.tmp.name)
 def tearDown(self):self.tmp.cleanup()
 def test_full_actual_terminal_mainflow_orders_two_loads_then_positive_public_probe(self):
  exec(terminal,self.f.env)
  self.assertTrue(self.f.result['passed']);self.assertTrue(self.f.result['public_probe']['passed'])
  loads=[i for i,c in enumerate(self.f.calls) if c[0]=='load_state']
  probes=[i for i,c in enumerate(self.f.calls) if c[0]=='debug' and c[1]['operation']=='probe']
  self.assertEqual(len(loads),2);self.assertEqual(len(probes),1);self.assertGreater(probes[0],loads[-1]);self.assertEqual(self.f.result['public_probe']['endpoint_frame'],448)
 def test_unadvertised_fixed_core_records_gap_without_probe_or_extra_step(self):
  self.f.advertised=False;exec(terminal,self.f.env)
  self.assertTrue(self.f.result['passed']);self.assertFalse(self.f.result['public_probe']['available'])
  self.assertFalse(any(n=='step' for n,_ in self.f.calls));self.assertNotIn('probe_expected',self.f.result)
 def test_bad_schema_rejects_before_extra_guest_step(self):
  self.f.bad_schema=True
  with self.assertRaises(AssertionError):exec(terminal,self.f.env)
  self.assertFalse(self.f.result['passed']);self.assertFalse(any(n=='step' for n,_ in self.f.calls))
 def test_bad_probe_count_cannot_publish_main_success(self):
  self.f.bad_probe='count'
  with self.assertRaises(AssertionError):exec(terminal,self.f.env)
  self.assertFalse(self.f.result['passed'])
 def test_bad_probe_state_cannot_publish_main_success(self):
  self.f.bad_probe='state'
  with self.assertRaises(AssertionError):exec(terminal,self.f.env)
  self.assertFalse(self.f.result['passed'])
 def test_bad_probe_ram_cannot_publish_main_success(self):
  self.f.bad_probe='ram'
  with self.assertRaises(AssertionError):exec(terminal,self.f.env)
  self.assertFalse(self.f.result['passed'])
 def test_negative_requests_use_nine_public_calls_and_preserve_endpoint_and_generation(self):
  self.f.frame=445;self.f.env['negative_checks']()
  self.assertTrue(self.f.result['negative_checks_passed']);self.assertEqual(len(self.f.result['negative_checks']),9);self.assertTrue(all(c['rejected'] for c in self.f.result['negative_checks']));self.assertEqual(self.f.closed,1)
 def test_unexpected_negative_success_stops_before_verdict(self):
  self.f.reject_all=False;self.f.frame=445
  with self.assertRaises(AssertionError):self.f.env['negative_checks']()
  self.assertNotIn('negative_checks_passed',self.f.result);self.assertFalse(self.f.result['passed'])
 def test_negative_state_mutation_rejects(self):
  self.f.frame=445;self.f.bad_observe=True
  with self.assertRaises(AssertionError):self.f.env['negative_checks']()
  self.assertNotIn('negative_checks_passed',self.f.result)
 def test_negative_generation_replacement_rejects_and_closes_handle(self):
  self.f.frame=445;self.f.bad_native=True
  with self.assertRaises(AssertionError):self.f.env['negative_checks']()
  self.assertNotIn('negative_checks_passed',self.f.result);self.assertEqual(self.f.closed,1)
unittest.main()
