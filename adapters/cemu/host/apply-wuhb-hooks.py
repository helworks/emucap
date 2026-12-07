"""Preserve RomFS parent identity when resolving WUHB hash collisions."""
from pathlib import Path


def edit(path, old, new):
    """Apply the pinned source edit once, rejecting unexpected source drift."""
    text = path.read_text()
    if text.count(new) == 1:
        return
    if text.count(old) != 1:
        raise RuntimeError(f'Unexpected WUHB reader source: {path}: {old[:80]}')
    path.write_text(text.replace(old, new, 1))


def main():
    """Patch the real reader and its declaration without changing archive bytes."""
    root = Path('src/Cafe/Filesystem/WUHB')
    header = root / 'WUHBReader.h'
    source = root / 'WUHBReader.cpp'
    edit(header,
         'bool SearchHashList(uint32& entryOffset, const fs::path& targetName) const;',
         'bool SearchHashList(uint32& entryOffset, const fs::path& targetName, uint32 parent) const;')
    edit(source,
         'bool WUHBReader::SearchHashList(uint32& entryOffset, const fs::path& targetName) const',
         'bool WUHBReader::SearchHashList(uint32& entryOffset, const fs::path& targetName, uint32 parent) const')
    edit(source,
         '\t\tif (entry.name == targetName)\n',
         '\t\t// Equal names can collide across different parent directories.\n'
         '\t\tif (entry.parent == parent && entry.name == targetName)\n')
    edit(source,
         '\t\tcurrentEntryOffset = GetHashTableEntryOffset(CalcPathHash(currentEntryOffset, partString.c_str(), 0, partString.size()), lookInFileHT);',
         '\t\tconst uint32 parent = currentEntryOffset;\n'
         '\t\tcurrentEntryOffset = GetHashTableEntryOffset(CalcPathHash(parent, partString.c_str(), 0, partString.size()), lookInFileHT);')
    edit(source,
         'return SearchHashList<true>(currentEntryOffset, part);',
         'return SearchHashList<true>(currentEntryOffset, part, parent);')
    edit(source,
         'return SearchHashList<false>(currentEntryOffset, part);',
         'return SearchHashList<false>(currentEntryOffset, part, parent);')
    print('WUHB parent identity hook: ok')


if __name__ == '__main__':
    main()
