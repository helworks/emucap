"""Compile actual VTST/helper/ALU methods with a numeric SPIR-V builder test double."""
from pathlib import Path
import os
import re
import subprocess
import tempfile

root=Path(__file__).resolve().parents[1]
source=root/'work/Vita3K/vita3k/shader'
branch=(source/'src/translator/branch_cond.cpp').read_text()
alu=(source/'src/translator/alu.cpp').read_text()
entry=(source/'src/usse_translator_entry.cpp').read_text()
pattern=re.search(r'INST\(&V::vtst, "VTST \(\)", "([^"]+)"\)',entry).group(1)
assert len(pattern)==64
helpers=branch[branch.index('static Opcode decode_test_inst('):branch.index('spv::Id USSETranslatorVisitor::vtst_impl(')]
def method(text, signature):
    start=text.index(signature)
    opening=text.index('{',start)
    depth=1
    end=opening+1
    while depth:
        depth+=(text[end]=='{')-(text[end]=='}')
        end+=1
    return text[start:end]

methods=[method(branch,'spv::Id USSETranslatorVisitor::vtst_impl('),
         method(branch,'bool USSETranslatorVisitor::vtst('),
         method(alu,'spv::Id USSETranslatorVisitor::do_alu_op(')]
text='\n'.join(methods)
declarations=[]
for name in ['vtst_impl','vtst','do_alu_op']:
    match=re.search(r'(?:spv::Id|bool) USSETranslatorVisitor::'+name+r'\(',text)
    signature=text[match.start():text.index('{',match.start())].strip()
    declarations.append(signature.replace('USSETranslatorVisitor::','')+';')
harness=(root/'tests/vtst-values.cpp').read_text().replace('EMUCAP_ACTUAL_DECODER_PATTERN',pattern)
harness=harness.replace('// EMUCAP_ACTUAL_METHOD_DECLARATIONS','\n'.join(declarations))
harness=harness.replace('// EMUCAP_ACTUAL_METHOD_DEFINITIONS',helpers+'\n'+text)
with tempfile.TemporaryDirectory(prefix='vita-vtst-') as temporary:
    directory=Path(temporary);(directory/'util').mkdir()
    (directory/'util/log.h').write_text('#pragma once\nextern int CapturedLogErrors;\ntemplate<class...T>void ErrorLog(const T&...){++CapturedLogErrors;}\n#define LOG_ERROR(...) ErrorLog(__VA_ARGS__)\n#define LOG_WARN(...) ErrorLog(__VA_ARGS__)\n#define LOG_CRITICAL(...) ErrorLog(__VA_ARGS__)\n')
    (directory/'vtst.cpp').write_text(harness)
    subprocess.run(['c++','-std=c++23','-Wall','-Wextra','-Werror','-Wno-unused-parameter',
        '-fsanitize=address,undefined','-fno-sanitize-recover=all',
        '-I',str(directory),'-I',str(source/'include'),str(directory/'vtst.cpp'),
        str(source/'src/usse_decode_helpers.cpp'),'-o',str(directory/'vtst')],check=True)
    subprocess.run([str(directory/'vtst')],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0'))
