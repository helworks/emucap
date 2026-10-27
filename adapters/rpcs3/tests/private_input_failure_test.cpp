// Inject a real allocation failure after the actual incremental IO parser has
// changed its first target. This exercises load_existing, never a fake view.
#include "private_input_config_v1.h"
#include <cstdlib>
#include <new>
#include <iostream>
static cfg_root::node_io* observed_io;
static bool fail_after_store;
void* operator new(std::size_t count)
{
    if(fail_after_store && observed_io && observed_io->keyboard.get()==keyboard_handler::null)
    {fail_after_store=false;throw std::bad_alloc();}
    if(void* p=std::malloc(count?count:1))return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept {std::free(p);}
void operator delete(void* p,std::size_t) noexcept {std::free(p);}
int main()
{
    cfg::node root;cfg_root::node_io io(&root);cfg_input input;
    io.keyboard.set(keyboard_handler::basic);io.mouse.set(mouse_handler::basic);
    input.player[0]->handler.set(pad_handler::keyboard);
    const auto input_before=input.to_string();
    const std::string io_policy="Keyboard: \"Null\"\nMouse: \"Null\"\nMove: \"Null\"\nMouse-based gyro enabled: false\n";
    std::string players;
    for(unsigned i=1;i<=7;++i)players+="Player "+std::to_string(i)+" Input:\n  Handler: \"Null\"\n  Device: \"Null\"\n  Buddy Device: \"\"\n";
    emucap_rpcs3::private_input_config_v1::Prepared output;output.input_after="sentinel";
    const auto original=output;std::string error;
    observed_io=&io;fail_after_store=true;
    const bool loaded=emucap_rpcs3::private_input_config_v1::load_existing(io,input,io_policy,players,output,error);
    if(loaded || fail_after_store || io.keyboard.get()!=keyboard_handler::null ||
       input.to_string()!=input_before || output!=original || error.empty())
    {
        std::cerr<<"loaded="<<loaded<<" armed="<<fail_after_store<<" keyboard="<<static_cast<unsigned>(io.keyboard.get())
            <<" input_same="<<(input.to_string()==input_before)<<" output_same="<<(output==original)<<" error="<<error<<'\n';
        return 1;
    }
    std::cout<<"Actual Native allocation failure after IO store returns false; input/output preserved; no rollback claimed\n";
    std::cout<<"System recipe routes false to boot-restricted before backup/seal/Pad birth (separate source gate); Native boot not run\n";
}
