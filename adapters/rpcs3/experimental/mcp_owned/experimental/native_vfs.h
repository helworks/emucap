// Internal bare-ELF/direct-syscall read-only profile; not public FS/state support.
#pragma once
#include "Emu/Cell/ErrorCodes.h"
#include "Emu/Cell/PPUInterpreter.h"
#include "Emu/Memory/vm_ptr.h"
#include <string>
#include <array>
#include <cstddef>
#include <memory>
#include <type_traits>
namespace emucap_rpcs3_replay::identity {struct Identity;}
#include <functional>
struct cmd64;
class ppu_thread;
class cpu_thread;
extern "C" bool emucap_rpcs3_vfs_build_v1();
namespace emucap_rpcs3::native_scheduler {
bool vfs_turn(ppu_thread&,uint64_t,std::string&);
}
namespace emucap_rpcs3::native_vfs {
bool requested();
// Closed-profile bootstrap: concrete loader/main/queue lineage, not a generic HLE phase.
// Synchronous borrowed callback only: no allocation, ownership or stored lifetime.
// The temporary closure lives through the complete Native call expression.
struct NativeCallV1 {
 void* context_=nullptr;
 void (*invoke_)(void*)=nullptr;
 constexpr NativeCallV1() noexcept=default;
 template<class F> requires (!std::is_same_v<std::remove_cvref_t<F>,NativeCallV1>)
 NativeCallV1(F&& body) noexcept:
  context_(const_cast<void*>(static_cast<const void*>(std::addressof(body)))),
  invoke_(+[](void* pointer){(*static_cast<std::remove_reference_t<F>*>(pointer))();}) {}
 explicit operator bool() const noexcept{return context_&&invoke_;}
 void operator()() const {invoke_(context_);}
};
static_assert(std::is_trivially_copyable_v<NativeCallV1>);
void bootstrap_cancel_v1() noexcept;
bool bootstrap_bind_base_v1(const std::array<uint8_t,32>&,std::string&);
bool bootstrap_identity_v1(emucap_rpcs3_replay::identity::Identity&,std::string&);
void bootstrap_loader_preflight_v1(const std::string& content,uint32_t elf_opd,bool archive,bool virtual_load);
void bootstrap_publish_v1(ppu_thread&,const std::string& content,uint32_t elf_opd,uint32_t selected_entry,
    size_t loaded_starts,uint32_t tls_address,uint32_t tls_file,uint32_t tls_memory,uint32_t tls_function,
    const std::array<uint64_t,8>& entry_args,uint32_t malloc_page_size,NativeCallV1 native_publish);
void bootstrap_producer_v1(ppu_thread&,const cmd64* actual_commands,size_t actual_count);
// Cannot throw through PPUThread's existing no-EH Native GCM QueueGuard.
bool bootstrap_reserved_v1(ppu_thread&,uint32_t actual_position,size_t actual_count) noexcept;
void bootstrap_consume_v1(ppu_thread&,uint32_t actual_position,const cmd64& actual_command);
void bootstrap_hle_v1(ppu_thread&,uint32_t actual_function,NativeCallV1 native_hle);
void bootstrap_entry_v1(ppu_thread&,NativeCallV1 native_entry);
bool initialize(std::string&);
void shutdown();
bool bind_identity(emucap_rpcs3_replay::identity::Identity&,std::string&);
bool allowed_syscall(uint64_t);
void check_dispatch(ppu_thread&,ppu_intrp_func_t actual,
                    const std::function<ppu_intrp_func_t()>& actual_decoder,ppu_intrp_func_t fallback);
// Versioned symbols are emitted only by the actual transformed Native TUs.
bool dispatch_guard_installed_v1();
bool syscall_guard_installed_v1();
bool deliver(ppu_thread&,uint64_t request,uint64_t deadline,std::string&);
bool deliver(cpu_thread&,uint64_t request,uint64_t deadline,std::string&);
error_code fs_open(ppu_thread&,const std::string&,s32,vm::ptr<u32>);
error_code fs_read(ppu_thread&,u32,vm::ptr<void>,u64,vm::ptr<u64>);
error_code fs_close(ppu_thread&,u32);
}
