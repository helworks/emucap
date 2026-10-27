#include "emucap_vita_opaque.h"
#include <array>
#include <cassert>
#include <memory>
#include <vector>
struct Payload { std::vector<int> values; std::unique_ptr<int> native; };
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
}
