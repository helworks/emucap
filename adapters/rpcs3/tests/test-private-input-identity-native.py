#!/usr/bin/env python3
"""Compile exact Native getters/parser against real types, no Native emulator."""
from pathlib import Path
import importlib.util,json,subprocess,sys
sys.dont_write_bytecode=True
here=Path(__file__).resolve().parent;adapter=here.parent;source=adapter/'work/rpcs3'
if not Path('/.dockerenv').is_file():raise SystemExit('Docker SDK fixture only')
spec=importlib.util.spec_from_file_location('identity_fixture',here/'private_input_exec_test.py')
fixture=importlib.util.module_from_spec(spec);spec.loader.exec_module(fixture)
evidence=Path(sys.argv[1])
def function(relative,signature):
    text=(source/relative).read_text();start=text.index(signature);end=text.index('\n}\n',start)+3
    return text[start:end]
sysutil='rpcs3/Emu/Cell/Modules/cellSysutil.cpp'
extras='#include "Emu/System.h"\n#include "Emu/system_config.h"\n#include "Emu/Io/KeyboardHandler.h"\n#include "Emu/VFS.h"\n#include "Utilities/StrUtil.h"\n#include "Emu/Cell/Modules/cellSysutil.h"\n#include "Emu/Cell/lv2/sys_ss.h"\n'
for typename,relative in [('CellSysutilLang',sysutil),('CellSysutilLicenseArea',sysutil),('CellSysutilParamId',sysutil),
                         ('CellKbMappingType','rpcs3/Emu/Io/KeyboardHandler.cpp')]:
    extras+='template<>\n'+function(relative,'void fmt_class_string<'+typename+'>::format')+'\n'
extras+='LOG_CHANNEL(cellSysutil);\nLOG_CHANNEL(sys_ss);\n'
nickname=function(sysutil,'error_code cellSysutilGetSystemParamString(')
extras+='[[gnu::always_inline]] inline '+nickname+'\n'
extras+=function('rpcs3/Emu/Cell/lv2/sys_ss.cpp','error_code sys_ss_get_open_psid(')+'\n'
assert 'random' not in extras and 'g_cfg.sys.console_psid.get()' in extras
script=(here/'test-private-input-config.sh').read_text();program=script.split("<<'PY'\n",1)[1].rsplit('\nPY',1)[0]
program=program.replace("'rpcs3/Emu/system_config_types.cpp','rpcs3/Emu/Io/pad_config_types.cpp'", "'rpcs3/Emu/system_config_types.cpp','rpcs3/Emu/Io/pad_config_types.cpp','rpcs3/Emu/system_config.cpp'")
program=program.replace("here/'private_input_config_test.cpp'","here/'private_identity_native_test.cpp'")
needle="+formatter+'\n'".replace('\n','\\n')
assert program.count(needle)==1
program=program.replace(needle,needle+'+'+repr(extras)+"+'\\n'")
# Pass the exact generated wrapper config to the real parser fixture.
policy=fixture.wrapper._select_main(fixture.BASE.encode())
program=program.replace("with tempfile.TemporaryDirectory(prefix='rpcs3-private-config-sdk-') as td:",
    "(evidence/'native-getters.inc').write_text("+repr(extras)+")\n"+
    "(evidence/'selected-config.yml').write_bytes("+repr(policy)+")\n"+
    "with tempfile.TemporaryDirectory(prefix='rpcs3-private-config-sdk-') as td:")
program=program.replace("subprocess.run([str(binary)],check=True)","subprocess.run([str(binary),str(evidence/'selected-config.yml')],check=True)")
subprocess.run([sys.executable,'-B','-',str(here),str(evidence)],input=program,text=True,check=True)
