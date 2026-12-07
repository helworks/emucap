"""Exercise both actual driver success callsites against the real Outcome contract."""
from pathlib import Path
import ast,importlib.util,threading,unittest
HERE=Path(__file__).resolve().parent;source=HERE/'execution-demodisc.py'
tree=ast.parse(source.read_text());blocks=[]
for node in ast.walk(tree):
 for _,value in ast.iter_fields(node):
  if not isinstance(value,list):continue
  for i,stmt in enumerate(value):
   if not isinstance(stmt,ast.stmt):continue
   if isinstance(stmt,(ast.Assert,ast.Expr)) and any(isinstance(c,ast.Call) and isinstance(c.func,ast.Attribute) and isinstance(c.func.value,ast.Name) and c.func.value.id=='outcome' and c.func.attr=='success' for c in ast.walk(stmt)):
    body=[stmt]
    if isinstance(stmt,ast.Expr):body.append(value[i+1])
    blocks.append(compile(ast.fix_missing_locations(ast.Module(body=body,type_ignores=[])),str(source),'exec'))
assert len(blocks)==2,'both actual main/cross success callsites must be exercised'
spec=importlib.util.spec_from_file_location('real_outcome',HERE/'execution_watchdog.py');module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
class Publishing(unittest.TestCase):pass
def accepted(index):
 def test(self):
  result={'passed':False};outcome=module.Outcome(result,lambda:None,threading.RLock())
  exec(blocks[index],{'result':result,'outcome':outcome})
  self.assertIs(result['passed'],True);self.assertIs(result['control_scope_passed'],True)
 return test
def rejected(index):
 def test(self):
  result={'passed':False};outcome=module.Outcome(result,lambda:None,threading.RLock());outcome.inconclusive('operational cancellation fixture')
  with self.assertRaises(AssertionError):exec(blocks[index],{'result':result,'outcome':outcome})
  self.assertIs(result['passed'],False);self.assertIs(result['operational_inconclusive'],True)
 return test
for i in range(2):
 setattr(Publishing,'test_endpoint_'+str(i)+'_accepted',accepted(i))
 setattr(Publishing,'test_endpoint_'+str(i)+'_cancelled',rejected(i))
unittest.main()
