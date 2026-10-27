"""Run actual prepared shared-poll emitters, ABI clobber, and dynamic work paths.

Tiny standalone Xbyak executable only, inside an authorized Docker container.
Extracts production emission and metadata bodies; does not build/run the emulator.
Control-flow fixtures are synthetic native paths using the real per-site emitter,
real Scheduler and clock bodies, not an end-to-end PPC frontend/runtime proof.
"""
from pathlib import Path
import hashlib
import os
import re
import subprocess
import sys
import tempfile

SOURCE = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else Path(__file__).resolve().parents[1] / 'work/xenia-canary'
X64 = SOURCE / 'src/xenia/cpu/backend/x64'
SCHEDULER = SOURCE / 'src/xenia/app/emucap/emucap_xenia_scheduler.h'


def braced(text, signature):
    start = text.index(signature)
    begin = text.index('{', start)
    end, level = begin + 1, 1
    while level:
        level += (text[end] == '{') - (text[end] == '}')
        end += 1
    return text[begin + 1:end - 1]


sequences = (X64 / 'x64_sequences.cc').read_text()
emitter = (X64 / 'x64_emitter.cc').read_text()
backend = (X64 / 'x64_backend.cc').read_text()
layout = (X64 / 'x64_stack_layout.h').read_text()
backend_header = (X64 / 'x64_backend.h').read_text()
cache_base = (SOURCE / 'src/xenia/cpu/backend/code_cache_base.h').read_text()
clock = (SOURCE / 'src/xenia/base/clock.cc').read_text()
builder = (SOURCE / 'src/xenia/cpu/ppc/ppc_hir_builder.cc').read_text()
hir_builder = (SOURCE / 'src/xenia/cpu/hir/hir_builder.cc').read_text()
poll_class = braced(sequences, 'struct EMUCAP_POLL :')
poll = braced(poll_class, 'static void Emit(')
shared = braced(backend, 'X64HelperEmitter::EmitEmucapPollThunk()')
callback_name = re.search(r'\bCallNative\(\s*&?([A-Za-z_]\w*)\s*\)', shared).group(1)
callback_signature = re.search(r'\buint64_t\s+' + callback_name + r'\s*\(([^)]*)\)\s*\{', backend)
assert callback_signature, 'shared helper must bind an extractable native uint64_t callback'
callback_args = callback_signature.group(1)
callback = braced(backend, callback_signature.group(0))
metadata = braced(backend, 'void* X64HelperEmitter::EmitCurrentForOffsets(')
offsets = braced(braced(backend, 'class X64HelperEmitter :'), 'struct _code_offsets {')
function_info = braced(cache_base, 'struct EmitFunctionInfo {')
thunk = braced(backend, 'GuestToHostThunk X64HelperEmitter::EmitGuestToHostThunk()')
# Only Linux emitted instructions. The trailing native Emplace/unwind metadata
# is tested for the shared helper via the actual EmitCurrentForOffsets body.
thunk = thunk.split('#else', 1)[1].split('#endif', 1)[0]
save = braced(backend, 'void X64HelperEmitter::EmitSaveVolatileRegs()')
load = braced(backend, 'void X64HelperEmitter::EmitLoadVolatileRegs()')
call = braced(emitter, 'void X64Emitter::CallNative(uint64_t (*fn)(void* raw_context))')
safe = braced(emitter, 'void X64Emitter::CallNativeSafe(void* fn)')
ctx = braced(emitter, 'Xbyak::Reg64 X64Emitter::GetContextReg() const')
backend_ptr = braced(emitter, 'Xbyak::Address X64Emitter::GetBackendCtxPtr(')
backend_fields = braced(backend_header, 'struct X64BackendContext {')
thunk_fields = braced(layout, 'XEPACKEDSTRUCT(Thunk, {')
load_clock = braced(braced(sequences, 'struct LOAD_CLOCK :'), 'static uint64_t LoadClock(')
read_timebase = braced(clock, 'uint64_t Clock::EmucapReadTimebase()')
# This source relationship connects synthetic native path tests to the actual
# unchanged per-PPC hook. Dynamic counts below independently run the emitter.
assert re.search(r'SourceOffset\(address\);\s*if\s*\(emucap_xenia::Scheduler::Enabled\(\)\)\s*EmucapPoll\(\);', builder)
assert 'AppendInstr(OPCODE_EMUCAP_POLL_info, 0)' in braced(hir_builder, 'void HIRBuilder::EmucapPoll()')
for path in [X64 / n for n in ('x64_sequences.cc', 'x64_emitter.cc', 'x64_backend.cc', 'x64_backend.h', 'x64_stack_layout.h')] + [SCHEDULER]:
    print(path.name, hashlib.sha256(path.read_bytes()).hexdigest(), flush=True)
