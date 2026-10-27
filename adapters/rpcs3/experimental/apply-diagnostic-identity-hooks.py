#!/usr/bin/env python3
"""Exact compile-time local-type exposure, /tmp only; no native layout edits.

Apply after foreign-IDM hooks, which supply the existing method-only descriptor
accessor. EOF initializers register function pointers without reading descriptors.
"""
from pathlib import Path
import argparse
import hashlib
import json
import subprocess

PIN = '2d103407f8715a4feff64012bd2d195878965822'
SPECS = (
    ('Emu/Cell/Modules/cellNetCtl.cpp', 'netctl', 'cellNetCtl.logged_t',
     '\t\tstruct logged_t\n\t\t{\n\t\t\tstd::array<atomic_t<bool>, 256> logged_code{};\n\t\t};'),
    ('Emu/RSX/NV47/HW/nv4097.cpp', 'nv4097', 'nv4097.logged_t',
     '\t\t\t\tstruct logged_t\n\t\t\t\t{\n\t\t\t\t\tatomic_t<u8> logged_cause[256]{};\n\t\t\t\t};'),
)


def registration(tag, family):
    return f'''
// EMUCAP_DIAGNOSTIC_IDENTITY_{tag}_BEGIN
#include "Emu/IdManager.h"
namespace {{
using emucap_diagnostic_{tag}_native = typename decltype(expose_type(
    emucap_rpcs3::diagnostic_identity::{tag}::Tag{{}}))::type;
[[maybe_unused]] const bool emucap_diagnostic_{tag}_registered = [] {{
  emucap_rpcs3::diagnostic_identity::register_provider(+[]() -> std::array<emucap_rpcs3::diagnostic_identity::Binding,2> {{
    using Native=emucap_diagnostic_{tag}_native;
    using Binding=emucap_rpcs3::diagnostic_identity::Binding;
    const auto* normal=g_fxo->emucap_idm_descriptor<Native>(false);
    const auto* dynamic=g_fxo->emucap_idm_descriptor<Native>(true);
    const auto name=g_fxo->get_name<Native>();
    return {{Binding{{"{family}",name,normal,normal->destroy,sizeof(Native),alignof(Native)}},
             Binding{{"{family}",name,dynamic,dynamic->destroy,sizeof(Native),alignof(Native)}}}};
  }});
  return true;
}}();
}}
// EMUCAP_DIAGNOSTIC_IDENTITY_{tag}_END
'''


def patch(text, tag, family, definition):
    newline = '\r\n' if '\r\n' in text else '\n'
    native = definition.replace('\n', newline)
    include = '#include "emucap_rpcs3_diagnostic_identity.h"' + newline
    expose = (newline + '\t\t' +
              f'static_assert(sizeof(emucap_rpcs3::diagnostic_identity::{tag}::Expose<logged_t>) > 0);')
    suffix = registration(tag, family).replace('\n', newline)
    if suffix in text:
        if text.count(native+expose) != 1 or text.count(include) != 1:
            raise SystemExit('conflicting diagnostic exposure overlay')
        return text
    if 'EMUCAP_DIAGNOSTIC_IDENTITY_' in text or text.count(native) != 1 or text.count('#include "stdafx.h"'+newline) != 1:
        raise SystemExit('missing/ambiguous exact diagnostic source anchor')
    original = text
    text = text.replace('#include "stdafx.h"'+newline, '#include "stdafx.h"'+newline+include, 1)
    text = text.replace(native, native+expose, 1) + suffix
    # Entire original TU, local declaration, scope, and any prior EOF content
    # are byte-for-byte recoverable by removing only our three insertions.
    if text.removesuffix(suffix).replace(include, '', 1).replace(expose, '', 1) != original:
        raise SystemExit('native diagnostic source preservation failed')
    return text


def apply(source, destination):
    source, destination = source.resolve(), destination.resolve()
    if not destination.is_relative_to(Path('/tmp')) or source == destination or source in destination.parents:
        raise SystemExit('diagnostic identity overlay must be under /tmp outside native checkout')
    if subprocess.check_output(['git', '--no-optional-locks', '-C', str(source), 'rev-parse', 'HEAD'], text=True).strip() != PIN:
        raise SystemExit('native pin mismatch')
    accessor = destination / 'util/fixed_typemap.hpp'
    if not accessor.exists() or 'emucap_idm_descriptor' not in accessor.read_text():
        raise SystemExit('apply foreign-IDM method-only descriptor overlay first')
    units = []
    for relative, tag, family, definition in SPECS:
        original, target = source / 'rpcs3' / relative, destination / relative
        before = (target if target.exists() else original).read_bytes()
        after = patch(before.decode(), tag, family, definition).encode()
        target.parent.mkdir(parents=True, exist_ok=True)
        if before != after or not target.exists():
            target.write_bytes(after)
        units.append(dict(original=str(original), overlay=str(target), family=family,
                          original_sha256=hashlib.sha256(original.read_bytes()).hexdigest(),
                          overlay_sha256=hashlib.sha256(after).hexdigest()))
    (destination / 'diagnostic-identity-manifest.json').write_text(json.dumps(dict(pin=PIN, units=units, layout_change=False), indent=2)+'\n')
    print('exact diagnostic local-type overlay: two distinct families; no layout/scope changes')


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('source', type=Path)
    parser.add_argument('destination', type=Path)
    args = parser.parse_args()
    apply(args.source, args.destination)
