// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "private_input_config_v1.h"
#include "util/yaml.hpp"
#include <set>
#include <stdexcept>

namespace emucap_rpcs3::private_input_config_v1
{
namespace
{
YAML::Node document(std::string_view bytes)
{
    if(bytes.empty() || bytes.size()>1024*1024 || bytes.find('\0')!=std::string_view::npos)
        throw std::runtime_error("missing/oversized/invalid input policy bytes");
    auto documents=YAML::LoadAll(std::string(bytes));
    if(documents.size()!=1 || !documents[0].IsMap()) throw std::runtime_error("one policy map required");
    return documents[0];
}
void keys(const YAML::Node& node,const std::set<std::string>& expected)
{
    if(!node.IsMap()) throw std::runtime_error("policy is not a map");
    std::set<std::string> actual;
    for(const auto& pair:node)
        if(!pair.first.IsScalar() || !actual.insert(pair.first.Scalar()).second)
            throw std::runtime_error("non-scalar/duplicate policy key");
    if(actual!=expected) throw std::runtime_error("missing/unknown policy key");
}
void scalar(const YAML::Node& node,const char* expected)
{
    if(!node.IsScalar() || node.Scalar()!=expected) throw std::runtime_error("divergent private policy value");
}
void policy_shapes(std::string_view io,std::string_view input)
{
    const auto io_doc=document(io),input_doc=document(input);
    keys(io_doc,{"Keyboard","Mouse","Move","Mouse-based gyro enabled"});
    for(const char* key:{"Keyboard","Mouse","Move"}) scalar(io_doc[key],"Null");
    scalar(io_doc["Mouse-based gyro enabled"],"false");
    std::set<std::string> players;
    for(unsigned i=1;i<=7;++i) players.insert("Player "+std::to_string(i)+" Input");
    keys(input_doc,players);
    for(const auto& name:players)
    {
        const auto player=input_doc[name];keys(player,{"Handler","Device","Buddy Device"});
        scalar(player["Handler"],"Null");scalar(player["Device"],"Null");scalar(player["Buddy Device"],"");
    }
}
}
bool prepare(const cfg_root::node_io& actual_io,const cfg_input& actual_input,std::string_view requested_io,
             std::string_view requested_input,Prepared& output,std::string& error)
{
    try
    {
        policy_shapes(requested_io,requested_input);
        Prepared result;
        result.io_before=actual_io.to_string();result.input_before=actual_input.to_string();
        result.requested_io=requested_io;result.requested_input=requested_input;
        cfg::node root;cfg_root::node_io io(&root);cfg_input input;
        // from_string is lenient. Here it only consumes a complete canonical
        // snapshot from the same real Native types, with a byte round-trip.
        if(!io.from_string(result.io_before) || !input.from_string(result.input_before) ||
           io.to_string()!=result.io_before || input.to_string()!=result.input_before)
            throw std::runtime_error("actual Native config did not round-trip completely");
        // validate mutates: only the staging objects may be passed to it.
        if(!io.validate(requested_io) || !input.validate(requested_input))
            throw std::runtime_error("strict Native config validation rejected policy");
        if(io.keyboard.get()!=keyboard_handler::null || io.mouse.get()!=mouse_handler::null ||
           io.move.get()!=move_handler::null || bool(io.mouse_based_gyro_enabled))
            throw std::runtime_error("actual staged IO diverges from private policy");
        for(const auto* player:input.player)
            if(player->handler.get()!=pad_handler::null || player->device.to_string()!="Null" ||
               !player->buddy_device.to_string().empty())
                throw std::runtime_error("actual staged input diverges from seven Null players");
        result.io_after=io.to_string();result.input_after=input.to_string();
        if(actual_io.to_string()!=result.io_before || actual_input.to_string()!=result.input_before)
            throw std::runtime_error("actual config changed during preparation");
        // A repeated read is not a writer/lifetime lease; callers still need
        // actual exclusion. No runtime eligibility is derived from this result.
        output=std::move(result);error.clear();return true;
    }
    catch(const std::exception& exception) {error=exception.what();return false;}
}
bool load_existing(cfg_root::node_io& io,cfg_input& input,std::string_view requested_io,
                   std::string_view requested_input,Prepared& output,std::string& error)
{
    try
    {
        policy_shapes(requested_io,requested_input);
        Prepared result;
        result.io_before=io.to_string();result.input_before=input.to_string();
        result.requested_io=requested_io;result.requested_input=requested_input;
        // All keys and values were checked independently before the Native
        // incremental parser touches existing nodes; no defaults/load fallback.
        if(!io.from_string(requested_io) || !input.from_string(requested_input))
            throw std::runtime_error("Native existing-object input load failed before birth");
        if(io.keyboard.get()!=keyboard_handler::null || io.mouse.get()!=mouse_handler::null ||
           io.move.get()!=move_handler::null || bool(io.mouse_based_gyro_enabled))
            throw std::runtime_error("Native existing IO diverged after load");
        for(const auto* player:input.player)
            if(player->handler.get()!=pad_handler::null || player->device.to_string()!="Null" ||
               !player->buddy_device.to_string().empty())
                throw std::runtime_error("Native existing seven-player input diverged after load");
        result.io_after=io.to_string();result.input_after=input.to_string();
        output=std::move(result);error.clear();return true;
    }
    catch(const std::exception& exception) {error=exception.what();return false;}
}
}
