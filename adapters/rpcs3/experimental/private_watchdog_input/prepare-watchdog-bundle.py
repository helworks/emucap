#!/usr/bin/env python3
"""Prepare only the distinct generation-owned watchdog policy bundle."""
from pathlib import Path
import argparse,os
ABI='emucap-private-watchdog-before-fxo-v1';POLICY='excluded-from-birth-v1';PIN='2d103407f8715a4feff64012bd2d195878965822'
def prepare(root):
 root=Path(root).absolute()
 if root.resolve()!=root or not root.is_dir():raise SystemExit('canonical existing generation required')
 target=root/'watchdog-policy.bundle';raw=(ABI+'\n'+POLICY+'\n'+PIN+'\n'+str(root)+'\n').encode()
 fd=os.open(target,os.O_WRONLY|os.O_CREAT|os.O_EXCL|os.O_NOFOLLOW,0o600)
 with os.fdopen(fd,'wb') as stream:stream.write(raw)
 return target
if __name__=='__main__':
 p=argparse.ArgumentParser();p.add_argument('generation',type=Path);a=p.parse_args();print(prepare(a.generation))
