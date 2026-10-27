"""Compile the actual const RSX method-bank projection with the pinned native ABI flags."""
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

adapter = Path(__file__).resolve().parents[1]
source = adapter / 'work/rpcs3'
build = source / 'build-emucap'
pin = '2d103407f8715a4feff64012bd2d195878965822'
assert subprocess.check_output(['git', '-C', str(source), 'rev-parse', 'HEAD'], text=True).strip() == pin
graph = (build / 'build.ninja').read_text()
target = 'build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/RSX/RSXThread.cpp.o: '
assert graph.count(target) == 1
block = graph.split(target, 1)[1].split('\n\n', 1)[0]
settings = dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$', block, re.M))
assert len(settings) == 3
cache = (build / 'CMakeCache.txt').read_text()
compiler = re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$', cache, re.M).group(1)
with tempfile.TemporaryDirectory(prefix='rpc-rsx-native-') as temporary:
    unit = Path(temporary) / 'probe.cpp'
    unit.write_text('#include "stdafx.h"\n#include "Emu/RSX/rsx_methods.h"\n'
                    '#include "emucap_rpcs3_rsx.h"\n'
                    'bool capture_actual(const rsx::rsx_state& native, std::vector<uint32_t>& out, std::string& error) {\n'
                    ' return emucap_rpcs3::rsx::capture_method_bank(native,out,error);\n}\n'
                    'static_assert(std::tuple_size<decltype(rsx::rsx_state::registers)>::value == 16384);\n'
                    'static_assert(std::tuple_size<decltype(rsx::rsx_state::transform_constants)>::value == 512);\n')
    arguments = [compiler]
    for key in ('DEFINES', 'FLAGS', 'INCLUDES'):
        arguments += shlex.split(settings[key])
    arguments += ['-O0', '-fno-lto', '-fsyntax-only', '-I' + str(adapter / 'host'), str(unit)]
    subprocess.run(arguments, cwd=build, check=True)
print('RSX native const projection: actual pinned register/transform types and cached ABI flags passed')
