#!/usr/bin/env python3
"""Add only a nonvirtual const SPU accessor declaration in a /tmp header overlay."""
from pathlib import Path
import argparse
import subprocess

PIN = '2d103407f8715a4feff64012bd2d195878965822'


def apply(source, destination):
    source, destination = source.resolve(), destination.resolve()
    if not destination.is_relative_to(Path('/tmp')) or source == destination or source in destination.parents:
        raise SystemExit('SPU device overlay must be under /tmp and outside native source/cache')
    actual = subprocess.check_output(['git', '--no-optional-locks', '-C', str(source), 'rev-parse', 'HEAD'], text=True).strip()
    if actual != PIN:
        raise SystemExit(f'native pin mismatch: {actual}')
    relative = 'Emu/Cell/SPUThread.h'
    target = destination / relative
    text = (target if target.exists() else source / 'rpcs3' / relative).read_text()
    edits = [('#pragma once\n', '#pragma once\n#include "emucap_rpcs3_spu_device.h"\n'),
             ('\tvoid serialize_common(utils::serial& ar);',
              '\tbool emucap_capture_device(const emucap_rpcs3::spu_device::FrozenBoundary&, '
              'const emucap_rpcs3::spu_device::References&, '
              'const emucap_rpcs3::spu_device::ReservationReader&, '
              'emucap_rpcs3::spu_device::State&, std::string&) const;\n'
              '\tvoid serialize_common(utils::serial& ar);')]
    for old, new in edits:
        if text.count(old) != 1:
            raise SystemExit(f'exact SPU accessor anchor missing/ambiguous: {old!r}')
        text = text.replace(old, new)
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text(text)
    print('SPU const accessor declaration overlay', target, 'pin', actual)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('destination', type=Path)
    args = parser.parse_args()
    apply(args.source, args.destination)
