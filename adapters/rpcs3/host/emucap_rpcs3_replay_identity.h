// Candidate only: real-artifact admission for the existing instruction journal.
#pragma once
#include "emucap_rpcs3_replay.h"
#include "emucap_front_auth.h"
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <fstream>
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace emucap_rpcs3_replay::identity {
using Digest=std::array<uint8_t,32>;
struct Identity { std::array<Digest,4> domains{}; };
inline bool valid(const Identity& id,std::string& error) {
    static const char* names[]={"content","firmware","build","profile"};
    for(size_t i=0;i<4;++i) if(std::all_of(id.domains[i].begin(),id.domains[i].end(),[](uint8_t x){return x==0;})) {
        error=std::string("RPC replay identity unavailable: ")+names[i]; return false;
    }
    error.clear();return true;
}
inline bool equal(const Identity& a,const Identity& b,std::string& error) {
    if(!valid(a,error)||!valid(b,error))return false;
    static const char* names[]={"content","firmware","build","profile"};
    for(size_t i=0;i<4;++i)if(a.domains[i]!=b.domains[i]) {
        error=std::string("RPC replay identity mismatch: ")+names[i];return false;
    }
    error.clear();return true;
}
using Hash=emucap_front_auth::detail::Sha256;
inline void field(Hash& hash,std::string_view value){emucap_front_auth::detail::AppendField(hash,value);}
inline bool file(const std::filesystem::path& path,Digest& out,std::string& error) {
    const int flags=O_RDONLY|O_CLOEXEC|(path=="/proc/self/exe"?0:O_NOFOLLOW);
    int fd=::open(path.c_str(),flags);
    if(fd<0){error="RPC identity cannot open artifact: "+path.string();return false;}
    struct Close { int fd;~Close(){::close(fd);} } close{fd};
    struct stat before{},after{};
    if(::fstat(fd,&before)||!S_ISREG(before.st_mode)){error="RPC identity artifact is not a regular file";return false;}
    Hash hash;std::array<uint8_t,65536> bytes{};uint64_t count=0;
    for(;;) {
        const auto n=::read(fd,bytes.data(),bytes.size());
        if(n<0){if(errno==EINTR)continue;error="RPC identity artifact read failed";return false;}
        if(n==0)break;
        count+=static_cast<uint64_t>(n);hash.Update(bytes.data(),static_cast<size_t>(n));
    }
    if(::fstat(fd,&after)||before.st_dev!=after.st_dev||before.st_ino!=after.st_ino||
       before.st_size!=after.st_size||count!=static_cast<uint64_t>(after.st_size)||
       before.st_mtim.tv_sec!=after.st_mtim.tv_sec||before.st_mtim.tv_nsec!=after.st_mtim.tv_nsec||
       before.st_ctim.tv_sec!=after.st_ctim.tv_sec||before.st_ctim.tv_nsec!=after.st_ctim.tv_nsec) {
        error="RPC identity artifact changed during read";return false;
    }
    out=hash.Finish();error.clear();return true;
}
using Entries=std::vector<std::pair<std::string,bool>>;
inline Entries inventory(const std::filesystem::path& root) {
    Entries entries;
    for(const auto& entry:std::filesystem::recursive_directory_iterator(root)) {
        const auto status=entry.symlink_status();
        if(std::filesystem::is_symlink(status)||(!std::filesystem::is_directory(status)&&!std::filesystem::is_regular_file(status)))
            throw std::runtime_error("RPC firmware contains unsupported symlink/special entry");
        entries.emplace_back(entry.path().lexically_relative(root).generic_string(),std::filesystem::is_directory(status));
    }
    std::sort(entries.begin(),entries.end());return entries;
}
inline bool tree(const std::filesystem::path& root,Digest& out,std::string& error) {
    try {
        if(!std::filesystem::is_directory(root))throw std::runtime_error("RPC identity firmware directory missing");
        const auto entries=inventory(root);
        if(entries.empty())throw std::runtime_error("RPC identity firmware tree is empty");
        Hash hash;field(hash,"RPC-firmware-tree-v1");bool has_file=false;
        for(const auto& entry:entries) {
            field(hash,entry.second?"directory":"file");field(hash,entry.first);
            if(!entry.second){Digest digest{};if(!file(root/entry.first,digest,error))return false;hash.Update(digest.data(),digest.size());has_file=true;}
        }
        if(!has_file||inventory(root)!=entries)throw std::runtime_error("RPC firmware inventory changed or contains no files");
        out=hash.Finish();error.clear();return true;
    } catch(const std::exception& e){error=e.what();return false;}
}
struct Artifacts {
    std::filesystem::path content,firmware,build,configuration;
    // Only selected semantic policy values; never generation/path/port/nonce.
    std::map<std::string,std::string> policy;
    std::map<std::string,std::filesystem::path> companions{};
};
inline bool capture(const Artifacts& paths,Identity& out,std::string& error) {
    Identity candidate;
    if(!file(paths.content,candidate.domains[0],error)||!tree(paths.firmware,candidate.domains[1],error)||
       !file(paths.build,candidate.domains[2],error))return false;
    Digest config{};if(!file(paths.configuration,config,error))return false;
    if(paths.policy.empty()){error="RPC semantic profile policy missing";return false;}
    Hash profile;field(profile,"RPC-semantic-profile-v2");field(profile,"selected-config");profile.Update(config.data(),config.size());
    for(const auto& item:paths.companions) {
        Digest digest{};if(!file(item.second,digest,error))return false;
        field(profile,item.first);profile.Update(digest.data(),digest.size());
    }
    field(profile,"policy");
    for(const auto& item:paths.policy){field(profile,item.first);field(profile,item.second);}
    candidate.domains[3]=profile.Finish();
    if(!valid(candidate,error))return false;
    out=candidate;error.clear();return true;
}
inline bool configuration_from_args(const std::vector<std::string>& args,std::filesystem::path& out,std::string& error) {
    size_t count=0;std::filesystem::path selected;
    for(size_t i=0;i<args.size();++i) {
        if(args[i].rfind("--config=",0)==0){error="RPC identity requires separate unambiguous --config";return false;}
        if(args[i]=="--config") {
            if(++count!=1||i+1==args.size()||args[i+1].empty()||args[i+1].rfind("--",0)==0) {
                error="RPC identity selected --config missing or ambiguous";return false;
            }
            selected=args[++i];
        }
    }
    if(count!=1){error="RPC identity actual --config unavailable";return false;}
    out=selected;error.clear();return true;
}
inline bool runtime_configuration(std::filesystem::path& out,std::string& error) {
    std::ifstream command("/proc/self/cmdline",std::ios::binary);
    if(!command){error="RPC identity cannot read actual process arguments";return false;}
    std::string raw;char ch=0;
    while(command.get(ch)){raw.push_back(ch);if(raw.size()>(1u<<20)){error="RPC identity process arguments exceed profile limit";return false;}}
    if(!command.eof()||raw.empty()||raw.back()!=char(0)){error="RPC identity process arguments are incomplete";return false;}
    std::vector<std::string> args;size_t at=0;
    while(at<raw.size()){const auto end=raw.find(char(0),at);args.push_back(raw.substr(at,end-at));at=end+1;}
    return configuration_from_args(args,out,error);
}
inline bool capture_runtime(const std::string& content,Identity& out,std::string& error) {
    const char* firmware=std::getenv("EMUCAP_RPCS3_FIRMWARE");
    if(!firmware||!*firmware){error="RPC runtime identity firmware path missing";return false;}
    std::filesystem::path configuration;
    if(!runtime_configuration(configuration,error))return false;
    Artifacts paths{content,std::filesystem::path(firmware)/"dev_flash","/proc/self/exe",configuration,{}};
    for(const char* key:{"EMUCAP_RPCS3_NATIVE_PROFILE","EMUCAP_RPCS3_NATIVE_SCHEDULER","EMUCAP_RPCS3_NATIVE_SPU_VERTICAL",
        "EMUCAP_RPCS3_PRIVATE_INPUT_MODE","EMUCAP_RPCS3_PRIVATE_INPUT","EMUCAP_RPCS3_PRIVATE_WATCHDOG",
        "EMUCAP_RPCS3_NATIVE_PHASE_ADDRESS","EMUCAP_RPCS3_NATIVE_PHASE_STOPS"}) {
        const char* value=std::getenv(key);paths.policy.emplace(key,value?std::string("present:")+value:"absent");
    }
    if(const char* input=std::getenv("EMUCAP_RPCS3_PRIVATE_INPUT");input&&*input) {
        if(std::strcmp(input,"digital-v1")&&std::strcmp(input,"digital-nousb-v1")) {
            error="RPC identity selected private input profile unknown";return false;
        }
        for(const char* name:{"input-config.yml","io-policy.yml"})paths.companions.emplace(name,configuration.parent_path()/name);
    }
    return capture(paths,out,error);
}
inline constexpr uint8_t kEnvelopeMagic[8]={'R','P','C','R','P','I','1',0};
inline constexpr size_t kEnvelopeHeader=8+4+4*32+8;
inline bool pack(const Identity& id,const std::vector<uint8_t>& journal,std::vector<uint8_t>& out,std::string& error) {
    Snapshot check;
    if(!valid(id,error)||!decode(journal,check,error))return false;
    std::vector<uint8_t> bytes(kEnvelopeMagic,kEnvelopeMagic+8);
    detail::put(bytes,1,4);
    for(const auto& domain:id.domains)bytes.insert(bytes.end(),domain.begin(),domain.end());
    detail::put(bytes,journal.size(),8);bytes.insert(bytes.end(),journal.begin(),journal.end());
    out=std::move(bytes);error.clear();return true;
}
inline bool unpack(const std::vector<uint8_t>& bytes,const Identity& actual,Identity& saved,
                   Snapshot& snapshot,std::vector<uint8_t>& journal,std::string& error) {
    if(bytes.size()<kEnvelopeHeader||std::memcmp(bytes.data(),kEnvelopeMagic,8)) {
        error="RPC replay requires a versioned identity-bound RPCRPI1 envelope";return false;
    }
    size_t at=8;uint64_t version=0,size=0;Identity candidate;
    if(!detail::get(bytes,at,version,4)||version!=1){error="unsupported RPC replay identity version";return false;}
    for(auto& domain:candidate.domains){std::copy_n(bytes.begin()+at,32,domain.begin());at+=32;}
    if(!equal(candidate,actual,error))return false;
    if(!detail::get(bytes,at,size,8)||size!=bytes.size()-at){error="RPC identity envelope length mismatch";return false;}
    std::vector<uint8_t> raw(bytes.begin()+at,bytes.end());Snapshot decoded;
    if(!decode(raw,decoded,error))return false;
    saved=candidate;snapshot=std::move(decoded);journal=std::move(raw);error.clear();return true;
}
} // namespace emucap_rpcs3_replay::identity
