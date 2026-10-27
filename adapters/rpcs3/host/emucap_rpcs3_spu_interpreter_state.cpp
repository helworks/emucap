// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_spu_interpreter_state.h"
#include "emucap_rpcs3.h"
#include <algorithm>
#include <map>
#include <mutex>
namespace emucap_rpcs3::spu_interpreter_state {
namespace {
constexpr std::array<std::string_view,role_count> roles={
  "UNK",
  "HEQ",
  "HEQI",
  "HGT",
  "HGTI",
  "HLGT",
  "HLGTI",
  "HBR",
  "HBRA",
  "HBRR",
  "STOP",
  "STOPD",
  "LNOP",
  "NOP",
  "SYNC",
  "DSYNC",
  "MFSPR",
  "MTSPR",
  "RDCH",
  "RCHCNT",
  "WRCH",
  "LQD",
  "LQX",
  "LQA",
  "LQR",
  "STQD",
  "STQX",
  "STQA",
  "STQR",
  "CBD",
  "CBX",
  "CHD",
  "CHX",
  "CWD",
  "CWX",
  "CDD",
  "CDX",
  "ILH",
  "ILHU",
  "IL",
  "ILA",
  "IOHL",
  "FSMBI",
  "AH",
  "AHI",
  "A",
  "AI",
  "SFH",
  "SFHI",
  "SF",
  "SFI",
  "ADDX",
  "CG",
  "CGX",
  "SFX",
  "BG",
  "BGX",
  "MPY",
  "MPYU",
  "MPYI",
  "MPYUI",
  "MPYH",
  "MPYS",
  "MPYHH",
  "MPYHHA",
  "MPYHHU",
  "MPYHHAU",
  "CLZ",
  "CNTB",
  "FSMB",
  "FSMH",
  "FSM",
  "GBB",
  "GBH",
  "GB",
  "AVGB",
  "ABSDB",
  "SUMB",
  "XSBH",
  "XSHW",
  "XSWD",
  "AND",
  "ANDC",
  "ANDBI",
  "ANDHI",
  "ANDI",
  "OR",
  "ORC",
  "ORBI",
  "ORHI",
  "ORI",
  "ORX",
  "XOR",
  "XORBI",
  "XORHI",
  "XORI",
  "NAND",
  "NOR",
  "EQV",
  "MPYA",
  "SELB",
  "SHUFB",
  "SHLH",
  "SHLHI",
  "SHL",
  "SHLI",
  "SHLQBI",
  "SHLQBII",
  "SHLQBY",
  "SHLQBYI",
  "SHLQBYBI",
  "ROTH",
  "ROTHI",
  "ROT",
  "ROTI",
  "ROTQBY",
  "ROTQBYI",
  "ROTQBYBI",
  "ROTQBI",
  "ROTQBII",
  "ROTHM",
  "ROTHMI",
  "ROTM",
  "ROTMI",
  "ROTQMBY",
  "ROTQMBYI",
  "ROTQMBYBI",
  "ROTQMBI",
  "ROTQMBII",
  "ROTMAH",
  "ROTMAHI",
  "ROTMA",
  "ROTMAI",
  "CEQB",
  "CEQBI",
  "CEQH",
  "CEQHI",
  "CEQ",
  "CEQI",
  "CGTB",
  "CGTBI",
  "CGTH",
  "CGTHI",
  "CGT",
  "CGTI",
  "CLGTB",
  "CLGTBI",
  "CLGTH",
  "CLGTHI",
  "CLGT",
  "CLGTI",
  "BR",
  "BRA",
  "BRSL",
  "BRASL",
  "BI",
  "IRET",
  "BISLED",
  "BISL",
  "BRNZ",
  "BRZ",
  "BRHNZ",
  "BRHZ",
  "BIZ",
  "BINZ",
  "BIHZ",
  "BIHNZ",
  "FA",
  "DFA",
  "FS",
  "DFS",
  "FM",
  "DFM",
  "DFMA",
  "DFNMS",
  "DFMS",
  "DFNMA",
  "FREST",
  "FRSQEST",
  "FI",
  "CSFLT",
  "CFLTS",
  "CUFLT",
  "CFLTU",
  "FRDS",
  "FESD",
  "FCEQ",
  "FCMEQ",
  "FCGT",
  "FCMGT",
  "FSCRWR",
  "FSCRRD",
  "DFCEQ",
  "DFCMEQ",
  "DFCGT",
  "DFCMGT",
  "DFTSV",
  "FMA",
  "FNMS",
  "FMS"
};
struct Registry {std::mutex mutex;std::map<const void*,Birth> births;std::map<const void*,std::string> failures;};
Registry& registry(){static Registry value;return value;}
bool fail(std::string& error,const char* why){error=why;return false;}
bool profile_valid(const Profile& p){const auto& v=p.values;return v[0]<=1&&v[1]<=3&&(v[2]==1||v[2]==2)&&v[3]>=1&&v[3]<=3;}
void word(State& s,std::string key,std::uint64_t value){s.words.emplace_back(std::move(key),value);}
void text(State& s,const std::string& key,std::string_view value){word(s,key+".length",value.size());for(std::size_t i=0;i<value.size();++i)word(s,key+"."+std::to_string(i),static_cast<unsigned char>(value[i]));}
void prefix(State& s,const Profile& p,bool present){word(s,"schema",0x5350555254000001ull);word(s,"present",present);for(std::size_t i=0;i<profile_keys.size();++i)word(s,"profile."+std::string(profile_keys[i]),p.values[i]);}
template<class T> bool ordered(std::span<const T> input,std::vector<const T*>& result,std::string& error){
  if(input.size()!=role_count)return fail(error,"SPURT requires all 200 named native fields");
  std::map<std::string_view,const T*,std::less<>> indexed;
  for(const auto& item:input)if(!indexed.emplace(item.role,&item).second)return fail(error,"duplicate native SPURT role");
  result.clear();for(auto name:roles){auto it=indexed.find(name);if(it==indexed.end())return fail(error,"missing or unknown native SPURT role");result.push_back(it->second);}return true;
}
struct Event {Code target=nullptr;Choice choice;};
struct Trace {const void* owner=nullptr;Profile profile;bool bad=false,have_last=false;Event last;std::optional<std::uint64_t> flags;std::map<const void*,Event> cells;};
thread_local Trace trace;
}
std::span<const std::string_view> known_roles(){return roles;}
bool valid_boundary(const FrozenBoundary& b,std::string& error){
  const auto* pause=emucap_rpcs3_pause_coordinator();
  if(!b.generation||!b.native_lifetimes||!b.config_lifetime||!b.code_lifetimes||!b.all_writers_excluded||!b.verify_retained||!pause||!pause->is_quiescent(b.generation)||!b.verify_retained(b.generation))
    return fail(error,"SPURT requires same frozen generation and independently retained native/config/code lifetimes and writer exclusion");
  // A verifier can revoke the lease while reporting true. Validate the actual
  // coordinator again after the callback, including on the final publication check.
  if(emucap_rpcs3_pause_coordinator()!=pause||!pause->is_quiescent(b.generation))
    return fail(error,"SPURT actual coordinator/generation changed inside retained lease verifier");
  return true;
}
bool seal(const void* owner,const Birth& input,const Profile& after,std::string& error){
  if(!owner||!profile_valid(input.profile)||input.profile!=after)return fail(error,"SPURT missing owner or invalid/changed birth config");
  if(input.selected_flags!=input.profile.values[0])return fail(error,"SPURT actual selected use_dfma differs from birth config");
  if(input.lut_roles.size()!=lut_count||input.lut.size()!=lut_count)return fail(error,"SPURT requires complete 2048-slot decoder");
  std::vector<const Binding*> order;if(!ordered<Binding>(input.roles,order,error))return false;
  Birth birth;birth.profile=input.profile;birth.selected_flags=input.selected_flags;birth.lut_roles=input.lut_roles;birth.lut=input.lut;
  for(std::size_t i=0;i<order.size();++i){const auto& b=*order[i];
    // At this pin every INIT(name) has no relevant flags, even when selected DFMA is set.
    if(!b.target||b.choice.factory!=roles[i]||!b.choice.flags.empty())return fail(error,"SPURT target/factory/actual empty Flags pack differs from native constructor");
    birth.roles.push_back(b);
  }
  for(std::size_t i=0;i<lut_count;++i){const auto id=birth.lut_roles[i];if(!id||id>role_count||birth.lut[i]!=birth.roles[id-1].target)return fail(error,"SPURT decoder slot does not match its native numeric named role");}
  auto& reg=registry();std::lock_guard lock(reg.mutex);
  if(reg.births.contains(owner))return fail(error,"SPURT owner already sealed");
  if(reg.failures.contains(owner))return fail(error,"SPURT birth already rejected; fresh constructor trace required");
  reg.births.emplace(owner,std::move(birth));error.clear();return true;
}
void retire(const void* owner){auto& reg=registry();std::lock_guard lock(reg.mutex);reg.births.erase(owner);reg.failures.erase(owner);}
void abort_birth(const void* owner,std::string_view why){auto& reg=registry();std::lock_guard lock(reg.mutex);reg.births.erase(owner);reg.failures[owner]=why;}
bool project(const void* owner,const Profile& current,std::span<const Observed> observed,std::span<const Code> lut,const FrozenBoundary& boundary,State& output,std::string& error){
  if(!valid_boundary(boundary,error))return false;
  Birth birth;{auto& reg=registry();std::lock_guard lock(reg.mutex);const auto it=reg.births.find(owner);if(it==reg.births.end()){
    const auto f=reg.failures.find(owner);error=f==reg.failures.end()?"actual SPURT constructor registration missing":f->second;return false;}birth=it->second;}
  if(current!=birth.profile)return fail(error,"SPURT current config/code platform differs from immutable birth");
  std::vector<const Observed*> order;if(!ordered<Observed>(observed,order,error))return false;
  if(lut.size()!=lut_count)return fail(error,"partial current SPURT decoder");
  for(std::size_t i=0;i<role_count;++i)if(order[i]->target!=birth.roles[i].target)return fail(error,"changed/unknown SPURT target or named role misroute");
  for(std::size_t i=0;i<lut_count;++i)if(lut[i]!=birth.lut[i])return fail(error,"changed/unknown SPURT decoder slot");
  State state;prefix(state,birth.profile,true);word(state,"constructor.selected_flags",birth.selected_flags);word(state,"catalog.count",role_count);
  // Alias IDs are first native role IDs, never pointer order or address hashes.
  std::vector<std::pair<Code,std::size_t>> aliases;
  for(std::size_t i=0;i<role_count;++i){const auto& b=birth.roles[i];const auto key="role."+std::to_string(i+1);
    text(state,key+".name",b.role);word(state,key+".factory.kind",1);text(state,key+".factory",b.choice.factory);
    word(state,key+".flags.count",b.choice.flags.size());for(std::size_t n=0;n<b.choice.flags.size();++n)word(state,key+".flags."+std::to_string(n),b.choice.flags[n]);
    auto alias=std::find_if(aliases.begin(),aliases.end(),[&](const auto& a){return a.first==b.target;});
    if(alias==aliases.end()){aliases.emplace_back(b.target,i+1);word(state,key+".alias",i+1);}else word(state,key+".alias",alias->second);
  }
  word(state,"decoder.count",lut_count);word(state,"decoder.invalid_role",1);
  for(std::size_t i=0;i<lut_count;++i)word(state,"decoder."+std::to_string(i),birth.lut_roles[i]);
  if(!valid_boundary(boundary,error))return false;
  output=std::move(state);error.clear();return true;
}
bool project_absent(const Profile& current,const FrozenBoundary& boundary,State& output,std::string& error){
  if(!valid_boundary(boundary,error))return false;
  if(!profile_valid(current))return fail(error,"absent SPURT still requires known actual config/code platform");
  State state;prefix(state,current,false);if(!valid_boundary(boundary,error))return false;
  output=std::move(state);error.clear();return true;
}
void begin_trace(const void* owner,const Profile& profile){
  if(trace.owner){abort_birth(trace.owner,"nested SPURT constructor trace");abort_birth(owner,"nested SPURT constructor trace");trace.bad=true;return;}
  retire(owner);trace=Trace{};trace.owner=owner;trace.profile=profile;trace.bad=!owner||!profile_valid(profile);
}
void selected_flags(const void* owner,std::uint64_t flags){if(trace.owner!=owner||trace.flags)trace.bad=true;else trace.flags=flags;}
void returned(const void* owner,Code target,std::string_view factory,std::span<const std::uint64_t> flags){
  if(trace.owner!=owner||trace.have_last){trace.bad=true;return;}
  trace.last={target,{std::string(factory),{flags.begin(),flags.end()}}};trace.have_last=true;
}
void selected(const void* owner,const void* cell,Code target){
  if(trace.owner!=owner||!cell||!trace.have_last||trace.last.target!=target||!trace.cells.emplace(cell,trace.last).second)trace.bad=true;
  trace.have_last=false;
}
bool traced_choice(const void* owner,const void* cell,Code target,Choice& output,std::string& error){
  if(trace.owner!=owner||trace.bad||trace.have_last)return fail(error,"SPURT constructor selector/cell trace missing/nested/ambiguous");
  auto it=trace.cells.find(cell);if(it==trace.cells.end()||it->second.target!=target)return fail(error,"SPURT role lacks its exact native assignment/selector result");output=it->second.choice;return true;
}
Profile trace_profile(const void* owner){return trace.owner==owner?trace.profile:Profile{};}
std::size_t traced_count(const void* owner){return trace.owner==owner&&!trace.bad&&!trace.have_last?trace.cells.size():0;}
std::optional<std::uint64_t> traced_selected_flags(const void* owner){return trace.owner==owner&&!trace.bad&&!trace.have_last?trace.flags:std::nullopt;}
void finish_trace(const void* owner){if(trace.owner==owner)trace=Trace{};}
}
