// SPDX-License-Identifier: GPL-2.0-or-later
// Included after the byte-exact Native pad_get_data body and external seams.
unsigned checks=0,failures=0;
void check(bool condition,const char* message)
{
    ++checks;if(!condition){++failures;std::cerr<<"FAIL: "<<message<<'\n';}
}
int main()
{
    namespace input=emucap_rpcs3::native_input_profile;
    auto native_ctor=std::make_shared<Pad>(pad_handler::null,0,CELL_PAD_STATUS_CONNECTED,
        CELL_PAD_CAPABILITY_HP_ANALOG_STICK,CELL_PAD_DEV_TYPE_STANDARD);
    check(native_ctor->data.button[4]==0&&native_ctor->m_sticks_external[0].m_offset==0,
        "fixture must expose real Native constructor defaults");
    for(unsigned mode=0;mode<3;++mode)
    {
        for(unsigned port=0;port<7;++port)fixture::thread.pads[port]=input::make_pad_v1(port);
        fixture::thread.info={1,0,false};fixture::config.port_setting.fill(0);
        fixture::config.max_connect=1;
        fixture::config.reported_info[0].port_status=CELL_PAD_STATUS_CONNECTED;
        fixture::g_emucap_pad_active=mode!=0;
        fixture::g_emucap_pad_digital1=mode==2 ? CELL_PAD_CTRL_START : 0;
        fixture::g_emucap_pad_digital2=mode==2 ? CELL_PAD_CTRL_CROSS : 0;
        for(unsigned axis=4;axis<8;++axis)
            check(fixture::thread.pads[0]->data.button[axis]==128,
                "actual birth backing must already be neutral before first read");
        CellPadData first{};
        // No ClearBuf/ignore-input before this actual Native first read.
        fixture::pad_get_data(0,&first);
        check(first.len==CELL_PAD_LEN_CHANGE_DEFAULT,"first public data length before ClearBuf");
        check(first.button[0]==0&&first.button[1]==0x74,"actual public data header");
        for(unsigned axis=4;axis<8;++axis)
        {
            std::cout<<"actual first read mode="<<mode<<" axis="<<axis<<" value="<<u16(first.button[axis])<<'\n';
            check(first.button[axis]==128,"actual first-read analog must be neutral before ClearBuf");
            check(fixture::thread.pads[0]->data.button[axis]==128,"Native backing must be neutral");
            check(fixture::thread.pads[0]->m_sticks[axis-4].m_offset==axis,
                "Native internal stick offset");
            check(fixture::thread.pads[0]->m_sticks_external[axis-4].m_offset==axis,
                "Native external stick offset");
        }
        check(first.button[2]==fixture::g_emucap_pad_digital1.load()&&
            first.button[3]==fixture::g_emucap_pad_digital2.load(),"actual digital override unchanged");
        check(!fixture::thread.pads[0]->m_buffer_cleared,"actual read consumes initial history");
        CellPadData unchanged{};fixture::pad_get_data(0,&unchanged);
        check(unchanged.len==CELL_PAD_LEN_NO_CHANGE,"actual second read preserves no-change history");
        fixture::thread.pads[0]->m_sticks_external[3].m_value=23;
        CellPadData changed{};fixture::pad_get_data(0,&changed);
        check(changed.len==CELL_PAD_LEN_CHANGE_DEFAULT&&changed.button[7]==23,
            "actual external backing offset must drive subsequent reads without masking");
        for(unsigned port=1;port<7;++port)
            check(fixture::thread.pads[port]&&!fixture::thread.pads[port]->is_connected(),
                "six absent ports retain genuine Native backing");
        const auto& pad=*fixture::thread.pads[0];
        check(pad.is_connected()&&pad.m_pad_handler==pad_handler::null&&pad.copilots.empty(),
            "Native virtual port connected independently of NullPadHandler");
        check(!(pad.m_device_capability&(CELL_PAD_CAPABILITY_SENSOR_MODE|CELL_PAD_CAPABILITY_PRESS_MODE|
            CELL_PAD_CAPABILITY_ACTUATOR)),"unsupported physical capabilities exposed");
        check(pad.data.button[63]==0&&pad.move_data.quaternion[3]==1.0f,
            "actual Native history tail and Move constructor preserved");
    }
    std::cout<<checks<<" actual Native Pad/get-data checks, failures="<<failures<<'\n';
    return failures ? 1 : 0;
}
