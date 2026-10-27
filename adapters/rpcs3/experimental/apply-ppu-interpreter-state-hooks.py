#!/usr/bin/env python3
"""PPURT constructor-derived bindings; temporary whole-native-tree overlay.

Compose AFTER existing native/poll overlays. Existing function/lambda bodies
are retained verbatim; only observational helper calls and friends are added.
No FXO access occurs in any constructor hook. Output root contains rpcs3/...
"""
from pathlib import Path
import argparse,hashlib,json,re,subprocess
PIN='2d103407f8715a4feff64012bd2d195878965822'
NS='emucap_rpcs3::ppu_interpreter_state::'
FLAGS='(0ull | ... | (1ull << static_cast<unsigned>(Flags)))'


def balanced(text,start,opening='{',closing='}'):
    depth=0;i=start
    while i<len(text):
        if text.startswith('//',i):
            end=text.find('\n',i);i=len(text) if end<0 else end;continue
        if text.startswith('/*',i):
            end=text.find('*/',i+2)
            if end<0:raise SystemExit('unterminated comment')
            i=end+2;continue
        if text[i]=="'" and i>0 and i+1<len(text) and text[i-1].isalnum() and text[i+1].isalnum():
            i+=1;continue  # C++ numeric digit separator, not a char literal.
        if text[i] in ('"',"'"):
            quote=text[i];i+=1
            while i<len(text):
                if text[i]=='\\':i+=2;continue
                if text[i]==quote:break
                i+=1
        elif text[i]==opening:depth+=1
        elif text[i]==closing:
            depth-=1
            if not depth:return i
        i+=1
    raise SystemExit('unbalanced native source')


def schema(text):
    start=text.index('struct ppu_interpreter_t\n{');end=balanced(text,text.index('{',start))+1
    fields=re.findall(r'^\s*IT\s+(\w+)(?:\[(\d+)\])?(?:\{\})?;',text[start:end],re.M)
    if len(fields)!=517:raise SystemExit('native 517-declaration catalog changed')
    names=[name+(f'[{i}]' if size else '') for name,size in fields for i in range(int(size) if size else 1)]
    if len(names)!=539:raise SystemExit('native 539-cell catalog changed')
    return names


