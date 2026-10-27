#!/usr/bin/env python3
"""Observe actual SPURT constructor bindings in a composed /tmp native overlay.

No instruction body, native layout or source/cache input is rewritten. The
numeric native decoder runs only at birth sealing; capture only reads bindings.
"""
from pathlib import Path
import argparse
import hashlib
import json
import re
import subprocess

PIN = '2d103407f8715a4feff64012bd2d195878965822'
NS = 'emucap_rpcs3::spu_interpreter_state::'
MARKER = '// EMUCAP_SPU_RT_BEGIN'


def schema(text):
    start = text.index('struct spu_interpreter_t\n{')
    end = text.index('\n};', start) + 3
    names = re.findall(r'^\s*IT\s+(\w+);', text[start:end], re.M)
    if len(names) != 200 or len(set(names)) != 200:
        raise SystemExit('native SPURT 200-field owned catalog changed')
    ctor = text[text.index('spu_interpreter_rt_base::spu_interpreter_rt_base() noexcept'):]
    ctor = ctor[:ctor.index('spu_interpreter_rt_base::~')]
    if re.findall(r'^\s*INIT\((\w+)\);', ctor, re.M) != names:
        raise SystemExit('native SPURT INIT order/empty Flags inventory changed')
    return names


def replace_once(text, old, new):
    if text.count(old) != 1:
        raise SystemExit('native SPURT anchor changed: ' + old[:90])
    return text.replace(old, new, 1)


def patch_cpp(text):
    text = replace_once(text, '#include "stdafx.h"\n', '#include "stdafx.h"\n#include "emucap_rpcs3_spu_interpreter_state.h"\n')
    anchor = 'spu_interpreter_rt_base::spu_interpreter_rt_base() noexcept\n{'
    text = replace_once(text, anchor, anchor + f'\n\t{NS}NativeAccess::begin(*this);')
    anchor = '\tptrs = std::make_unique<decltype(ptrs)::element_type>();'
    text = replace_once(text, anchor, f'\t{NS}selected_flags(this, !!(selected & use_dfma));\n' + anchor)
    old = '\tptrs->name = spu_exec_select<>::select<__VA_ARGS__>(selected, []<spu_exec_bit... Flags>(){ return &::name<Flags...>; }); \\\n'
    new = ('\tptrs->name = spu_exec_select<>::select<__VA_ARGS__>(selected, [this]<spu_exec_bit... Flags>(){ '
           f'return {NS}trace_return(this, &::name<Flags...>, #name, {{static_cast<std::uint64_t>(Flags)...}}); }}); \\\n'
           f'\t{NS}selected(this, std::addressof(ptrs->name), reinterpret_cast<{NS}Code>(ptrs->name)); \\\n')
    text = replace_once(text, old, new)
    anchor = 'spu_interpreter_rt_base::~spu_interpreter_rt_base()\n{\n}'
    text = replace_once(text, anchor, anchor[:-1] + f'\t{NS}retire(this);\n}}')
    anchor = 'spu_interpreter_rt::spu_interpreter_rt() noexcept\n\t: spu_interpreter_rt_base()\n\t, table(*ptrs)\n{\n}'
    return replace_once(text, anchor, anchor[:-1] + f'\t{NS}NativeAccess::complete(*this);\n}}')


