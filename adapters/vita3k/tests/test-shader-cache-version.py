"""Exercise actual shader-cache lookup with a seeded old-version entry.

Only conversion and program hashing are doubles; file lookup and naming execute
the existing renderer function. No user cache or configuration is opened.
"""
from pathlib import Path
import os
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
tree = root / 'work/Vita3K/vita3k'
source = (tree / 'renderer/src/shaders.cpp').read_text()
header = Path(os.environ.get('VTST_CACHE_HEADER', tree / 'shader/include/shader/spirv_recompiler.h'))
version = int(re.search(r'CURRENT_VERSION\s*=\s*(\d+)', header.read_text()).group(1))
read_file = source[source.index('static bool load_shader('):source.index('static Sha256Hash get_shader_hash(')]
functions = source[source.index('template <typename R>\nstatic R load_shader_generic('):source.index('std::string load_glsl_shader(')]
harness = r'''
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
namespace fs = std::filesystem;
namespace fmt {
template<class T> std::string text(const T& v) { std::ostringstream s;s<<v;return s.str(); }
inline std::string format(std::string s) {return s;}
template<class T,class... Rest> std::string format(std::string s,const T& value,const Rest&... rest) {
    s.replace(s.find("{}"),2,text(value));return format(s,rest...);
}
}
#define LOG_INFO(...) ((void)0)
struct SceGxmProgram { uint32_t size=4; };
struct FeatureState {};
std::string get_shader_hash(const SceGxmProgram&) {return "unchanged-gxp";}
std::string hex_string(const std::string& s) {return s;}
namespace fs_utils {
void dump_data(const fs::path& path,const void* data,size_t size) {
    fs::create_directories(path.parent_path());std::ofstream f(path,std::ios::binary);
    f.write(static_cast<const char*>(data),size);
}
}
namespace shader {
enum class Target {GLSLOpenGL,SPIRV};struct Hints{};
struct GeneratedShader {std::string glsl;std::vector<uint32_t> spirv;};
int Conversions=0;
template<class Callback> GeneratedShader convert_gxp(const SceGxmProgram&,const std::string&,
 const FeatureState&,Target,const Hints&,bool,bool,Callback) {
    ++Conversions;return {"new translation",{0x07230203,16,0xabcdef}};
}
}
// ACTUAL_FUNCTIONS
int main(int argc,char** argv) {
    assert(argc==2);fs::path base=argv[1],cache=base/"cache",logs=base/"logs";
    const std::vector<uint32_t> old={0x07230203,15,0x123456};
    const fs::path oldfile=cache/"vk15-unchanged-gxp.spv";
    fs_utils::dump_data(oldfile,old.data(),old.size()*sizeof(uint32_t));
    const auto oldtime=fs::last_write_time(oldfile);
    auto run=[&] {return load_shader_generic(shader::Target::SPIRV,SceGxmProgram{},FeatureState{},shader::Hints{},false,cache,logs,"spirv","vkVERSION",true);};
    const auto first=run();
    assert(shader::Conversions==1 && "old-version cache was reused instead of recompiling");
    assert((first.spirv==std::vector<uint32_t>{0x07230203,16,0xabcdef}));
    const auto second=run();assert(second.spirv==first.spirv && shader::Conversions==1);
    assert(load_shader_generic<std::vector<uint32_t>>(oldfile)==old);
    assert(fs::last_write_time(oldfile)==oldtime);
    assert(fs::exists(cache/"vk16-unchanged-gxp.spv"));
    std::cout<<"PASS: actual lookup ignores seeded vk15, generates vk16 once, reuses vk16 and leaves vk15 bytes/mtime intact\n";
}
'''.replace('// ACTUAL_FUNCTIONS', read_file + functions).replace('vkVERSION', f'vk{version}')
with tempfile.TemporaryDirectory(prefix='vita-cache-version-') as temporary:
    folder = Path(temporary)
    (folder / 'test.cpp').write_text(harness)
    subprocess.run(['c++','-std=c++23','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all',str(folder/'test.cpp'),'-o',str(folder/'test')],check=True)
    subprocess.run([str(folder/'test'),str(folder/'private-fixture')],check=True,
                   env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0'))