def patch_cpp(text):
    if '// EMUCAP_PPU_RT_BEGIN' in text:return text
    original=text;edits=[]
    # Every C/debug fallback factory return (including direct branch/HLE
    # factories) is traced. Preserve entire existing lambda/poll bodies.
    stop=text.index('struct ppu_interpreter_t\n{')
    pattern=r'return\s+(\+\[\]\(ppu_thread&[^;{]*\)\s*\{)'
    matches=list(re.finditer(pattern,text[:stop]))
    if len(matches)!=12:raise SystemExit('native factory-return inventory changed')
    for index,match in enumerate(matches):
        begin=match.start(1);brace=text.index('{',begin);end=balanced(text,brace)
        kind='debug_cpp' if index==0 else 'cpp'
        edits.append((begin,begin,f'{NS}trace_return('))
        edits.append((end+1,end+1,f', {NS}Kind::{kind}, {FLAGS}, __func__)'))
    for a,b,value in sorted(edits,reverse=True):text=text[:a]+value+text[b:]
    old='if (f) return f;'
    if text.count(old)!=1:raise SystemExit('native ASMJIT return anchor changed')
    text=text.replace(old,f'if (f) return {NS}trace_return(f, {NS}Kind::asmjit, {FLAGS}, __func__);')
    old='if (utils::has_ssse3())\n\t\t{\n\t\t\treturn f;\n\t\t}'
    new=f'if (utils::has_ssse3())\n\t\t{{\n\t\t\treturn {NS}trace_return(f, {NS}Kind::asmjit, {FLAGS}, __func__);\n\t\t}}'
    if text.count(old)!=1:raise SystemExit('native VPERM generated-return anchor changed')
    text=text.replace(old,new)
    # Observe the actual debugger values consumed by C/debug selection and
    # generated epilogues. Never introduce a host query during capture.
    old='if (is_debugger_present()'
    if text.count(old)!=2:raise SystemExit('native debugger-selection inventory changed')
    text=text.replace(old,f'if ({NS}debugger_seen(::is_debugger_present())')
    # Record each exact assigned cell AFTER its original native RHS completes.
    start=text.index('ppu_interpreter_rt_base::ppu_interpreter_rt_base() noexcept')
    stop=text.index('ppu_interpreter_rt_base::~',start)
    edits=[]
    for match in re.finditer(r'ptrs->([^=\n]+?)\s*=\s*',text[start:stop]):
        lhs=match.group(1).strip();pos=start+match.end();depth=0
        # RHS semicolons inside selector lambdas are not assignment endings.
        i=pos
        while i<len(text):
            if text.startswith('/*',i):i=text.index('*/',i+2)+2;continue
            if text[i]=='{':i=balanced(text,i)+1;continue
            if text[i] in '([':depth+=1
            elif text[i] in ')]':depth-=1
            elif text[i]==';' and not depth:break
            i+=1
        if i>=stop:raise SystemExit('native assignment terminator missing')
        note=f' {NS}selected(this, std::addressof(ptrs->{lhs}), reinterpret_cast<{NS}Code>(ptrs->{lhs}));'
        edits.append((i+1,note))
    if len(edits)!=12:raise SystemExit('native INIT assignment inventory changed: '+str(len(edits)))
    for pos,value in sorted(edits,reverse=True):text=text[:pos]+value+text[pos:]
    anchor='ppu_interpreter_rt_base::ppu_interpreter_rt_base() noexcept\n{'
    text=text.replace(anchor,anchor+f'\n\t{NS}NativeAccess::begin(*this);',1)
    anchor='\tptrs = std::make_unique<decltype(ptrs)::element_type>();'
    flags=['set_sat','use_nj','fix_nj','set_vnan','fix_vnan','set_fpcc','use_dfma','set_cr_stats','set_call_history','use_feed_data']
    expression=' | '.join(f'(!!(selected & {f}) ? (1ull << static_cast<unsigned>({f})) : 0ull)' for f in flags)
    text=text.replace(anchor,f'\t{NS}selected_flags(this, {expression});\n'+anchor,1)
    anchor='ppu_interpreter_rt::ppu_interpreter_rt() noexcept\n\t: ppu_interpreter_rt_base()\n\t, table(*ptrs)\n{\n}'
    if text.count(anchor)!=1:raise SystemExit('derived native constructor completion changed')
    text=text.replace(anchor,anchor[:-1]+f'\t{NS}NativeAccess::complete(*this);\n}}',1)
    include='#include "emucap_rpcs3_ppu_interpreter_state.h"\n'
    text=text.replace('#include "stdafx.h"\n','#include "stdafx.h"\n'+include,1)
    # The source's code/lambda bodies were never substituted or reconstructed.
    return text


