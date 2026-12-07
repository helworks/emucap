#!/bin/bash
set -euo pipefail
ROOT=/home/helena/dev/helworks-emu
TAG=${1:?fresh build tag required}
cd "$ROOT/emucap"
python3 "$ROOT/harness/continuation/xenia-prepare-build.py" "$TAG"
cmake --build adapters/xenia/work/xenia-canary/build --config Release --target xenia-app -- -j2
python3 "$ROOT/harness/continuation/xenia-prepare-build.py" "$TAG" --receipt-only
export XENIA_BUILD_EVIDENCE_TAG=$TAG
python3 - <<'FREEZE'
from pathlib import Path
import hashlib,json,shutil
r=Path('/home/helena/dev/helworks-emu');a=r/'emucap/adapters/xenia'
import os
p=r/'evidence/continuation-linux'/('xenia-'+os.environ['XENIA_BUILD_EVIDENCE_TAG']+'-inputs.json');j=json.loads(p.read_text())
binary=r/j['binary']['path'];digest=hashlib.sha256(binary.read_bytes()).hexdigest();assert digest==j['binary']['sha256']
out=a/'work/proof-binaries'/digest;out.mkdir(exist_ok=False)
for source,name,mode in [(binary,'xenia_canary',0o555),(a/'host/emucap-xenia-host','emucap-xenia-host',0o555),(p,'inputs.json',0o444)]:
 target=out/name;shutil.copyfile(source,target);target.chmod(mode)
assert hashlib.sha256((out/'xenia_canary').read_bytes()).hexdigest()==digest
print(json.dumps({'binary_sha256':digest,'bundle':str(out),'native_guest':False}))
FREEZE
