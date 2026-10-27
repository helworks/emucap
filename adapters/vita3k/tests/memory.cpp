#include "emucap_vita_memory.h"
#include <cassert>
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
}
