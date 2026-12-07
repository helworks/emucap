"""Exercise the exact production restart method with real mkdir/env and a fixture exec.

No Cemu/guest is run. Only atomic file publication and exec are fixture seams;
the replay codec and restart method body are read from the maintained adapter.
"""
from pathlib import Path
import hashlib
import os
import subprocess
import tempfile

ADAPTER = Path(__file__).resolve().parents[1]
source = (ADAPTER / 'host/emucap_cemu.cpp').read_text()
signature = '\tbool restart_for_load('
start = source.index(signature)
opening = source.index('{', start)
depth, end = 1, opening + 1
while depth:
    depth += (source[end] == '{') - (source[end] == '}')
    end += 1
method = source[start:end].replace(' override', '')
print('production_restart_body_sha256=' + hashlib.sha256(method.encode()).hexdigest(), flush=True)

prefix = r'''
#include "emucap_cemu_replay.h"
#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
namespace fs = std::filesystem;
using emucap_cemu_replay::decode_log;
using emucap_cemu_replay::encode_log;
using emucap_cemu_replay::LoggedInput;
int writes = 0, executions = 0, env_calls = 0, fail_env_call = 0;
bool exec_environment_valid = false, real_exec = false;
int fixture_setenv(const char* key, const char* value, int replace) {
    ++env_calls;
    if (env_calls == fail_env_call) { errno = ENOMEM; return -1; }
    return ::setenv(key, value, replace);
}
namespace emucap_producer {
bool write_file_atomic(const std::string& path, const std::vector<uint8_t>& bytes, std::string&) {
    ++writes;
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    return bool(out);
}
}
int fixture_execl(const char* wrapper, const char* arg0, ...) {
    if (real_exec) {
        va_list values; va_start(values, arg0);
        const char* option = va_arg(values, const char*);
        const char* content = va_arg(values, const char*);
        va_end(values);
        return ::execl(wrapper, arg0, option, content, (char*)nullptr);
    }
    ++executions;
    exec_environment_valid = std::string(wrapper) == "/fixture/wrapper"
        && std::getenv("EMUCAP_CEMU_REPLAY") && std::getenv("EMUCAP_GENERATION_HOME")
        && std::string(std::getenv("EMUCAP_CEMU_REPLAY")) == std::string(std::getenv("EMUCAP_GENERATION_HOME")) + "/restart.replay"
        && std::string(std::getenv("EMUCAP_CEMU_RESTARTS")) == "1";
    errno = ENOEXEC; return -1;
}
#define execl fixture_execl
#define setenv fixture_setenv
class Backend {
    std::string content_ = "fixture.wuhb";
public:
'''
suffix = r'''
};
#undef execl
#undef setenv
int failures = 0, checks = 0;
void check(bool ok, const char* message) {
    ++checks;
    if (!ok) { ++failures; std::fprintf(stderr, "FAIL: %s\n", message); }
}
std::string env(const char* key) { const char* p = std::getenv(key); return p ? p : "<unset>"; }
void setup(const fs::path& base) {
    writes = executions = env_calls = fail_env_call = 0;
    exec_environment_valid = real_exec = false;
    setenv("EMUCAP_CEMU_WRAPPER", "/fixture/wrapper", 1);
    setenv("EMUCAP_CEMU_BASE_HOME", base.c_str(), 1);
    setenv("EMUCAP_CEMU_RESTARTS", "0", 1);
    setenv("EMUCAP_GENERATION_HOME", "original-generation", 1);
    setenv("EMUCAP_CEMU_REPLAY", "original-replay", 1);
}
void unchanged() {
    check(writes == 0, "rejection must precede replay publication");
    check(executions == 0, "rejection must precede exec");
    check(env("EMUCAP_CEMU_RESTARTS") == "0", "rejection preserves restart counter");
    check(env("EMUCAP_GENERATION_HOME") == "original-generation", "rejection preserves generation");
    check(env("EMUCAP_CEMU_REPLAY") == "original-replay", "rejection preserves replay environment");
}
int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "--rom") {
        if (std::string(argv[2]) != "fixture.wuhb") return 80;
        const char* generation = std::getenv("EMUCAP_GENERATION_HOME");
        const char* replay = std::getenv("EMUCAP_CEMU_REPLAY");
        const char* base = std::getenv("EMUCAP_CEMU_BASE_HOME");
        if (!generation || !replay || !base || env("EMUCAP_CEMU_RESTARTS") != "1"
            || std::string(generation) != std::string(base) + "/restart-1"
            || std::string(replay) != std::string(generation) + "/restart.replay") return 81;
        std::ifstream file(replay, std::ios::binary);
        std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(file), {}};
        uint64_t frame = 0, ram = 0, cpu = 0; std::string error;
        std::vector<LoggedInput> log;
        if (!decode_log(bytes, frame, ram, log, error, &cpu) || frame != 4 || ram != 123 || cpu != 456
            || log.size() != 1 || log[0].value != 0x8000) return 82;
        std::puts("real exec child: replay/environment/arguments verified (not Cemu/guest)");
        return 0;
    }
    if (argc != 2) return 2;
    const fs::path root = argv[1];
    Backend backend;
    const auto payload = encode_log(4, 123, {{0,0,0x8000,{}}}, 456);
    for (const auto* kind : {"directory", "file", "symlink", "missing-parent"}) {
        fs::path base = root / kind;
        if (std::string(kind) != "missing-parent") fs::create_directories(base);
        fs::path target = base / "restart-1";
        if (std::string(kind) == "directory") {
            fs::create_directory(target);
            std::ofstream(target / "guest-save") << "preserve";
        } else if (std::string(kind) == "file") {
            std::ofstream(target) << "preserve";
        } else if (std::string(kind) == "symlink") {
            fs::create_directory(root / "foreign-profile");
            std::ofstream(root / "foreign-profile" / "guest-save") << "preserve";
            fs::create_directory_symlink(root / "foreign-profile", target);
        }
        setup(base);
        std::string error;
        check(!backend.restart_for_load(payload, 4, error), "non-fresh profile must be rejected");
        check(error.find("fresh Cemu restart profile") != std::string::npos,
              "creation failure reports the fresh-profile operation");
        check(error.find(std::strerror(std::string(kind) == "missing-parent" ? ENOENT : EEXIST)) != std::string::npos,
              "creation failure retains useful errno");
        unchanged();
        check(!fs::exists(base / "restart-1.replay") && !fs::exists(target / "restart.replay"), "rejection leaves no replay artifact");
        if (std::string(kind) == "directory")
            check(fs::file_size(target / "guest-save") == 8, "existing save data preserved");
        if (std::string(kind) == "symlink")
            check(fs::is_symlink(target) && fs::file_size(root / "foreign-profile" / "guest-save") == 8,
                  "foreign symlink target preserved");
    }
    fs::path clean = root / "clean";
    fs::create_directory(clean);
    setup(clean);
    std::string error;
    check(!backend.restart_for_load(payload, 4, error), "fixture exec returns a controlled failure");
    check(writes == 1 && executions == 1, "clean profile reaches one publication and exec");
    check(fs::is_directory(clean / "restart-1"), "clean path creates a new profile");
    check(exec_environment_valid, "exec observes copied wrapper and correct new generation/replay/counter");
    check(env("EMUCAP_CEMU_RESTARTS") == "0", "exec failure restores restart counter");
    check(env("EMUCAP_GENERATION_HOME") == "original-generation", "exec failure restores generation");
    check(env("EMUCAP_CEMU_REPLAY") == "original-replay", "exec failure restores replay environment");
    check(error.find(std::strerror(ENOEXEC)) != std::string::npos, "exec error remains observable");
    std::ifstream input(clean / "restart-1" / "restart.replay", std::ios::binary);
    std::vector<uint8_t> actual{std::istreambuf_iterator<char>(input), {}};
    check(actual == payload, "clean publication contains byte-exact replay payload");
    uint64_t frame = 0, ram = 0, cpu = 0;
    std::vector<LoggedInput> log;
    check(decode_log(actual, frame, ram, log, error, &cpu) && frame == 4 && ram == 123 && cpu == 456
          && log.size() == 1, "clean replay preserves frame/input/RAM/PPC fields");
    for (int failing_call : {1, 2, 3}) {
        fs::path base = root / ("env-failure-" + std::to_string(failing_call));
        fs::create_directory(base);
        setup(base);
        fail_env_call = failing_call;
        error.clear();
        check(!backend.restart_for_load(payload, 4, error), "environment failure is rejected");
        check(error.find("environment") != std::string::npos && error.find(std::strerror(ENOMEM)) != std::string::npos,
              "environment failure retains operation and errno");
        check(executions == 0, "failed environment must not exec");
        check(env("EMUCAP_CEMU_RESTARTS") == "0" && env("EMUCAP_GENERATION_HOME") == "original-generation"
              && env("EMUCAP_CEMU_REPLAY") == "original-replay", "partial environment mutation is rolled back");
    }
    fs::path absent = root / "absent";
    fs::create_directory(absent);
    setup(absent);
    unsetenv("EMUCAP_CEMU_RESTARTS");
    unsetenv("EMUCAP_GENERATION_HOME");
    setenv("EMUCAP_CEMU_REPLAY", "", 1);
    error.clear();
    check(!backend.restart_for_load(payload, 4, error), "exec fixture fails with originally absent/empty environment");
    check(exec_environment_valid && executions == 1, "originally absent environment still configures exec correctly");
    check(env("EMUCAP_CEMU_RESTARTS") == "<unset>" && env("EMUCAP_GENERATION_HOME") == "<unset>"
          && env("EMUCAP_CEMU_REPLAY").empty(), "rollback distinguishes absent variables from empty values");
    for (bool mismatch : {false, true}) {
        setup(clean);
        error.clear();
        check(!backend.restart_for_load(mismatch ? payload : std::vector<uint8_t>{}, 99, error),
              "invalid payload or frame rejected before filesystem effects");
        unchanged();
    }
    fs::path real_base = root / "real-exec";
    fs::create_directory(real_base);
    setup(real_base);
    const pid_t pid = fork();
    if (pid == 0) {
        setenv("EMUCAP_CEMU_WRAPPER", argv[0], 1);
        real_exec = true;
        std::string ignored;
        backend.restart_for_load(payload, 4, ignored);
        _exit(90);
    }
    int child_status = 0;
    check(pid > 0 && waitpid(pid, &child_status, 0) == pid && WIFEXITED(child_status)
          && WEXITSTATUS(child_status) == 0, "clean path performs real exec with exact payload/environment/arguments");
    check(fs::exists(real_base / "restart-1" / "restart.replay"), "real exec retained the published restart replay");
    std::printf("restart profile: %d checks, %d failures (component fixture; no guest)\n", checks, failures);
    return failures ? 1 : 0;
}
'''
with tempfile.TemporaryDirectory(prefix='cemu-restart-profile-') as tmp:
    tmp = Path(tmp)
    cpp = tmp / 'restart.cpp'
    cpp.write_text(prefix + method + suffix)
    executable = tmp / 'restart'
    subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++17', '-Wall', '-Wextra', '-Werror',
                    '-I' + str(ADAPTER / 'host'), str(cpp), '-o', str(executable)], check=True)
    run_root = tmp / 'profiles'
    run_root.mkdir()
    result = subprocess.run([str(executable), str(run_root)])
    raise SystemExit(result.returncode)
