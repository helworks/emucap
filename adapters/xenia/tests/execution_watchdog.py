# Operational cleanup copied from the proven all-task ancestry/pidfd protocol; no guest verdict from wall time.
"""Operational watchdog only. Timeout/fault never becomes a Guest verdict."""
from pathlib import Path
import json,os,signal,threading,time
class Outcome:
 def __init__(self,result,save,lock=None):
  self.result=result;self.save=save;self.lock=lock if lock is not None else threading.RLock()
 def inconclusive(self,reason):
  with self.lock:
   self.result['operational_inconclusive']=True
   self.result['operational_reason']=reason
   self.result['passed']=False
   self.save()
 def success(self,**values):
  with self.lock:
   self.result.update(values)
   self.result['passed']=bool(values.get('passed',True)) and not self.result.get('operational_inconclusive',False)
   self.save()
class NativeHandle:
 """A real kernel process reference, never a stale numeric PID signal target."""
 def __init__(self,pid,command):
  self.pid=pid;self.command=command;self.fd=os.pidfd_open(pid,0)
 def send(self,number):
  try:signal.pidfd_send_signal(self.fd,number);return True
  except ProcessLookupError:return False
 def close(self):
  if self.fd>=0:os.close(self.fd);self.fd=-1
def threads(pid):
 result=[]
 try:tasks=list((Path('/proc')/str(pid)/'task').iterdir())
 except (FileNotFoundError,ProcessLookupError):return result
 for task in tasks:
  try:
   stat=(task/'stat').read_text();fields=stat[stat.rindex(')')+2:].split()
   result.append({'tid':int(task.name),'comm':(task/'comm').read_text().strip(),
     'wchan':(task/'wchan').read_text().strip(),'state':fields[0],
     'utime_ticks':int(fields[11]),'stime_ticks':int(fields[12])})
  except (FileNotFoundError,ProcessLookupError):pass
 return result
class Watchdog:
 def __init__(self,client,profile,binary,out,result,save,seconds,outcome=None):
  if not hasattr(os,'pidfd_open') or not hasattr(signal,'pidfd_send_signal'):raise RuntimeError('operational Native watchdog requires real Linux pidfd support')
  self.client=client;self.profile=Path(profile);self.binary=Path(binary).resolve();self.out=Path(out)
  stat=self.binary.stat();self.binary_identity=(stat.st_dev,stat.st_ino,stat.st_size)
  self.result=result;self.save=save;self.seconds=seconds;self.done=threading.Event()
  self.outcome=outcome if outcome is not None else Outcome(result,save)
  self.thread=threading.Thread(target=self.run,daemon=True);self.thread.start()
 def children(self):
  found=[];pending=[self.client.proc.pid];seen=set()
  while pending:
   pid=pending.pop()
   if pid in seen:continue
   seen.add(pid)
   try:tasks=list((Path('/proc')/str(pid)/'task').iterdir())
   except (FileNotFoundError,ProcessLookupError):continue
   ids=[]
   for task in tasks:
    try:ids.extend(int(v) for v in (task/'children').read_text().split())
    except (FileNotFoundError,ProcessLookupError):continue
   found+=ids;pending+=ids
  return found
 def native(self):
  result=[]
  for pid in self.children():
   handle=None
   try:
    # Pin the actual process before reading metadata, then verify membership
    # again. All subsequent signals use this fd, not its reusable PID number.
    handle=NativeHandle(pid,'')
    proc=Path('/proc')/str(pid);command=(proc/'cmdline').read_bytes().replace(bytes([0]),b' ').decode()
    actual=(proc/'exe').stat();identity=(actual.st_dev,actual.st_ino,actual.st_size)
    if (proc/'exe').resolve()==self.binary and identity==self.binary_identity and str(self.profile) in command and pid in self.children():
     handle.command=command;result.append(handle);handle=None
   except (FileNotFoundError,ProcessLookupError,PermissionError):pass
   finally:
    if handle is not None:handle.close()
  return result
 def run(self):
  began=time.monotonic();reason=None;faults=[];sample_at=began
  while not self.done.wait(.25):
   for log in self.profile.rglob('xenia.log'):
    try:lines=log.read_text(errors='replace').splitlines()
    except FileNotFoundError:continue
    faults=[line for line in lines if 'replay diverged' in line or 'unsupported internal Native Xenia' in line]
    if faults:reason='actual Native fault before terminal Guest verdict';break
   if reason:break
   now=time.monotonic()
   if now>=sample_at:
    sample_at=now+2
    owned=self.native()
    try:
     row={'host_elapsed_seconds':now-began,'kind':'operational_progress_only','native_processes':[
       {'pid':h.pid,'threads':threads(h.pid)} for h in owned]}
     with (self.out/'operational-progress.jsonl').open('a') as stream:stream.write(json.dumps(row,sort_keys=True)+'\n')
    finally:
     for handle in owned:handle.close()
   if time.monotonic()-began>=self.seconds:reason='operational deadline exceeded without terminal completion';break
  if self.done.is_set():return
  self.outcome.inconclusive(reason)
  owned=self.native()
  try:
   diagnostic={'schema':1,'kind':'operational_inconclusive','guest_verdict':self.result.get('guest_verdict'),
     'reason':reason,'native_faults':faults,'pending_call':self.result.get('pending_call'),
     'native_processes':[{'pid':handle.pid,'command':handle.command,'threads':threads(handle.pid)} for handle in owned],
     'host_elapsed_seconds':time.monotonic()-began}
   (self.out/'operational-watchdog.json').write_text(json.dumps(diagnostic,sort_keys=True,indent=2)+'\n');self.save()
   for handle in owned:handle.send(signal.SIGTERM)
   if self.done.wait(3):return
   for handle in owned:handle.send(signal.SIGKILL)
   if self.client.proc.poll() is None:self.client.proc.terminate()
  finally:
   for handle in owned:handle.close()
 def finish(self):
  self.done.set();self.thread.join(2)
