// SPDX-License-Identifier: GPL-2.0-or-later
// Actual Native cfg_input/node_io and Config.cpp + yaml-cpp, no FXO/Pad/services.
#include "stdafx.h"
#include "private_input_config_v1.h"
#include <iostream>
namespace selection=emucap_rpcs3::private_input_config_v1;
unsigned checks=0;
void check(bool value,const char* why){++checks;if(!value){std::cerr<<why<<'\n';std::exit(1);}}
int main()
{
    cfg::node root;cfg_root::node_io io(&root);cfg_input input;
    io.pad_sleep.set(9123);io.background_input_enabled.set(false);
    input.player7.config.square.from_string(std::string("full\0tail",9));
    const auto before_io=io.to_string(),before_input=input.to_string();
    const std::string policy_io=R"({"Keyboard":"Null","Mouse":"Null","Move":"Null","Mouse-based gyro enabled":false})";
    std::string policy_input="{";
    for(unsigned i=1;i<=7;++i)
    {
        if(i!=1)policy_input+=",";
        policy_input+="\"Player "+std::to_string(i)+" Input\":{\"Handler\":\"Null\",\"Device\":\"Null\",\"Buddy Device\":\"\"}";
    }
    policy_input+="}";
    selection::Prepared out;std::string error;
    check(selection::prepare(io,input,policy_io,policy_input,out,error),error.c_str());
    check(io.to_string()==before_io&&input.to_string()==before_input,"staging mutated actual config");
    check(out.io_before==before_io&&out.input_before==before_input,"full original Native strings omitted");
    check(out.requested_io==policy_io&&out.requested_input==policy_input,"raw requested bytes changed");
    cfg::node target_root;cfg_root::node_io selected_io(&target_root);cfg_input selected_input;
    check(selected_io.from_string(out.io_after)&&selected_input.from_string(out.input_after),"actual Native prepared load");
    check(selected_io.mouse.get()==mouse_handler::null&&selected_io.keyboard.get()==keyboard_handler::null&&
        selected_io.move.get()==move_handler::null&&!bool(selected_io.mouse_based_gyro_enabled),"actual IO policy not selected");
    check(selected_io.pad_sleep.get()==9123&&!bool(selected_io.background_input_enabled),"unrelated actual IO settings lost");
    check(selected_input.player7.config.square.to_string()==std::string("full\0tail",9),"final player complete string tail lost");
    for(auto* player:selected_input.player)
        check(player->handler.get()==pad_handler::null&&player->device.to_string()=="Null"&&
              player->buddy_device.to_string().empty(),"actual seven-player input policy missing");
    check(selected_io.to_string()==out.io_after&&selected_input.to_string()==out.input_after,"resolved full bytes diverged");
    const auto keep=out;
    auto reject=[&](const std::string& a,const std::string& b){
        error.clear();check(!selection::prepare(io,input,a,b,out,error)&&out==keep&&!error.empty(),"invalid policy accepted or output changed");
        check(io.to_string()==before_io&&input.to_string()==before_input,"rejected input mutated originals");
    };
    reject("",policy_input);reject(policy_io,"");
    reject(R"({"Mouse":"Null"})",policy_input);
    reject(R"({"Keyboard":"Null","Mouse":"Basic","Move":"Null","Mouse-based gyro enabled":false})",policy_input);
    reject(R"({"Keyboard":"Null","Mouse":"Null","Move":"Null","Mouse-based gyro enabled":true})",policy_input);
    reject(R"({"Keyboard":"Null","Mouse":"Null","Mouse":"Null","Move":"Null","Mouse-based gyro enabled":false})",policy_input);
    auto missing=policy_input.substr(0,policy_input.rfind(",\"Player 7 Input\""))+"}";reject(policy_io,missing);
    auto final=policy_input;const auto tail=final.rfind("\"Handler\":\"Null\"");
    final.replace(tail,16,"\"Handler\":\"Keyboard\"");reject(policy_io,final);
    final=policy_input;final.insert(final.rfind('}'),",\"Player 8 Input\":{}");reject(policy_io,final);
    final=policy_input;final.insert(final.find("\"Handler\""),"\"Unknown\":1,");reject(policy_io,final);
    reject(policy_io,policy_input+"\n---\n{}");
    // Native from_string is lenient, and validate mutates its target: these are
    // real parser behaviors, explaining why staging must own separate objects.
    cfg_input lenient;check(lenient.from_string("Player 1 Input: {Handler: DefinitelyInvalid}"),"Native parser seam changed");
    check(!lenient.validate("Player 1 Input: {Handler: DefinitelyInvalid}"),"strict Native validation missing");
    check(lenient.validate("Player 1 Input: {Handler: Keyboard}")&&lenient.player1.handler.get()==pad_handler::keyboard,
          "Native validate mutation seam changed");
    cfg::node id_before;
    selection::Prepared loaded;
    check(selection::load_existing(io,input,policy_io,policy_input,loaded,error),error.c_str());
    cfg::node id_after;
    check(id_after.get_id()==id_before.get_id()+1,"runtime selector allocated cfg node IDs");
    check(loaded==keep,"existing-object parser differed from isolated staging");
    check(io.to_string()==keep.io_after&&input.to_string()==keep.input_after,"actual existing config not selected");
    const auto selected_io_bytes=io.to_string(),selected_input_bytes=input.to_string();
    check(!selection::load_existing(io,input,"{}",policy_input,loaded,error),"invalid runtime policy accepted");
    check(io.to_string()==selected_io_bytes&&input.to_string()==selected_input_bytes,"invalid runtime policy changed config");
    std::cout<<checks<<" actual Native config parser/staging checks PASS; no global application or runtime proof\n";
}
