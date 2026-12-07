"""Check restart journal publication with the real backend method and file writer.

No emulator/guest runs. The backend body and write_file_atomic are extracted
from physical maintained sources; exec is the existing fixture seam.
"""
from pathlib import Path
import ast
import hashlib
import os
import subprocess
import tempfile

ADAPTER = Path(__file__).resolve().parents[1]

def function(source, signature):
    start = source.index(signature)
    at = source.index('{', start)
    depth, end = 1, at + 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]

native_path = ADAPTER / 'host/emucap_cemu.cpp'
common_path = ADAPTER.parent / '_common/emucap_producer.cpp'
native = function(native_path.read_text(), '\tbool restart_for_load(').replace(' override', '')
writer = function(common_path.read_text(), 'bool write_file_atomic(')
# Reuse the existing process/environment fixture declarations, not its test main.
tree = ast.parse((ADAPTER / 'tests/test-restart-profile.py').read_text())
prefix = next(ast.literal_eval(node.value) for node in tree.body
              if isinstance(node, ast.Assign) and any(isinstance(t, ast.Name) and t.id == 'prefix' for t in node.targets))
stub = function(prefix, 'bool write_file_atomic(')
prefix = prefix.replace(stub, 'int current_pid() { return static_cast<int>(getpid()); }\n' + writer)
print('backend_sha256=' + hashlib.sha256(native.encode()).hexdigest())
print('real_writer_sha256=' + hashlib.sha256(writer.encode()).hexdigest(), flush=True)

main = r'''
};
#undef execl
#undef setenv
int checks = 0, failures = 0;
void check(bool ok, const char* why) {
    ++checks;
    if (!ok) { ++failures; std::fprintf(stderr, "FAIL: %s\n", why); }
}
std::vector<uint8_t> read(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
void setup(const fs::path& base) {
    executions = env_calls = fail_env_call = 0;
    real_exec = false;
    setenv("EMUCAP_CEMU_WRAPPER", "/fixture/wrapper", 1);
    setenv("EMUCAP_CEMU_BASE_HOME", base.c_str(), 1);
    setenv("EMUCAP_CEMU_RESTARTS", "0", 1);
    setenv("EMUCAP_GENERATION_HOME", "original-generation", 1);
    setenv("EMUCAP_CEMU_REPLAY", "original-replay", 1);
}
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const fs::path root = argv[1];
    Backend backend;
    const auto payload = encode_log(4, 123, {{0, 0, 0x8000, {}}}, 456);
    const fs::path base = root / "valid";
    fs::create_directory(base);
    const fs::path checkpoint = base / "restart-1.replay";
    std::vector<uint8_t> original{'E','M','U','C','A','P','P','1',4,'c','e','m','u'};
    emucap_cemu_replay::put64(original, 4);
    original.insert(original.end(), payload.begin(), payload.end());
    {
        std::ofstream out(checkpoint, std::ios::binary);
        out.write(reinterpret_cast<const char*>(original.data()), original.size());
    }
    setup(base);
    std::string error;
    check(!backend.restart_for_load(payload, 4, error), "exec fixture must return its explicit failure");
    check(executions == 1, "clean restart still reaches exec once");
    check(exec_environment_valid, "exec receives the journal inside the new profile");
    check(read(checkpoint) == original, "existing sibling checkpoint must not be overwritten by replay publication");
    const fs::path journal = base / "restart-1" / "restart.replay";
    check(read(journal) == payload, "raw replay is published inside the freshly owned profile");
    check(!fs::exists(journal.string() + ".tmp-" + std::to_string(getpid())), "writer leaves no temporary journal");
    check(std::string(std::getenv("EMUCAP_CEMU_RESTARTS")) == "0"
          && std::string(std::getenv("EMUCAP_GENERATION_HOME")) == "original-generation"
          && std::string(std::getenv("EMUCAP_CEMU_REPLAY")) == "original-replay",
          "failed exec restores prior environment after real file publication");
    auto truncated = payload; truncated.pop_back();
    auto trailing = payload; trailing.push_back(0);
    std::vector<std::vector<uint8_t>> invalid{
        {}, truncated, trailing,
        encode_log(4, 123, {{0, 9, 0, {}}}, 456),
        encode_log(4, 123, {{0, 0, 1, {}}}, 456),
        encode_log(4, 123, {{0, 1, 0xffffffff, {1,2}}}, 456),
        encode_log(4, 123, {{4, 0, 4, {}}, {2, 0, 8, {}}}, 456)
    };
    for (size_t i = 0; i < invalid.size(); ++i) {
        const fs::path next = root / ("invalid-" + std::to_string(i));
        fs::create_directory(next);
        setup(next); error.clear();
        check(!backend.restart_for_load(invalid[i], 4, error), "malformed replay rejected");
        check(!error.empty(), "malformed replay explains rejection");
        check(executions == 0, "malformed replay cannot exec");
        check(!fs::exists(next / "restart-1"), "malformed replay cannot create a profile");
        check(fs::is_empty(next), "malformed replay cannot publish journal or temporary artifact");
        check(env_calls == 0, "malformed replay cannot mutate restart environment");
    }
    std::printf("real replay publication: %d checks, %d failures (component; no guest)\n", checks, failures);
    return failures ? 1 : 0;
}
'''
with tempfile.TemporaryDirectory(prefix='cemu-real-publication-') as tmp:
    tmp = Path(tmp)
    (tmp / 'check.cpp').write_text(prefix + native + main)
    exe = tmp / 'check'
    subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++17', '-Wall', '-Wextra', '-Werror',
                    '-I' + str(ADAPTER / 'host'), str(tmp / 'check.cpp'), '-o', str(exe)], check=True)
    profiles = tmp / 'profiles'; profiles.mkdir()
    raise SystemExit(subprocess.run([str(exe), str(profiles)]).returncode)
