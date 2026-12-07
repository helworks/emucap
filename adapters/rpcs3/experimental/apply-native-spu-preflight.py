"""Common Native boot preflight; keeps the VFS START+CALL pair contiguous."""
from pathlib import Path
CPP=r'''// EMUCAP_SPU_BUILD_PREFLIGHT_V1_BEGIN
extern "C" bool emucap_rpcs3_spu_build_v1() {
#ifdef EMUCAP_RPCS3_NATIVE_SPU_VERTICAL_V1
 return true;
#else
 return false;
#endif
}
static void emucap_rpcs3_check_spu_build_v1() {
 const char* mode=std::getenv("EMUCAP_RPCS3_NATIVE_SPU_VERTICAL");
 if(!mode)return;
 if(std::strcmp(mode,"mailbox-dma-exit-v1")!=0)
  throw std::runtime_error("invalid Native SPU runtime mode before Guest");
#ifndef EMUCAP_RPCS3_NATIVE_SPU_VERTICAL_V1
 throw std::runtime_error("Native SPU mode requested without compiled SPU ABI v1");
#else
 const char* profile=std::getenv("EMUCAP_RPCS3_NATIVE_PROFILE");
 const char* scheduler=std::getenv("EMUCAP_RPCS3_NATIVE_SCHEDULER");
 if(!profile||std::strcmp(profile,"static-ppu-spu-v2")||!scheduler||std::strcmp(scheduler,"development-static-ppu"))
  throw std::runtime_error("Native SPU mode requires actual static birth/scheduler profile");
#endif
}
// EMUCAP_SPU_BUILD_PREFLIGHT_V1_END
'''
START='void emucap_rpcs3_start(const std::string& content) {\n'
VFS_CALL='\temucap_rpcs3_check_vfs_build_v1();\n'
CALL='\temucap_rpcs3_check_spu_build_v1();\n'
def transform(text):
 if '// EMUCAP_SPU_BUILD_PREFLIGHT_V1_BEGIN' in text:
  if text.count(CPP)!=1 or not any(text.count(anchor+CALL)==1 for anchor in (START,START+VFS_CALL)):
   raise ValueError('existing SPU common preflight differs')
  return text
 if text.count(START)!=1:raise ValueError('SPU common start seam missing/ambiguous')
 anchor=START+VFS_CALL if START+VFS_CALL in text else START
 text=text.replace(START,CPP+'\n'+START,1)
 return text.replace(anchor,anchor+CALL,1)
if __name__=='__main__':
 import sys
 path=Path(sys.argv[1]);path.write_text(transform(path.read_text()))
