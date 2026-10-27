#!/usr/bin/env python3
"""Layer a read-only, nonallocating FIFO accessor in a temporary native overlay."""
import argparse
from pathlib import Path
import subprocess

PIN = '2d103407f8715a4feff64012bd2d195878965822'

def overlay(source, destination):
    source, destination = source.resolve(), destination.resolve()
    if source == destination or source in destination.parents or not destination.is_relative_to(Path('/tmp')):
        raise SystemExit('PPU state overlay must be under /tmp and outside the native source tree')
    assert subprocess.check_output(['git', '--no-optional-locks', '-C', str(source), 'rev-parse', 'HEAD'], text=True).strip() == PIN
    target = destination / 'Utilities/lockless.h'
    text = (target if target.exists() else source / 'Utilities/lockless.h').read_text()
    marker = '\tconst T* emucap_peek(usz index) const noexcept'
    if marker not in text:
        anchor = '\tT& operator [](usz index)\n'
        assert text.count(anchor) == 1
        method = '''\t// Borrow only existing blocks. The caller pins/excludes every writer.
\tconst T* emucap_peek(usz index) const noexcept
\t{
\t\tconst lf_array* block = this;
\t\twhile (index >= N)
\t\t{
\t\t\tblock = block->m_next.load();
\t\t\tif (!block) return nullptr;
\t\t\tindex -= N;
\t\t}
\t\treturn &block->m_data[index];
\t}

'''
        text = text.replace(anchor, method + anchor)
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text(text)
    print('PPU state nonallocating overlay:', target)

if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('source', type=Path)
    parser.add_argument('destination', type=Path)
    args = parser.parse_args()
    overlay(args.source, args.destination)
