// Actual cfg_root globals, Native parser, whole production getter bodies,
// Native vm::ptr and BE fields; isolated VM backing/diagnostic logging only.
#include "Emu/system_config.h"
#include "Emu/Cell/lv2/sys_ss.h"
#include <fstream>
#include <iostream>
namespace vm {alignas(4096) u8 fixture_memory[16384]{};u8* const g_base_addr=fixture_memory;}
int main(int argc,char** argv)
{
    if(argc!=2)return 1;
    std::ifstream file(argv[1]);const std::string bytes((std::istreambuf_iterator<char>(file)),{});
    if(!g_cfg.from_string(bytes) || g_cfg.sys.system_name.to_string()!="RPCS3-EMUCAP" ||
       g_cfg.sys.console_psid.get()==u128{})return 2;
    const auto full=g_cfg.to_string();
    const auto nickname=vm::ptr<char>::make(4096);
    if(cellSysutilGetSystemParamString(CELL_SYSUTIL_SYSTEMPARAM_ID_NICKNAME,nickname,CELL_SYSUTIL_SYSTEMPARAM_NICKNAME_SIZE)!=CELL_OK ||
       std::string(nickname.get_ptr())!="RPCS3-EMUCAP")return 3;
    const auto psid=vm::ptr<CellSsOpenPSID>::make(8192);
    if(sys_ss_get_open_psid(psid)!=CELL_OK)return 4;
    // The configured 128-bit literal is 16 bytes: EMUCAP-INPUT-001.
    const std::string exact="EMUCAP-INPUT-001";
    static_assert(sizeof(CellSsOpenPSID)==16);
    if(exact.size()!=16 || std::memcmp(psid.get_ptr(),exact.data(),16))return 5;
    g_cfg.from_default();
    if(!g_cfg.from_string(bytes) || g_cfg.to_string()!=full)return 6;
    std::cout<<"Actual cfg_root parser + Native nickname/open-PSID getters return explicit nonzero 16 Guest bytes; full config stable after default/override\n";
}