def reader(names):
    cfg=['ppu_set_sat_bit','ppu_use_nj_bit','set_daz_and_ftz','ppu_set_vnan','ppu_fix_vnan','ppu_set_fpcc','use_accurate_dfma','ppu_debug','ppu_call_history']
    config='\n'.join(f'  p.values[{i}]=bool(g_cfg.core.{name});' for i,name in enumerate(cfg))
    config+='\n  p.values[9]=static_cast<std::uint64_t>(static_cast<std::int64_t>(g_cfg.core.ppu_128_reservations_loop_max_length.get()));\n  p.values[10]=bool(g_cfg.core.external_debugger);\n  p.values[15]=static_cast<std::uint64_t>(g_cfg.core.ppu_decoder.get());\n'
    features=['has_ssse3','has_sse41','has_avx','has_avx2','has_rtm','has_tsx_force_abort','has_rtm_always_abort','has_mpx','has_avx512','has_avx512_icl','has_avx512_vnni','has_avx10','has_xop','has_clwb','has_fma3','has_fma4','has_fast_vperm2b','has_erms','has_fsrm']
    caps=' | '.join(f'(std::uint64_t(utils::{f}()) << {i})' for i,f in enumerate(features))
    body=r'''
// EMUCAP_PPU_RT_BEGIN
namespace emucap_rpcs3::ppu_interpreter_state {
namespace {
Profile config_values(Profile p) {
CONFIG
#if defined(ARCH_X64)
  p.values[12]=1;
#elif defined(ARCH_ARM64)
  p.values[12]=2;
#else
  p.values[12]=0;
#endif
#if defined(_WIN32)
  p.values[14]=1;
#elif defined(ARCH_X64)
  p.values[14]=2;
#else
  p.values[14]=3;
#endif
  return p;
}
}
Profile NativeAccess::observe_profile() {
  Profile p=config_values({});p.values[11]=::is_debugger_present();
  p.values[13]=CAPS;
  return p;
}
void NativeAccess::begin(const ppu_interpreter_rt_base& source) noexcept {
  begin_trace(std::addressof(source),observe_profile());
}
void NativeAccess::complete(const ppu_interpreter_rt& source) noexcept {
  const auto* owner=static_cast<const ppu_interpreter_rt_base*>(std::addressof(source));
  std::string error;Birth birth;birth.profile=trace_profile(owner);
  const auto flags=traced_selected_flags(owner);
  if(!source.ptrs||!flags||traced_count(owner)!=537) {
    abort_birth(owner,"incomplete/mismatched native RT constructor factory trace");finish_trace(owner);return;
  }
  birth.selected_flags=*flags;
  ppu_interpreter_t<std::uint32_t> numeric{};
  bool ok=true;
  auto role=[&](std::string_view name,const ppu_intrp_func_t& target,std::uint32_t id) {
    Binding b{std::string(name),reinterpret_cast<Code>(target),{}};
    if(name=="VSLDOI"||name=="MFOCRF") b.choice={Kind::null_role,0,{}};
    else if(!traced_choice(owner,std::addressof(target),b.target,b.choice,error))ok=false;
    birth.roles.push_back(std::move(b));static_cast<void>(id);
  };
REGISTER_ROLES
  ppu_decoder<ppu_interpreter_t<std::uint32_t>,std::uint32_t> expected(numeric);
  birth.lut_roles.assign(expected.get_table().begin(),expected.get_table().end());
  for(const auto fn:source.table.get_table())birth.lut.push_back(reinterpret_cast<Code>(fn));
  if(!ok||!seal(owner,birth,observe_profile(),error))abort_birth(owner,error.empty()?"native RT binding seal failed":error);
  finish_trace(owner);
}
bool NativeAccess::capture(const ppu_interpreter_rt& source,const Profile& current,const FrozenBoundary& boundary,State& output,std::string& error) {
  if(!valid_boundary(boundary,error))return false;
  if(g_cfg.core.ppu_decoder!=ppu_decoder_type::_static||config_values(current)!=current||!source.ptrs) {
    error="PPURT current native config/static profile differs from externally observed profile";return false;
  }
  std::vector<Observed> observed;observed.reserve(role_count);
OBSERVE_ROLES
  std::vector<Code> lut;lut.reserve(lut_count);
  for(const auto fn:source.table.get_table())lut.push_back(reinterpret_cast<Code>(fn));
  State state;
  const auto* owner=static_cast<const ppu_interpreter_rt_base*>(std::addressof(source));
  if(!project(owner,current,observed,lut,boundary,state,error))return false;
  if(config_values(current)!=current||!valid_boundary(boundary,error)) {
    error="PPURT profile/lifetime lease changed during capture";return false;
  }
  output=std::move(state);error.clear();return true;
}
bool capture(const ppu_interpreter_rt* source,const Profile& current,const FrozenBoundary& b,State& output,std::string& error) {
  if(!source) {
    if(!valid_boundary(b,error))return false;
    if(g_cfg.core.ppu_decoder!=ppu_decoder_type::_static||config_values(current)!=current) {
      error="absent PPURT observation still requires the actual current static profile";return false;
    }
    State state;state.words={{"schema",0x5050555254000001ull},{"present",0}};
    for(std::size_t i=0;i<profile_keys.size();++i)state.words.emplace_back("profile."+std::string(profile_keys[i]),current.values[i]);
    if(!valid_boundary(b,error))return false;
    output=std::move(state);error.clear();return true;
  }
  return NativeAccess::capture(*source,current,b,output,error);
}
namespace {[[maybe_unused]]const bool registered=[] {
  register_profile_observer(+[] {return NativeAccess::observe_profile();});return true;
}();}
}
// EMUCAP_PPU_RT_END
'''
    register='\n'.join(f'  numeric.{name}={i+1};role("{name}",source.ptrs->{name},{i+1});' for i,name in enumerate(names))
    observe='\n'.join(f'  observed.push_back({{"{name}",reinterpret_cast<Code>(source.ptrs->{name})}});' for name in names)
    return body.replace('CONFIG',config).replace('CAPS',caps).replace('REGISTER_ROLES',register).replace('OBSERVE_ROLES',observe)