def reader(names):
    registrations = '\n'.join(f'  numeric.{name}={i+1};role("{name}",source.ptrs->{name});' for i, name in enumerate(names))
    observations = '\n'.join(f'  observed.push_back({{"{name}",reinterpret_cast<Code>(source.ptrs->{name})}});' for name in names)
    return r'''
// EMUCAP_SPU_RT_BEGIN
namespace emucap_rpcs3::spu_interpreter_state {
Profile NativeAccess::observe_profile() {
  Profile p;
  p.values[0]=bool(g_cfg.core.use_accurate_dfma);
  p.values[1]=static_cast<std::uint64_t>(g_cfg.core.spu_decoder.get());
#if defined(ARCH_X64)
  p.values[2]=1;
#elif defined(ARCH_ARM64)
  p.values[2]=2;
#else
  p.values[2]=0;
#endif
#if defined(_WIN32)
  p.values[3]=1;
#elif defined(ARCH_X64)
  p.values[3]=2;
#else
  p.values[3]=3;
#endif
  return p;
}
void NativeAccess::begin(const spu_interpreter_rt_base& source) noexcept {
  begin_trace(std::addressof(source),observe_profile());
}
void NativeAccess::complete(const spu_interpreter_rt& source) noexcept {
  const auto* owner=static_cast<const spu_interpreter_rt_base*>(std::addressof(source));
  std::string error;Birth birth;birth.profile=trace_profile(owner);
  const auto flags=traced_selected_flags(owner);
  if(!source.ptrs||!flags||traced_count(owner)!=role_count) {
    abort_birth(owner,"incomplete actual SPURT constructor selector/cell trace");finish_trace(owner);return;
  }
  birth.selected_flags=*flags;
  spu_interpreter_t<std::uint32_t> numeric{};
  bool ok=true;
  auto role=[&](std::string_view name,const spu_intrp_func_t& target) {
    Binding b{std::string(name),reinterpret_cast<Code>(target),{}};
    if(!traced_choice(owner,std::addressof(target),b.target,b.choice,error))ok=false;
    birth.roles.push_back(std::move(b));
  };
REGISTER_ROLES
  const spu_decoder<spu_interpreter_t<std::uint32_t>,std::uint32_t> expected(numeric);
  birth.lut_roles.assign(expected.get_table().begin(),expected.get_table().end());
  for(const auto fn:source.table.get_table())birth.lut.push_back(reinterpret_cast<Code>(fn));
  if(!ok||!seal(owner,birth,observe_profile(),error))abort_birth(owner,error.empty()?"native SPURT binding seal rejected":error);
  finish_trace(owner);
}
bool NativeAccess::capture(const spu_interpreter_rt& source,const Profile& current,const FrozenBoundary& boundary,State& output,std::string& error) {
  if(!valid_boundary(boundary,error))return false;
  if(observe_profile()!=current||!source.ptrs){error="SPURT actual current config/profile or owned catalog differs";return false;}
  std::vector<Observed> observed;observed.reserve(role_count);
OBSERVE_ROLES
  std::vector<Code> lut;lut.reserve(lut_count);
  for(const auto fn:source.table.get_table())lut.push_back(reinterpret_cast<Code>(fn));
  State state;
  const auto* owner=static_cast<const spu_interpreter_rt_base*>(std::addressof(source));
  if(!project(owner,current,observed,lut,boundary,state,error))return false;
  if(observe_profile()!=current||!valid_boundary(boundary,error)) {
    error="SPURT config/generation/lifetime lease changed during capture";return false;
  }
  output=std::move(state);error.clear();return true;
}
bool capture(const spu_interpreter_rt* source,const Profile& current,const FrozenBoundary& boundary,State& output,std::string& error) {
  if(source)return NativeAccess::capture(*source,current,boundary,output,error);
  if(!valid_boundary(boundary,error))return false;
  if(NativeAccess::observe_profile()!=current){error="absent SPURT still requires actual retained current config";return false;}
  State state;if(!project_absent(current,boundary,state,error))return false;
  if(NativeAccess::observe_profile()!=current||!valid_boundary(boundary,error)) {
    error="SPURT absent profile/lifetime lease changed during capture";return false;
  }
  output=std::move(state);error.clear();return true;
}
}
// EMUCAP_SPU_RT_END
'''.replace('REGISTER_ROLES', registrations).replace('OBSERVE_ROLES', observations)


def apply(source, destination):
    source, destination = source.resolve(), destination.resolve()
    if not destination.is_relative_to(Path('/tmp')) or source == destination or source in destination.parents:
        raise SystemExit('SPURT overlay must be under /tmp outside native checkout')
    actual = subprocess.check_output(['git', '--no-optional-locks', '-C', str(source), 'rev-parse', 'HEAD'], text=True).strip()
    if actual != PIN:
        raise SystemExit('native pin mismatch')
    relative = Path('rpcs3/Emu/Cell/SPUInterpreter.cpp')
    target = destination / relative
    original = source / relative
    before = (target if target.exists() else original).read_text()
    names = schema(before)
    after = before if MARKER in before else patch_cpp(before) + reader(names)
    header = Path('rpcs3/Emu/Cell/SPUInterpreter.h')
    h = destination / header
    header_before = (h if h.exists() else source / header).read_text()
    patched = header_before
    include = '#include "emucap_rpcs3_spu_interpreter_state.h"\n'
    if include not in patched:
        patched = replace_once(patched, '#pragma once\n', '#pragma once\n' + include)
    friend = '\n\tfriend struct emucap_rpcs3::spu_interpreter_state::NativeAccess;'
    for declaration in ('struct spu_interpreter_rt_base\n{', 'struct spu_interpreter_rt : spu_interpreter_rt_base\n{'):
        if declaration + friend not in patched:
            patched = replace_once(patched, declaration, declaration + friend)
    if include not in header_before and patched.replace(include, '', 1).replace(friend, '') != header_before:
        raise SystemExit('SPURT header changed beyond include/two friends')
    # All source/header anchors validated before writing either file.
    target.parent.mkdir(parents=True, exist_ok=True)
    for path, text in ((target, after), (h, patched)):
        if not path.exists() or path.read_text() != text:
            path.write_text(text)
    manifest = dict(pin=PIN, roles=len(names), slots=2048, layout_change=False,
                    original_cpp_sha256=hashlib.sha256(original.read_bytes()).hexdigest(),
                    overlay_cpp_sha256=hashlib.sha256(after.encode()).hexdigest())
    (destination / 'spu-interpreter-state-manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    print('SPURT:200 actual constructor-traced fields +2048 native numeric-role slots; /tmp composed overlay only')


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('source', type=Path)
    parser.add_argument('destination', type=Path)
    args = parser.parse_args()
    apply(args.source, args.destination)
