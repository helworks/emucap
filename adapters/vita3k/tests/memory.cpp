#include "emucap_vita_memory.h"
#include <cassert>
#include <cstring>
#include <string>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>
struct Allocation { unsigned allocated=0,size=0; };
int main() {
    const size_t page=sysconf(_SC_PAGESIZE);
    unsigned validations=0;
    auto allocated=[&](uint32_t begin,uint32_t end) {
        ++validations;
        return begin<end;
    };
    // The allocator marks the null guard allocated: range validation must reject it first.
    assert(!emucap_vita::valid_ram_range(0,1,page,allocated));
    assert(!emucap_vita::valid_ram_range(page-1,2,page,allocated));
    assert(!emucap_vita::valid_ram_range(UINT32_MAX,1,page,allocated));
    assert(!emucap_vita::valid_ram_range(page,0,page,allocated));
    assert(validations==0);
    assert(emucap_vita::valid_ram_range(page,1,page,allocated));
    assert(validations==1);
    auto *memory=static_cast<unsigned char*>(mmap(nullptr,page*4,PROT_NONE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0));
    assert(memory!=MAP_FAILED);
    assert(mprotect(memory+page,page*2,PROT_READ|PROT_WRITE)==0);
    memory[page]=17; memory[page*2]=25;
    // The null guard is marked allocated just like Vita3K's allocator.
    std::vector<Allocation> table{{1,1},{1,2},{0,0},{0,0}};
    size_t seen=0; unsigned sum=0;
    emucap_vita::allocated_ram(table.data(),table.size(),page,page,[&](uint64_t base,uint64_t size) {
        ++seen;
        for(size_t i=0;i<size;++i) sum+=memory[base+i];
    });
    assert(seen==1 && sum==42);
    munmap(memory,page*4);

    // Batch window declarations: all-or-nothing, aligned, disjoint, sorted, inside 4 GiB.
    using emucap_vita::Window;
    std::vector<Window> w; std::string error;
    assert(emucap_vita::parse_windows(nullptr,4096,w,error) && w.empty());
    assert(emucap_vita::parse_windows("",4096,w,error) && w.empty());
    assert(emucap_vita::parse_windows("0x82000000+0x1000,0x81000000+0x200000",4096,w,error));
    assert(w.size()==2 && w[0].base==0x81000000u && w[0].size==0x200000u && w[1].base==0x82000000u && w[1].size==0x1000u);
    assert(emucap_vita::parse_windows("0xFFFFF000+0x1000",4096,w,error) && w.size()==1);
    const char* bad[]={"0x81000000","0x81000000+0","0x81000001+0x1000","0x81000000+0x1001","0+0x1000",
        "0xFFFFF000+0x2000","0x100000000+0x1000","0x81000000+0x2000,0x81001000+0x1000","0x81000000+0x1000,",
        "x+0x1000","0x81000000+-0x1000"," 0x81000000+0x1000","0x81000000+0x1000z"};
    for(const char* spec:bad) {
        w={{1,1}};
        assert(!emucap_vita::parse_windows(spec,4096,w,error) && w.empty() && !error.empty());
    }
    // Window reads: page by page through the page lookup, whole span validated first.
    std::vector<uint8_t> guest(0x4000);
    for(size_t i=0;i<guest.size();++i) guest[i]=uint8_t(i*7+3);
    const Window win{0x81000000u,0x3000u};
    unsigned lookups=0; bool all_allocated=true;
    auto valid=[&](uint32_t begin,uint32_t end) { return all_allocated && begin>=win.base && end<=win.base+0x4000u; };
    auto page_of=[&](uint32_t a) { ++lookups; return guest.data()+(a-win.base); };
    uint8_t out[0x3000];
    assert(emucap_vita::read_window(win,0xFF0,out,0x20,4096,valid,page_of) && lookups==2);
    assert(std::memcmp(out,guest.data()+0xFF0,0x20)==0);
    assert(emucap_vita::read_window(win,0,out,0x3000,4096,valid,page_of));
    assert(std::memcmp(out,guest.data(),0x3000)==0);
    lookups=0; std::memset(out,0xEE,sizeof out);
    assert(!emucap_vita::read_window(win,0x3000,out,1,4096,valid,page_of));
    assert(!emucap_vita::read_window(win,0x2FFF,out,2,4096,valid,page_of));
    assert(!emucap_vita::read_window(win,0,out,0,4096,valid,page_of));
    all_allocated=false;
    assert(!emucap_vita::read_window(win,0,out,16,4096,valid,page_of));
    assert(lookups==0 && out[0]==0xEE && out[sizeof out-1]==0xEE);
}
