"""Wire the owned replay API after the reviewed Native/MCP bridge recipe.

External integration prototype only. Does not enable state capability or fill
missing witness domains. Every seam is exact and the transform is single use.
"""
from pathlib import Path


def transform(text):
    def one(old, new):
        nonlocal text
        if text.count(old) != 1:
            raise ValueError('owned replay bridge seam differs: ' + old[:80])
        text = text.replace(old, new, 1)

    one('#include "Emu/emucap/native_mcp_input.h"\n',
        '#include "Emu/emucap/native_mcp_input.h"\n#include "Emu/emucap/mcp_replay_ingress.h"\n')
    one('class Rpcs3Backend : public emucap_producer::Backend {\n', r'''
bool observe_owned_replay_witness(const emucap_rpcs3::native_boundary::Frozen& boundary,
    const emucap_rpcs3::mcp::ReadBorrow& borrow,
    emucap_rpcs3_replay::ObservedWitness& witness,std::string& error) {
    if(!borrow.verify(error)||!boundary.check(error))return false;
    emucap_rpcs3::observe::Partial partial;
    emucap_rpcs3::mcp::Observation input;
    const bool captured=emucap_rpcs3::observe::capture_ram_cpu_inventory(
        [&]{return boundary.check(error);},boundary.generation,partial,error,&borrow,&input);
    const bool held=borrow.verify(error)&&boundary.check(error);
    if(!captured||!held)return false;
    witness={};witness.domains[0]=partial.ram;witness.domains[1]=partial.cpu;
    // The actual collector still lacks complete kernel/devices witnesses.
    return borrow.verify(error)&&boundary.check(error);
}
class Rpcs3Backend : public emucap_producer::Backend {
public:
    bool capture_replay_identity(emucap_rpcs3_replay::identity::Identity& out,std::string& error) const {
        return emucap_rpcs3_replay::identity::capture_runtime(content_,out,error);
    }
''')
    one('\tbool save_state(std::vector<uint8_t>& bytes, std::string& error) override {\n', r'''    bool save_state(std::vector<uint8_t>& bytes, std::string& error) override {
        if(emucap_rpcs3::native_mcp_input::requested()) {
            bytes.clear();auto held=pin_controller_hold();
            if(!g_producer||!held){error="MCP save lacks its actual controller/Producer";return false;}
            const auto target=g_producer->input_target();
            emucap_rpcs3::native_boundary::Frozen boundary(held,target);
            return emucap_rpcs3::native_replay::save_owned(boundary,target,bytes,error);
        }
''')
    old = '''\t\t\tif (!emucap_producer::read_file(replay_path, bytes, error) || !emucap_rpcs3::native_replay::begin(bytes, g_producer->handoff_frame(), error)) return false;
\t\t\tunsetenv("EMUCAP_RPCS3_REPLAY");
\t\t\thalt();
\t\t\tconst auto p = emucap_rpcs3::native_scheduler::checkpoint();
\t\t\temucap_rpcs3::native_boundary::Frozen initial{{p.tick, p.actor, p.sequence}, pause_generation_, halted_rsx_};
\t\t\tif (!emucap_rpcs3::native_replay::initial_checkpoint(initial, error)) return false;
\t\t\tif (emucap_rpcs3::native_replay::active()) unhalt();
\t\t\tif (!emucap_rpcs3::native_replay::wait_until_target(error)) return false;'''
    one(old, r'''            if(!emucap_producer::read_file(replay_path,bytes,error))return false;
            if(emucap_rpcs3::native_mcp_input::requested()) {
                emucap_producer::InputCommit selected;
                if(!emucap_rpcs3::mcp_replay_ingress::prepare_restore(
                    *g_producer,bytes,g_producer->handoff_frame(),selected,error))return false;
                halt();
                {
                    auto held=pin_controller_hold();
                    if(!held){error="MCP replay lacks its actual initial controller";return false;}
                    const auto target=g_producer->input_target();
                    emucap_rpcs3::native_boundary::Frozen initial(held,target);
                    if(!emucap_rpcs3::native_replay::begin_owned(initial,target,bytes,
                        g_producer->handoff_frame(),selected,error))return false;
                    if(!emucap_rpcs3::native_replay::initial_checkpoint(initial,error))return false;
                } // All local Frozen/owner pins end BEFORE unhalt or a CPU wait.
            } else {
                if(!emucap_rpcs3::native_replay::begin(bytes,g_producer->handoff_frame(),error))return false;
                halt();
                {
                    const auto p=emucap_rpcs3::native_scheduler::checkpoint();
                    emucap_rpcs3::native_boundary::Frozen initial{{p.tick,p.actor,p.sequence},pause_generation_,halted_rsx_};
                    if(!emucap_rpcs3::native_replay::initial_checkpoint(initial,error))return false;
                }
            }
            unsetenv("EMUCAP_RPCS3_REPLAY");
            if(emucap_rpcs3::native_replay::active())unhalt();
            if(!emucap_rpcs3::native_replay::wait_until_target(error))return false;''')
    old = '''\temucap_rpcs3::native_replay::configure([] { return g_flips.load(); }, observe_replay_witness,
\t\t[](uint64_t mask) { g_backend->apply_input_raw(mask); },
\t\t[](uint64_t mask) { if (!g_producer) return false; g_producer->restore_input_override(mask); return g_producer->notify_restore_validated(); });'''
    one(old, r'''    if(emucap_rpcs3::native_mcp_input::requested()) {
        std::string error;
        if(!emucap_rpcs3::native_replay::configure_owned([]{return g_flips.load();},
            observe_owned_replay_witness,
            [](const emucap_rpcs3::mcp::ReadBorrow& borrow,
               const emucap_producer::InputReceipt& receipt,std::string& why) {
                if(!g_producer){why="MCP replay Producer lifetime ended";return false;}
                return emucap_rpcs3::mcp_replay_ingress::notify_validated(
                    emucap_rpcs3::mcp::gate(),*g_producer,borrow,receipt,why);
            },error,[](emucap_rpcs3_replay::identity::Identity& out,std::string& why) {
                if(!g_backend){why="RPC replay backend lifetime ended";return false;}
                return g_backend->capture_replay_identity(out,why);
            }))throw std::runtime_error(error);
    } else {
        emucap_rpcs3::native_replay::configure([]{return g_flips.load();},observe_replay_witness,
            [](uint64_t mask){g_backend->apply_input_raw(mask);},
            [](uint64_t mask){if(!g_producer)return false;g_producer->restore_input_override(mask);
                return g_producer->notify_restore_validated();},
            [](emucap_rpcs3_replay::identity::Identity& out,std::string& why) {
                if(!g_backend){why="RPC replay backend lifetime ended";return false;}
                return g_backend->capture_replay_identity(out,why);
            });
    }''')
    return text


if __name__ == '__main__':
    import sys
    p = Path(sys.argv[1])
    p.write_text(transform(p.read_text()))
