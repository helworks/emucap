#!/usr/bin/env python3
"""Produce a TEMP header overlay; never patch the cached native checkout.

Adds one nonvirtual const rsx::thread method and narrow friendship for that
method's typed reads of FIFO and draw state. No data/vtable/layout changes.
"""
import argparse
from pathlib import Path
import subprocess

PIN = '2d103407f8715a4feff64012bd2d195878965822'


def overlay(source, dest):
    source, dest = source.resolve(), dest.resolve()
    if source == dest or source in dest.parents:
        raise SystemExit('overlay must be outside the native source/cache tree')
    if not dest.is_relative_to(Path('/tmp')):
        raise SystemExit('device overlay destination must be under /tmp')
    actual = subprocess.check_output(
        ['git', '--no-optional-locks', '-C', str(source), 'rev-parse', 'HEAD'], text=True).strip()
    if actual != PIN:
        raise SystemExit(f'native pin mismatch: {actual}')
    edits = {
        'Emu/RSX/RSXThread.h': (
            '#pragma once\n',
            '#pragma once\n#include "emucap_rpcs3_device.h"\n',
            '\t\tvoid save(utils::serial& ar);',
            '\t\tvoid save(utils::serial& ar);\n'
            '\t\tbool emucap_capture_device(const emucap_rpcs3::device::FrozenBoundary&, '
            'std::vector<uint32_t>&, std::string&) const;'),
        'Emu/RSX/NV47/FW/draw_call.hpp': (
            '\tclass draw_clause\n\t{',
            '\tclass draw_clause\n\t{\n\t\tfriend class thread;'),
        'Emu/RSX/RSXFIFO.h': (
            '\t\tclass FIFO_control\n\t\t{',
            '\t\tclass FIFO_control\n\t\t{\n\t\t\tfriend class ::rsx::thread;'),
        'Emu/RSX/RSXZCULL.h': (
            '#pragma once\n', '#pragma once\n#include "emucap_rpcs3_device.h"\n',
            '\t\t\tZCULL_control();',
            '\t\t\tZCULL_control();\n'
            '\t\t\tbool emucap_capture_reports(std::span<occlusion_query_info* const>, '
            'emucap_rpcs3::device::ReportProjection&, std::string&) const;'),
        'Emu/RSX/GSRender.h': (
            'class GSRender : public rsx::thread\n{',
            'class GSRender : public rsx::thread\n{\n\tfriend class rsx::thread;'),
    }
    pending = []
    # These parents use relative includes of patched children. Copy unchanged
    # so all include routes resolve to the same overlay header (pragma once).
    for relative in ['Emu/RSX/rsx_methods.h']:
        existing = dest / relative
        if not existing.exists():
            pending.append((existing, (source / 'rpcs3' / relative).read_text()))
    for relative, pairs in edits.items():
        # Preserve already-layered owner changes in a shared temporary overlay.
        existing = dest / relative
        text = (existing if existing.exists() else source / 'rpcs3' / relative).read_text()
        for old, new in zip(pairs[::2], pairs[1::2]):
            if text.count(old) != 1:
                raise SystemExit(f'expected exactly one anchor in {relative}: {old!r}')
            text = text.replace(old, new)
        pending.append((dest / relative, text))
    # Validate every anchor before emitting any file.
    for path, text in pending:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
    print('device overlay:', dest, 'pin:', actual)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('destination', type=Path)
    args = parser.parse_args()
    overlay(args.source, args.destination)
