"""Optional method-only pause diagnostics in a temporary native header."""
from contextlib import ExitStack
import hashlib
import os
from pathlib import Path
import secrets
import stat
import sys

BASE_SHA256 = 'f908d0887174b7108b27aa0f51fbf8b271c42469352fb3aaa7f84f92436f2afe'
TARGET = Path('rpcs3/Emu/emucap/emucap_rpcs3_pause.h')
FOOTER = b'} // namespace emucap_rpcs3\n'
ANCHOR = b'  size_t actor_count() const {\n'
INCLUDE = b'#include <condition_variable>\n'
PATCHED_INCLUDE = INCLUDE + b'#include <string>\n#include <vector>\n#include <utility>\n'
METHOD = b'''  std::vector<std::pair<std::string, uint64_t>> diagnostic_words() const {
    std::lock_guard<std::mutex> lock(mutex_);
    uint64_t running=0,parked=0,safe=0;
    for(const auto& actor:actors_) {
      if(actor.second==State::running)++running;
      else if(actor.second==State::parked)++parked;
      else ++safe;
    }
    return {{"generation",generation_},{"paused",paused_},{"cancelled",cancelled_},
            {"actors",actors_.size()},{"running",running},{"parked",parked},{"safe_wait",safe}};
  }
'''


def patch(data):
    # Authenticate the complete original header, not just the insertion anchor.
    # Other owners' EOF helpers are opaque suffix bytes and remain untouched.
    end = data.find(FOOTER)
    if end < 0:
        raise ValueError('pause header footer drift')
    end += len(FOOTER)
    header, suffix = data[:end], data[end:]
    if hashlib.sha256(header).hexdigest() == BASE_SHA256:
        return header.replace(INCLUDE, PATCHED_INCLUDE, 1).replace(ANCHOR, METHOD + ANCHOR, 1) + suffix
    if header.count(METHOD) == 1 and header.count(PATCHED_INCLUDE) == 1:
        original = header.replace(METHOD, b'', 1).replace(PATCHED_INCLUDE, INCLUDE, 1)
        if hashlib.sha256(original).hexdigest() == BASE_SHA256:
            return data
    raise ValueError('pause header or diagnostic method drift')


def apply(root):
    # Do not resolve away a symlink or '..' before validating the supplied path.
    if not root.is_absolute() or '..' in root.parts or root == Path('/tmp') or not root.is_relative_to('/tmp'):
        raise ValueError('overlay must be a strict absolute descendant of /tmp without parent traversal')
    with ExitStack() as stack:
        def retain(fd):
            stack.callback(os.close, fd)
            return fd

        flags = os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW
        parent = retain(os.open('/tmp', flags))
        for component in (*root.relative_to('/tmp').parts, *TARGET.parts[:-1]):
            parent = retain(os.open(component, flags, dir_fd=parent))
        leaf = TARGET.name
        source = retain(os.open(leaf, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK, dir_fd=parent))
        before = os.fstat(source)
        if not stat.S_ISREG(before.st_mode) or before.st_nlink != 1:
            raise ValueError('pause header must be a regular file without hardlink aliases')
        chunks = []
        while chunk := os.read(source, 65536):
            chunks.append(chunk)
        data = b''.join(chunks)
        updated = patch(data)
        if updated == data:
            return

        # Every path/header rejection above precedes any write. Publish only a
        # complete new file, relative to the directory opened without symlinks.
        temporary = '.' + leaf + '.trace-' + secrets.token_hex(12)
        fd = os.open(temporary, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600, dir_fd=parent)
        try:
            with os.fdopen(fd, 'wb') as output:
                output.write(updated)
                os.fchmod(output.fileno(), stat.S_IMODE(before.st_mode))
            current = os.stat(leaf, dir_fd=parent, follow_symlinks=False)
            def identity(info):
                return info.st_dev, info.st_ino, info.st_mode, info.st_nlink, info.st_size, info.st_mtime_ns, info.st_ctime_ns
            if identity(current) != identity(before):
                raise ValueError('pause header changed during preparation')
            os.replace(temporary, leaf, src_dir_fd=parent, dst_dir_fd=parent)
        finally:
            try:
                os.unlink(temporary, dir_fd=parent)
            except FileNotFoundError:
                pass


def main():
    if len(sys.argv) != 2:
        raise ValueError('usage: apply-scheduler-trace-hooks.py /tmp/overlay')
    root = Path(sys.argv[1])
    apply(root)
    print('optional pause trace method; native layout unchanged:', root / TARGET)


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError) as error:
        print('scheduler trace hooks rejected:', error, file=sys.stderr)
        sys.exit(2)