def apply(source,destination):
    source,destination=source.resolve(),destination.resolve()
    if not destination.is_relative_to(Path('/tmp')) or source==destination or source in destination.parents:
        raise SystemExit('PPURT overlay must be under /tmp outside native checkout')
    if subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()!=PIN:raise SystemExit('native pin mismatch')
    relative=Path('rpcs3/Emu/Cell/PPUInterpreter.cpp');target=destination/relative;original=source/relative
    before=(target if target.exists() else original).read_text();names=schema(before)
    if '// EMUCAP_PPU_RT_BEGIN' not in before:
        after=patch_cpp(before)+reader(names);target.parent.mkdir(parents=True,exist_ok=True);target.write_text(after)
    header=Path('rpcs3/Emu/Cell/PPUInterpreter.h');h=destination/header
    text=(h if h.exists() else source/header).read_text();header_before=text
    include='#include "emucap_rpcs3_ppu_interpreter_state.h"\n'
    if include not in text:text=text.replace('#pragma once\n','#pragma once\n'+include,1)
    for declaration in ('struct ppu_interpreter_rt_base\n{','struct ppu_interpreter_rt : ppu_interpreter_rt_base\n{'):
        patched=declaration+'\n\tfriend struct emucap_rpcs3::ppu_interpreter_state::NativeAccess;'
        if patched not in text:
            if text.count(declaration)!=1:raise SystemExit('PPURT friend anchor changed')
            text=text.replace(declaration,patched,1)
    if include not in header_before:
        recovered=text.replace(include,'',1).replace('\n\tfriend struct emucap_rpcs3::ppu_interpreter_state::NativeAccess;','')
        if recovered!=header_before:raise SystemExit('native RT header changed beyond two friends and include')
    h.parent.mkdir(parents=True,exist_ok=True)
    if not h.exists() or h.read_text()!=text:h.write_text(text)
    # Quoted sibling includes in an original PPUFunction.h bypass -I and would
    # load a second, unmodified PPUInterpreter.h despite pragma-once. Copy the
    # exact unchanged includer only if a prior whole-tree overlay lacks it.
    closure=Path('rpcs3/Emu/Cell/PPUFunction.h');copied=destination/closure
    if not copied.exists():copied.write_bytes((source/closure).read_bytes())
    manifest=dict(pin=PIN,declarations=517,roles=len(names),slots=131072,whole_native_root=str(destination),original_cpp_sha256=hashlib.sha256(original.read_bytes()).hexdigest(),overlay_cpp_sha256=hashlib.sha256(target.read_bytes()).hexdigest(),layout_change=False)
    (destination/'ppu-interpreter-state-manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
    print('PPURT:539 constructor-traced cells +131072 native numeric-role slots; /tmp whole-native overlay only')


if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('source',type=Path);parser.add_argument('destination',type=Path)
    args=parser.parse_args();apply(args.source,args.destination)
