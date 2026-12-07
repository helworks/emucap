"""Opt-in Native SPU source binding only; never enables public save/load."""
from pathlib import Path
import importlib.util,subprocess
MODE='mailbox-dma-exit-v1'
ABI='emucap-native-spu-mailbox-dma-exit-v1'
SYMBOL='emucap_native_spu_vertical_abi_v1'
UNITS=('rpcs3/Emu/Cell/SPUCommonRecompiler.cpp','rpcs3/Emu/Cell/SPUInterpreter.cpp',
 'rpcs3/Emu/Cell/SPUThread.cpp','rpcs3/Emu/Cell/lv2/sys_spu.cpp','rpcs3/Emu/CPU/CPUThread.cpp')
REQUIRED={'--native-mcp','--cold-controller','--class-collection','--private-watchdog',
 '--static-profile','--own-fields','--private-input','--private-nousb','--raw-spu-lease',
 '--sysio-continuation','--fxo-lifetime','--rsx-turns','--hle-vblank'}
def validate_options(argv):
 enabled='--native-spu-vertical' in argv;sdk='--native-spu-vertical-sdk' in argv
 if sdk and not enabled:raise ValueError('SPU SDK requires explicit SPU source opt-in')
 if enabled and REQUIRED-set(argv):raise ValueError('SPU vertical requires actual existing Native owner pipeline: '+','.join(sorted(REQUIRED-set(argv))))
 if sdk and '--link' in argv:raise ValueError('SPU syntax projection cannot link')
 if sdk and any(x in argv for x in ('--native-vfs-sdk','--assembled-mcp-sdk','--private-watchdog-sdk')):raise ValueError('select only one explicit SDK projection')
 return enabled,sdk
def apply(adapter,sdk,overlay):
 recipe=Path(adapter)/'experimental/apply-native-spu-vertical-hooks.py'
 spec=importlib.util.spec_from_file_location('native_spu_recipe',recipe)
 module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
 result=module.prepare(Path(sdk),Path(overlay))
 if {u['relative'] for u in result['units']}!=set(UNITS):raise ValueError('SPU exact Native hook unit set mismatch')
 return result
def route_pairs(pairs,overlay):
 return list(pairs)+[(Path(overlay)/unit,'/'+unit) for unit in UNITS]
def require_abi(binary,nm='nm'):
 rows=subprocess.check_output([nm,'--defined-only',str(binary)],text=True)
 found=[line.split() for line in rows.splitlines() if line.split() and line.split()[-1]==SYMBOL]
 if len(found)!=1 or len(found[0])<3 or found[0][-2]!='T':raise ValueError('SPU Native strong ABI marker absent/ambiguous')
 if ABI.encode() not in Path(binary).read_bytes():raise ValueError('SPU Native runtime ABI literal absent')
 return ' '.join(found[0])
