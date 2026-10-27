// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <stdexcept>
#include <type_traits>
namespace emucap_vita {
// Destruction may invalidate the callback owner's fields (the patcher frees itself).
// Keep a value copy alive until the guest free callback has consumed its arguments.
template<class T,class Params,class Release>
void destroy_opaque(T* object,const Params& params,Release release) {
    const Params saved=params;
    object->~T();
    release(saved);
}
// Native implementation details of Vita opaque handles do not belong in guest RAM. Storage
// is separate; the guest's real address remains the lookup key, not a hash-normalized pointer.
template<class T> class OpaqueStore {
    struct Raw {
        void *pointer=::operator new(sizeof(T),std::align_val_t(alignof(T)));
        Raw() { std::memset(pointer,0,sizeof(T)); }
        ~Raw() { ::operator delete(pointer,std::align_val_t(alignof(T))); }
    };
    std::mutex mutex_;
    std::map<std::pair<const void*,uint32_t>,std::unique_ptr<Raw>> slots_;
public:
    T* get(const void* machine,uint32_t address) {
        if(!address) return nullptr;
        std::lock_guard lock(mutex_);
        auto &slot=slots_[{machine,address}];
        if(!slot) slot=std::make_unique<Raw>();
        return static_cast<T*>(slot->pointer);
    }
    uint32_t address(const void* machine,const T* pointer) {
        if(!pointer) return 0;
        std::lock_guard lock(mutex_);
        for(auto &[key,slot]:slots_)
            if(key.first==machine && slot->pointer==pointer) return key.second;
        throw std::runtime_error("unknown Vita3K opaque native handle");
    }
};
template<class T> inline OpaqueStore<T> canonical_opaque_store;
template<class T> OpaqueStore<std::remove_const_t<T>>& opaque_store() {
    // The canonical variable is keyed by the unqualified type. A function-local static
    // here would create separate stores for T and const T, invalidating const accessors.
    return canonical_opaque_store<std::remove_const_t<T>>;
}
inline bool opaque_enabled() {
    const char *value=std::getenv("EMUCAP_VITA3K_DETERMINISTIC");
    return value && *value=='1';
}
template<class T,class Memory> T* opaque_pointer(const Memory& mem,uint32_t address) {
    if(!address) return nullptr;
    if(opaque_enabled()) return opaque_store<T>().get(&mem,address);
    return reinterpret_cast<T*>((mem.use_page_table ? mem.page_table[address/4096] : mem.memory.get())+address);
}
template<class T,class Memory> uint32_t opaque_address(const Memory& mem,T* pointer) {
    if(!pointer) return 0;
    if(opaque_enabled()) return opaque_store<T>().address(&mem,pointer);
    return static_cast<uint32_t>(reinterpret_cast<const uint8_t*>(pointer)-mem.memory.get());
}
} // namespace emucap_vita
// The specializations are emitted immediately after each complete opaque type, before its
// first accessor use. Byte pointers keep resolving actual guest bytes and are never redirected.
#define EMUCAP_VITA_OPAQUE(TYPE) \
    template<> inline TYPE* Ptr<TYPE>::get(const MemState& mem) const { return emucap_vita::opaque_pointer<TYPE>(mem,addr); } \
    template<> inline const TYPE* Ptr<const TYPE>::get(const MemState& mem) const { return emucap_vita::opaque_pointer<const TYPE>(mem,addr); } \
    template<> inline Ptr<TYPE>::Ptr(TYPE* pointer,const MemState& mem) { addr=emucap_vita::opaque_address(mem,pointer); } \
    template<> inline Ptr<const TYPE>::Ptr(const TYPE* pointer,const MemState& mem) { addr=emucap_vita::opaque_address(mem,pointer); }
