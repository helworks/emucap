"""Exercise the real Cemu WUHB reader against colliding names in different parents.

Only the emulator's file/log plumbing is replaced with a small std::ifstream
adapter. The production reader, structs and endian types compile unchanged.
"""
import argparse
import os
from pathlib import Path
import struct
import subprocess
import tempfile


ADAPTER = Path(__file__).resolve().parents[1]
EMPTY = 0xFFFFFFFF


def fixture(path):
    """Write a valid WUHB whose single hash buckets force both collision chains."""
    names = ['', 'left', 'right', 'models', 'models']
    offsets = []
    cursor = 0
    for name in names:
        offsets.append(cursor)
        cursor += (24 + len(name) + 3) & ~3
    parents = [0, 0, 0, offsets[1], offsets[2]]
    next_dirs = [EMPTY, offsets[2], EMPTY, EMPTY, EMPTY]
    children = [offsets[1], offsets[3], offsets[4], EMPTY, EMPTY]
    file_names = ['cube.hasset', 'cube.hasset', 'right-only.hasset']
    payloads = [b'left-cube', b'right-cube', b'right-only']
    file_offsets = []
    file_cursor = 0
    for name in file_names:
        file_offsets.append(file_cursor)
        file_cursor += (32 + len(name) + 3) & ~3
    directories = bytearray(cursor)
    for i, name in enumerate(names):
        first_file = file_offsets[0] if i == 3 else file_offsets[1] if i == 4 else EMPTY
        record = struct.pack('>6I', parents[i], next_dirs[i], children[i], first_file,
                             offsets[i - 1] if i else EMPTY, len(name)) + name.encode()
        directories[offsets[i]:offsets[i] + len(record)] = record
    files = bytearray(file_cursor)
    data_cursor = 0
    for i, name in enumerate(file_names):
        record = struct.pack('>IIQQII', offsets[3] if i == 0 else offsets[4],
                             file_offsets[2] if i == 1 else EMPTY, data_cursor, len(payloads[i]),
                             file_offsets[i + 1] if i < 2 else EMPTY, len(name)) + name.encode()
        files[file_offsets[i]:file_offsets[i] + len(record)] = record
        data_cursor += len(payloads[i])
    dir_hash = 80
    dir_table = dir_hash + 4
    file_hash = dir_table + len(directories)
    file_table = file_hash + 4
    partition = file_table + len(files)
    header = struct.pack('>4sI9Q', b'WUHB', 80, dir_hash, 4, dir_table, len(directories),
                         file_hash, 4, file_table, len(files), partition)
    path.write_bytes(header + struct.pack('>I', offsets[4]) + directories
                     + struct.pack('>I', file_offsets[0]) + files + b''.join(payloads))


FILE_SHIM = r'''
#pragma once
#include <algorithm>
#include <cassert>
#include <climits>
#include <concepts>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
namespace fs = std::filesystem;
using uint64=uint64_t; using uint32=uint32_t; using uint16=uint16_t; using uint8=uint8_t;
using sint64=int64_t; using sint32=int32_t; using sint16=int16_t; using sint8=int8_t;
#include "Common/betype.h"
#define cemu_assert(x) assert(x)
#define cemu_assert_debug(x) assert(x)
enum class LogType { Force };
template<class... Args> void cemuLog_log(LogType, const char*, Args&&...) {}
class FileStream {
    std::ifstream File;
    explicit FileStream(const fs::path& path): File(path,std::ios::binary) {}
public:
    static FileStream* openFile2(const fs::path& path) {
        auto result=new FileStream(path);
        if(result->File) return result;
        delete result; return nullptr;
    }
    void SetPosition(uint64 offset) { File.clear(); File.seekg(offset); }
    uint32 readData(void* target,uint32 count) {
        File.read(static_cast<char*>(target),count); return static_cast<uint32>(File.gcount());
    }
    bool readU32(uint32& value) { return readData(&value,4)==4; }
};
'''

TEST = r'''
#include "Cafe/Filesystem/WUHB/WUHBReader.h"
#include <cstdio>
int main(int argc,char** argv) {
    std::unique_ptr<WUHBReader> reader(WUHBReader::FromPath(argv[1]));
    if(!reader) return 2;
    int failures=0;
    auto check=[&](bool value,const char* message) {
        if(!value) { std::fprintf(stderr,"FAIL: %s\n",message); ++failures; }
    };
    auto contents=[&](const char* path,const char* expected) {
        auto offset=reader->Lookup(path,true);
        if(offset==ROMFS_ENTRY_EMPTY) return false;
        auto size=reader->GetFileSize(offset);
        std::string bytes(size,'\0');
        return reader->ReadFromFile(offset,0,size,bytes.data())==size && bytes==expected;
    };
    auto left=reader->Lookup("left",false);
    auto right=reader->Lookup("right",false);
    auto leftModels=reader->Lookup("left/models",false);
    auto rightModels=reader->Lookup("right/models",false);
    check(leftModels!=ROMFS_ENTRY_EMPTY && reader->GetDirEntry(leftModels).parent==left,
          "directory collision must retain the requested left parent");
    check(rightModels!=ROMFS_ENTRY_EMPTY && reader->GetDirEntry(rightModels).parent==right,
          "directory collision must retain the requested right parent");
    check(contents("left/models/cube.hasset","left-cube"),"left file must read its own payload");
    check(contents("right/models/cube.hasset","right-cube"),"same-named right file must read its own payload");
    check(reader->Lookup("left/models/right-only.hasset",true)==ROMFS_ENTRY_EMPTY,
          "a file from a different parent must not appear under the left directory");
    check(contents("right/models/right-only.hasset","right-only"),"right-only file remains reachable");
    check(reader->Lookup("missing/models/cube.hasset",true)==ROMFS_ENTRY_EMPTY,"missing parent remains missing");
    if(argc>2) {
        std::unique_ptr<WUHBReader> real(WUHBReader::FromPath(argv[2]));
        check(real!=nullptr,"real artifact opens");
        if(real) for(auto path:{"content/cooked/engine/models/cube.hasset","content/cooked/engine/models/sphere.hasset"}) {
            auto offset=real->Lookup(path,true);
            check(offset!=ROMFS_ENTRY_EMPTY,path);
            if(offset!=ROMFS_ENTRY_EMPTY) check(real->GetFileSize(offset)>0,"real cooked model is nonempty");
        }
    }
    if(failures) return 1;
    std::puts("Cemu WUHB parent/name collision regression: ok");
}
'''


def main():
    """Build the production parser with a file adapter and execute the regression."""
    parser = argparse.ArgumentParser()
    parser.add_argument('--source', type=Path, default=ADAPTER / 'work/Cemu')
    parser.add_argument('--artifact', type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='cemu-wuhb-reader-') as temporary:
        root = Path(temporary)
        shim = root / 'Common'
        shim.mkdir()
        (shim / 'FileStream.h').write_text(FILE_SHIM)
        test = root / 'test.cpp'
        test.write_text(TEST)
        image = root / 'collision.wuhb'
        fixture(image)
        binary = root / 'test'
        subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++20', '-Wall', '-Wextra',
                        '-I' + str(root), '-I' + str(args.source / 'src'),
                        str(args.source / 'src/Cafe/Filesystem/WUHB/WUHBReader.cpp'),
                        str(test), '-o', str(binary)], check=True)
        subprocess.run([str(binary), str(image)] + ([str(args.artifact)] if args.artifact else []), check=True)


if __name__ == '__main__':
    main()
