#include "emucap_vita_opaque.h"
#include <array>
#include <cassert>
#include <memory>
#include <vector>
struct Payload { std::vector<int> values; std::unique_ptr<int> native; };
struct SelfFreeing {
    struct Params { int callback=17, user=23; } params;
    bool *destroyed;
    ~SelfFreeing() { params.callback=0; params.user=0; *destroyed=true; }
};
int main() {
    int machine=0, other=0;
    std::array<unsigned char,128> guest{}; const auto original=guest;
    auto &store=emucap_vita::opaque_store<Payload>();
    auto *p=store.get(&machine,0x81000000);
    new(p) Payload{{2,3,5},std::make_unique<int>(17)};
    assert(store.get(&machine,0x81000000)==p);
    assert(emucap_vita::opaque_store<const Payload>().get(&machine,0x81000000)==p);
    assert(store.address(&machine,p)==0x81000000);
    assert(store.get(&other,0x81000000)!=p);
    assert(guest==original); // Host ownership/vector pointers never enter guest RAM.
    p->~Payload();
    new(p) Payload{{7},std::make_unique<int>(29)};
    assert(store.get(&machine,0x81000000)->values[0]==7);
    assert(store.address(&machine,p)==0x81000000);
    p->~Payload();
    assert(!store.get(&machine,0));
    // Shader-patcher destruction aliases the callback owner and destroyed payload.
    // Capture callback arguments before its destructor ends their lifetime.
    alignas(SelfFreeing) unsigned char storage[sizeof(SelfFreeing)];
    bool destroyed=false, released=false;
    auto *self=new(storage) SelfFreeing{{17,23},&destroyed};
    emucap_vita::destroy_opaque(self,self->params,[&](const auto &params) {
        assert(destroyed && params.callback==17 && params.user==23);
        released=true;
    });
    assert(released);
}
