#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'run through linux-run.sh rpcs3-vulkan-device' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-vulkan-device.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib,os,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]); adapter=here.parent; source=adapter/'work/rpcs3'; build=source/'build-emucap'
paths=[p for p in (source/'rpcs3/Emu/RSX').rglob('*') if p.is_file() and p.suffix in ('.h','.hpp','.inl')]
paths += [build/'build.ninja',source/'rpcs3/Emu/RSX/VK/VKGSRender.cpp',
          adapter/'host/emucap_rpcs3_device.cpp',adapter/'host/emucap_rpcs3_rsx.h']
before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
overlay=out/'overlay'
script=adapter/'experimental/apply-vulkan-device-hooks.py'
subprocess.run(['python3',str(script),str(source),str(overlay)],check=True)
# Idempotence and preservation of another owner's header additions.
header=overlay/'Emu/RSX/VK/VKGSRender.h'
header.write_text(header.read_text()+'\n// vulkan-device-test owner overlay marker\n')
subprocess.run(['python3',str(script),str(source),str(overlay)],check=True)
assert 'owner overlay marker' in header.read_text()
ninja=(build/'build.ninja').read_text()
target='build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/RSX/VK/VKGSRender.cpp.o: '
assert ninja.count(target)==1
block=ninja.split(target,1)[1].split('\n\n',1)[0]
settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',block,re.M));assert len(settings)==3
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
subprocess.run([compiler,'--version'],check=True)
flags=['-I'+str(overlay),'-I'+str(adapter/'host'),'-I'+str(source/'rpcs3/Emu/RSX/VK')]
for key in ('DEFINES','FLAGS','INCLUDES'): flags+=shlex.split(settings[key])
flags+=['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections']
cpp=adapter/'host/emucap_rpcs3_vulkan_device.cpp'
subprocess.run([compiler,*flags,'-c',str(cpp),'-o',str(out/'vulkan-native.o')],cwd=build,check=True)
print('actual native Vulkan const accessor compile PASS',flush=True)
subprocess.run([compiler,*flags,'-DEMUCAP_VULKAN_SIDECAR_ONLY','-c',str(cpp),'-o',str(out/'vulkan-sidecar.o')],cwd=build,check=True)
wrap=['vkDeviceWaitIdle','vkQueueSubmit','vkGetFenceStatus','vkMapMemory','vkCmdCopyImageToBuffer','vkCmdCopyBuffer',
      'vkBeginCommandBuffer','vkDestroyFence','vkDestroyCommandPool','vkDestroyBuffer','vkFreeMemory']
subprocess.run([compiler,*flags,str(here/'vulkan_device_test.cpp'),str(out/'vulkan-sidecar.o'),
                '-Wl,--gc-sections',*[f'-Wl,--wrap={f}' for f in wrap],'-lvulkan','-latomic','-pthread',
                '-o',str(out/'vulkan-test')],cwd=build,check=True)
icds=list(Path('/usr/share/vulkan/icd.d').glob('lvp_icd*.json'))
assert len(icds)==1, f'lavapipe ICD required: {icds}'
env=dict(os.environ,VK_ICD_FILENAMES=str(icds[0]))
subprocess.run([str(out/'vulkan-test')],env=env,check=True)
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==h for p,h in before.items())
print('read-only SHA256 verification PASS:',len(before),'native/baseline inputs; no Ninja/cache writes')
print('build.ninja SHA256',before[build/'build.ninja'])
PY
