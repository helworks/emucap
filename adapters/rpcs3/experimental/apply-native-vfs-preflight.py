"""Common bridge preflight, including Native builds without the VFS module."""
from pathlib import Path
CPP=r'''// EMUCAP_VFS_BUILD_PREFLIGHT_V1_BEGIN
extern "C" bool emucap_rpcs3_vfs_build_v1() {
#ifdef EMUCAP_RPCS3_NATIVE_VFS_V1
 return true;
#else
 return false;
#endif
}
static void emucap_rpcs3_check_vfs_build_v1() {
#ifndef EMUCAP_RPCS3_NATIVE_VFS_V1
 if(std::getenv("EMUCAP_RPCS3_VFS_PROFILE")||std::getenv("EMUCAP_RPCS3_VFS_BASE")||
    std::getenv("EMUCAP_RPCS3_VFS_HANDOFF"))
  throw std::runtime_error("Native VFS profile requested from executable without compiled VFS ABI v1");
#endif
}
// EMUCAP_VFS_BUILD_PREFLIGHT_V1_END
'''
CALL='\temucap_rpcs3_check_vfs_build_v1();\n'
START='void emucap_rpcs3_start(const std::string& content) {\n'
def transform(text):
    if '// EMUCAP_VFS_BUILD_PREFLIGHT_V1_BEGIN' in text:
        if text.count(CPP)!=1 or text.count(START+CALL)!=1:
            raise ValueError('existing VFS build preflight differs')
        return text
    if text.count(START)!=1:
        raise ValueError('VFS common startup seam differs')
    return text.replace(START,CPP+'\n'+START+CALL,1)
if __name__=='__main__':
    import sys
    path=Path(sys.argv[1]);path.write_text(transform(path.read_text()))