for name, body in [('poll site', poll), ('shared helper', shared), ('native poll', callback),
                   ('metadata', metadata), ('timebase', read_timebase)]:
    print(name + ' body SHA256', hashlib.sha256(body.encode()).hexdigest(), flush=True)

code = r'''
#include <xbyak/xbyak.h>
#include <xmmintrin.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
'''
code += '#include "' + str(SCHEDULER) + '"\n'
code += r'''
using vec128_t = __m128;
struct ReserveHelper;
struct X64BackendStackpoint;
unsigned checks=0;
void Require(bool ok,const char* message) {
    ++checks;
    if(!ok){ std::fprintf(stderr,"FAIL: %s\n",message); std::exit(1); }
}
#define assert_zero(value) Require((value)==0,"native emitter zero assertion")
#define assert_true(value) Require(bool(value),"native emitter assertion")
extern "C" { uint64_t (*xenia_test_poll_target)(void*)=nullptr; }
'''
# A naked tail dispatch binds the actual source callback symbol to either the
# ABI-legal clobber or the exact extracted scheduler callback. It adds no call
# frame, so native entry RSP proves the real shared/native-thunk stack depths.
code += '__attribute__((naked)) static uint64_t ' + callback_name + r'''(void*) {
    __asm__ __volatile__("jmp *xenia_test_poll_target(%rip)");
}
'''
code += 'static uint64_t ActualNativePoll(' + callback_args + ') {\n' + callback + '\n}\n'
code += r'''
struct Clock {
    static constexpr uint64_t guest_tick_frequency_=50000000;
    static bool emucap_deterministic(){return true;}
    static uint64_t QueryGuestTickCount(){std::abort();}
    static uint64_t EmucapReadTimebase(){
'''
code += read_timebase + '\n}\n};\n'
code += 'static uint64_t ActualLoadClock(void* raw_context){\n' + load_clock + '\n}\n'
code += r'''
static uint64_t ObserveHleTime(void*) { return emucap_xenia::Scheduler::Global().Now(); }
'''
code += '\nstruct X64BackendContext {\n' + backend_fields + '\n};\n'
code += 'struct StackLayout { struct Thunk {\n' + thunk_fields + '\n};\n'
code += 'static constexpr size_t THUNK_STACK_SIZE = sizeof(Thunk) + 8; };\n'
code += 'struct EmitFunctionInfo {\n' + function_info + '\n};\n'
code += r'''
static_assert(sizeof(StackLayout::Thunk)==256 && offsetof(StackLayout::Thunk,xmm)==96);
static_assert(sizeof(X64BackendContext)==128);
struct Backend {
    void* thunk; void* poll;
    void* guest_to_host_thunk() const { return thunk; }
    void* emucap_poll_thunk() const { return poll; }
};
class X64Emitter : public Xbyak::CodeGenerator {
    Backend* backend_;
public:
    std::vector<size_t> poll_sites;
    explicit X64Emitter(Backend* b=nullptr) : Xbyak::CodeGenerator(32768,Xbyak::AutoGrow), backend_(b) {}
    Backend* backend() const { return backend_; }
    void Ready() {
        Xbyak::CodeGenerator::ready();
        for(auto start:poll_sites){
            const auto* site=getCode()+start;
            int32_t rel;std::memcpy(&rel,site+1,sizeof(rel));
            Require(reinterpret_cast<uintptr_t>(site+5)+rel==reinterpret_cast<uintptr_t>(backend()->emucap_poll_thunk()),
                "relocated per-site call targets actual shared helper");
        }
    }
'''
code += 'Xbyak::Reg64 GetContextReg() const {\n' + ctx + '\n}\n'
code += 'Xbyak::Address GetBackendCtxPtr(int offset_in_x64backendctx) const {\n' + backend_ptr + '\n}\n'
code += 'void CallNative(uint64_t (*fn)(void* raw_context)) {\n' + call + '\n}\n'
code += 'void CallNativeSafe(void* fn) {\n' + safe + '\n}\n'
code += 'void EmitSaveVolatileRegs() {\n' + save + '\n}\n'
code += 'void EmitLoadVolatileRegs() {\n' + load + '\n}\n'
code += 'void EmitNativeThunk() {\n' + thunk + '\n}\n'
code += 'void EmitPoll() { auto& e=*this; const auto start=getSize();\n' + poll + '\n'
code += r'''
    Require(getSize()-start==5,"per-site poll must emit exactly 5 bytes");
    const auto* site=getCode()+start;
    Require(site[0]==0xe8,"per-site poll must be CALL rel32");
    poll_sites.push_back(start); // AutoGrow resolves relative immediates at Ready.
}
};
class X64HelperEmitter : public X64Emitter {
public:
    using X64Emitter::X64Emitter;
    EmitFunctionInfo captured{};
    unsigned publications=0;
'''
code += 'struct _code_offsets {\n' + offsets + '\n};\n'
# Standalone publication records actual production metadata without changing
# emitted instructions or invoking the final cache/lifecycle.
code += r'''
void* Emplace(const EmitFunctionInfo& info) {
    captured=info;++publications;return const_cast<uint8_t*>(getCode());
}
'''
code += 'void* EmitCurrentForOffsets(const _code_offsets& code_offsets,size_t stack_size=0){\n' + metadata + '\n}\n'
code += 'void* EmitEmucapPollThunk(){\n' + shared + '\n}\n};\n'
code += r'''
struct alignas(16) Results {
    std::array<std::array<uint64_t,2>,16> xmm{};
    uint64_t rax{},rdx{},r8{},r9{},r10{},r11{},rsi{},rdi{},rbx{},rbp{},r12{},r13{},r14{},r15{};
    uint64_t flags_before{},flags_after{},rsp_before{},rsp_after{};
    uint32_t mxcsr{};
};
struct alignas(16) Context {
    X64BackendContext backend{};
    std::array<uint64_t,8> guest{};
};
void Abi(Backend& backend,Context& context) {
    alignas(16) std::array<std::array<uint64_t,2>,16> canary;
    for(unsigned i=0;i<16;++i) canary[i]={0x13579bdf00000000ULL+i,0xfedcba9800000000ULL+i};
    const uint32_t changed_mxcsr=0x5f80;
    X64Emitter clobber;
    clobber.mov(clobber.rax,clobber.rsp);
    clobber.mov(clobber.qword[clobber.rdi+16],clobber.rax);
    clobber.and_(clobber.eax,15);
    clobber.mov(clobber.qword[clobber.rdi],clobber.rax);
    clobber.mov(clobber.qword[clobber.rdi+8],clobber.rdi);
    for(unsigned i=0;i<16;++i) clobber.vxorps(Xbyak::Xmm(i),Xbyak::Xmm(i),Xbyak::Xmm(i));
    clobber.mov(clobber.rax,reinterpret_cast<uintptr_t>(&changed_mxcsr));
    clobber.vldmxcsr(clobber.dword[clobber.rax]);
    clobber.xor_(clobber.eax,clobber.eax);
    clobber.mov(clobber.rcx,0);clobber.mov(clobber.rdx,0);
    clobber.mov(clobber.r8,0);clobber.mov(clobber.r9,0);
    clobber.mov(clobber.r10,0);clobber.mov(clobber.r11,0);
    clobber.mov(clobber.rsi,0);clobber.mov(clobber.rdi,0);
    clobber.ret();clobber.Ready();
    xenia_test_poll_target=clobber.getCode<uint64_t(*)(void*)>();
    X64Emitter entry(&backend);
    entry.push(entry.rbx);entry.push(entry.rbp);entry.push(entry.r12);
    entry.push(entry.r13);entry.push(entry.r14);entry.push(entry.r15);
    entry.sub(entry.rsp,8); // native entry 8 -> guest-like body 0 mod16
    entry.mov(entry.rbx,entry.rdi);
    entry.mov(entry.rax,reinterpret_cast<uintptr_t>(canary.data()));
    for(unsigned i=0;i<16;++i) entry.vmovups(Xbyak::Xmm(i),entry.ptr[entry.rax+i*16]);
    entry.mov(entry.rax,0x123456789abcdef0ULL);
    entry.mov(entry.rdx,0x1122334455667788ULL);
    entry.mov(entry.r8,8);entry.mov(entry.r9,9);entry.mov(entry.r10,10);entry.mov(entry.r11,11);
    entry.mov(entry.rdi,0x34567890abcdef12ULL);
    entry.mov(entry.rbp,0x1212121212121212ULL);
    entry.mov(entry.r12,12);entry.mov(entry.r13,13);entry.mov(entry.r14,14);entry.mov(entry.r15,15);
    entry.mov(entry.qword[entry.rbx+offsetof(Results,rsp_before)],entry.rsp);
    entry.stc();entry.pushfq();entry.pop(entry.qword[entry.rbx+offsetof(Results,flags_before)]);
    entry.EmitPoll();
    entry.pushfq();entry.pop(entry.qword[entry.rbx+offsetof(Results,flags_after)]);
    entry.mov(entry.qword[entry.rbx+offsetof(Results,rsp_after)],entry.rsp);
    for(unsigned i=0;i<16;++i) entry.vmovups(entry.ptr[entry.rbx+i*16],Xbyak::Xmm(i));
#define STORE(reg) entry.mov(entry.qword[entry.rbx+offsetof(Results,reg)],entry.reg)
    STORE(rax);STORE(rdx);STORE(r8);STORE(r9);STORE(r10);STORE(r11);STORE(rsi);STORE(rdi);
    STORE(rbx);STORE(rbp);STORE(r12);STORE(r13);STORE(r14);STORE(r15);
#undef STORE
    entry.vstmxcsr(entry.dword[entry.rbx+offsetof(Results,mxcsr)]);
    entry.add(entry.rsp,8);
    entry.pop(entry.r15);entry.pop(entry.r14);entry.pop(entry.r13);
    entry.pop(entry.r12);entry.pop(entry.rbp);entry.pop(entry.rbx);entry.ret();entry.Ready();
    Results result;
    const auto original_mxcsr=_mm_getcsr();_mm_setcsr(0x3f80);
    entry.getCode<void(*)(Results*,void*)>()(&result,context.guest.data());
    _mm_setcsr(original_mxcsr);
    unsigned mismatches=0;
    for(unsigned i=0;i<16;++i) {
        if(result.xmm[i]!=canary[i]){mismatches|=1u<<i;std::printf("CLOBBER XMM%u\n",i);}
    }
    Require(mismatches==0,"all low128 XMM0..15 preserved");
    Require(result.rax==0x123456789abcdef0ULL && result.rdx==0x1122334455667788ULL &&
        result.r8==8 && result.r9==9 && result.r10==10 && result.r11==11 &&
        result.rsi==reinterpret_cast<uintptr_t>(context.guest.data()) && result.rdi==0x34567890abcdef12ULL,
        "live volatile GPRs and context preserved");
    Require(result.rbx==reinterpret_cast<uintptr_t>(&result) && result.rbp==0x1212121212121212ULL &&
        result.r12==12 && result.r13==13 && result.r14==14 && result.r15==15,"all nonvolatile GPRs preserved");
    Require(result.flags_before==result.flags_after && result.mxcsr==0x3f80,"RFLAGS and MXCSR preserved");
    Require(result.rsp_before==result.rsp_after && !(result.rsp_before&15),"caller stack balanced/aligned");
    Require(context.guest[0]==8 && context.guest[1]==reinterpret_cast<uintptr_t>(context.guest.data()),
        "native callback context and SysV rsp%16=8");
    // CALL shared(8) + shared stack216 + CALL native thunk(8) + thunk264 + CALL callback(8).
    Require(context.guest[2]==result.rsp_before-504,"actual native stack depth matches unwind216 and thunk264");
    std::puts("ABI: 5-byte caller, shared stack216, native thunk264, rsp8, context/GPR/XMM/flags/MXCSR PASS");
}
void Work(Backend& backend,Context& context) {
    auto& scheduler=emucap_xenia::Scheduler::Global();
    scheduler.Register(17,0,0,true);scheduler.Enter(17);
    xenia_test_poll_target=&ActualNativePoll;
    X64Emitter path(&backend);
    path.push(path.rbx);path.push(path.r12);path.push(path.r13); // aligned guest-like body
    path.mov(path.ebx,path.esi);path.mov(path.rsi,path.rdi);path.mov(path.r12,path.rdx);
    Xbyak::Label skip,branch,untaken,join,loop,early,observe,done;
    path.cmp(path.ebx,0);path.je(skip,Xbyak::CodeGenerator::T_NEAR);
    path.cmp(path.ebx,2);path.jle(branch,Xbyak::CodeGenerator::T_NEAR);
    path.cmp(path.ebx,3);path.je(loop,Xbyak::CodeGenerator::T_NEAR);
    path.cmp(path.ebx,4);path.je(early,Xbyak::CodeGenerator::T_NEAR);
    path.jmp(observe,Xbyak::CodeGenerator::T_NEAR);
    path.L(branch);
    path.cmp(path.ebx,1);path.EmitPoll(); // source branch poll must preserve branch flags
    path.jne(untaken,Xbyak::CodeGenerator::T_NEAR);
    path.EmitPoll();path.jmp(join,Xbyak::CodeGenerator::T_NEAR);
    path.L(untaken);path.EmitPoll();path.EmitPoll();
    path.L(join);path.EmitPoll();path.jmp(done,Xbyak::CodeGenerator::T_NEAR);
    path.L(loop);path.mov(path.r13,300);
    Xbyak::Label again;path.L(again);
    path.EmitPoll();path.EmitPoll();path.dec(path.r13);path.jnz(again,Xbyak::CodeGenerator::T_NEAR);
    path.EmitPoll();path.jmp(done,Xbyak::CodeGenerator::T_NEAR);
    path.L(early);path.EmitPoll();path.jmp(done,Xbyak::CodeGenerator::T_NEAR);
    for(int i=0;i<9;++i)path.EmitPoll(); // unreachable emitted sites must charge zero
    path.L(observe);
    path.EmitPoll();path.CallNative(&ObserveHleTime);path.mov(path.qword[path.r12],path.rax);
    path.EmitPoll();path.CallNative(&ActualLoadClock);path.mov(path.qword[path.r12+8],path.rax);
    path.jmp(done,Xbyak::CodeGenerator::T_NEAR);
    path.L(skip);path.jmp(done,Xbyak::CodeGenerator::T_NEAR); // every emitted poll skipped
    path.L(done);path.pop(path.r13);path.pop(path.r12);path.pop(path.rbx);path.ret();path.Ready();
    constexpr uint64_t expected[]={0,3,4,601,1,2};
    for(unsigned mode=0;mode<6;++mode) {
        uint64_t observations[2]={0,0};
        const auto before=scheduler.Now();
        path.getCode<void(*)(void*,unsigned,uint64_t*)>()(context.guest.data(),mode,observations);
        const auto after=scheduler.Now();
        Require(after-before==expected[mode],"actual scheduler counts only reached poll sites");
        if(mode==5){
            Require(observations[0]==before+1,"HLE boundary sees immediate actual work");
            Require(observations[1]==(before+2)*50,"actual LoadClock/timebase sees next reached step");
        }
        std::printf("work mode%u: ticks=%llu expected=%llu PASS\n",mode,
            static_cast<unsigned long long>(after-before),static_cast<unsigned long long>(expected[mode]));
    }
    X64Emitter relocated(&backend);
    relocated.push(relocated.rbx);relocated.mov(relocated.rsi,relocated.rdi);
    relocated.EmitPoll();const auto* before_grow=relocated.getCode();
    for(unsigned i=0;i<70000;++i)relocated.nop();
    relocated.pop(relocated.rbx);relocated.ret();relocated.Ready();
    Require(relocated.getCode()!=before_grow,"actual Xbyak AutoGrow relocated the call buffer");
    const auto before_relocated=scheduler.Now();
    relocated.getCode<void(*)(void*)>()(context.guest.data());
    Require(scheduler.Now()==before_relocated+1,"5-byte poll executes correctly after AutoGrow relocation");
    scheduler.Leave(17);
}
int main() {
    static_assert(offsetof(Context,guest)==sizeof(X64BackendContext));
    Context context;context.backend.mxcsr_fpu=0x1f80;
    X64Emitter native;native.EmitNativeThunk();native.Ready();
    Backend backend{const_cast<uint8_t*>(native.getCode()),nullptr};
    X64HelperEmitter shared(&backend);
    backend.poll=shared.EmitEmucapPollThunk();shared.Ready();
    Require(shared.publications==1,"one shared helper publication");
    Require(shared.captured.stack_size==216,"production unwind metadata describes shared stack216");
    Require(shared.captured.code_size.total==shared.getSize(),"metadata total matches emitted helper");
    Require(shared.captured.prolog_stack_alloc_offset>0 &&
        shared.captured.prolog_stack_alloc_offset<=shared.captured.code_size.prolog,
        "unwind stack allocation offset belongs to emitted prolog");
    Abi(backend,context);Work(backend,context);
    std::printf("xenia_shared_poll: %u checks PASS; actual scheduler, exact reached work; synthetic paths\n",checks);
}
'''
with tempfile.TemporaryDirectory(prefix='xenia-poll-abi-') as tmp:
    cpp=Path(tmp)/'poll.cpp'
    binary=Path(tmp)/'poll'
    cpp.write_text(code)
    compiler=os.environ.get('CXX','clang++')
    subprocess.run([compiler,'--version'],check=True)
    result=subprocess.run([compiler,'-std=c++20','-O1','-mavx','-pthread',
                    '-DXE_PLATFORM_LINUX=1','-DXBYAK_ENABLE_OMITTED_OPERAND','-DXBYAK_NO_OP_NAMES',
                    '-I'+str(SOURCE/'third_party/xbyak'),str(cpp),'-o',str(binary)])
    if result.returncode:sys.exit(result.returncode)
    sys.exit(subprocess.run([str(binary)]).returncode)
