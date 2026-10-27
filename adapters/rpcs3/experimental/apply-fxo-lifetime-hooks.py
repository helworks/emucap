#!/usr/bin/env python3
"""Versioned FXO callsite enrollment in a private whole-Native /tmp tree.

Mutator implementations remain unchanged. A NEW outer frame retains enrollment
even when the linker uses an old Native template body. Header emitters and
aliases still require explicit coverage before any complete-lifetime claim.
"""
from pathlib import Path
import argparse
import hashlib
import json
import re
import subprocess
from overlay_files import TemporaryOverlay

PIN = '2d103407f8715a4feff64012bd2d195878965822'
CALL = re.compile(r'\bg_fxo\s*->\s*(init|need|reset|clear|save)\b')
# Consume preprocessing-number tokens BEFORE character literals. In Native
# 10'000/0xffff'ffff are numbers: treating their apostrophes as quotes can hide
# whole functions and actual lifecycle calls until the next apostrophe.
NONCODE = re.compile(r'''(?P<number>\b[0-9][A-Za-z0-9_'.]*(?:[eEpP][+-][A-Za-z0-9_'.]+)?)|//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*' ''', re.S | re.X)
MARKER = '// EMUCAP_FXO_LIFETIME_CALLS_V1'


def code_only(text):
    return NONCODE.sub(lambda m: m[0] if m.lastgroup == 'number' else
                       ''.join('\n' if c == '\n' else ' ' for c in m[0]), text)


def inventory(source):
    names = subprocess.check_output(['git', '-C', str(source), 'ls-tree', '-r', '--name-only', PIN], text=True)
    rows = []
    for name in names.splitlines():
        if not name.endswith(('.cpp', '.h', '.hpp', '.inl')) or not name.startswith(('rpcs3/', 'Utilities/')):
            continue
        path = source / name
        if not path.is_file():
            continue
        text = path.read_text(errors='replace')
        sites = list(CALL.finditer(code_only(text)))
        if sites:
            rows.append({'path': name, 'sites': [{'method': m[1], 'line': text.count('\n', 0, m.start()) + 1} for m in sites]})
    return rows


def apply(source, root):
    source = Path(source).resolve()
    if subprocess.check_output(['git', '-C', str(source), 'rev-parse', 'HEAD'], text=True).strip() != PIN:
        raise SystemExit('Native FXO lifetime pin mismatch')
    fs = TemporaryOverlay(root, source)
    rows = inventory(source)
    typemap = Path('rpcs3/util/fixed_typemap.hpp')
    paths = [Path(r['path']) for r in rows] + [typemap, Path('fxo-lifetime-manifest.json')]
    fs.preflight(paths)
    prepared = {}
    units = []
    for row in rows:
        path = Path(row['path'])
        text = fs.read_optional(path)
        if text is None:
            text = (source / path).read_text()
        if MARKER not in text:
            sites = list(CALL.finditer(code_only(text)))
            if len(sites) != len(row['sites']):
                raise SystemExit('composed FXO callsite count changed: ' + str(path))
            for match in reversed(sites):
                text = text[:match.start()] + 'emucap_rpcs3::native_fxo_lifetime::access_v1(g_fxo).' + text[match.start(1):]
            include = '#include "native_fxo_lifetime.h"\n' + MARKER + '\n'
            if path.suffix == '.cpp':
                anchor = '#include "stdafx.h"\n'
                if text.count(anchor) == 1:
                    text = text.replace(anchor, anchor + include, 1)
                else:
                    # Utilities roots do not necessarily use the emulator PCH.
                    # Keep them enrolled and preserve every original byte.
                    first = re.search(r'^[ \t]*#[ \t]*include\b[^\n]*(?:\n|$)', text, re.M)
                    if not first:
                        raise SystemExit('missing include seam: ' + str(path))
                    text = text[:first.start()] + include + text[first.start():]
            else:
                anchor = '#pragma once\n'
                if text.count(anchor) != 1:
                    raise SystemExit('missing unique pragma seam: ' + str(path))
                text = text.replace(anchor, anchor + include, 1)
            if path == Path('rpcs3/Emu/System.cpp'):
                for signature, call in [
                    ('void Emulator::Init()\n{\n', 'reopen_for_init'),
                    ('void Emulator::Kill(bool allow_autoexit, bool savestate, savestate_stage* save_stage)\n{\n', 'revoke_before_teardown'),
                    ('void Emulator::CleanUp()\n{\n', 'revoke_before_teardown'),
                ]:
                    if text.count(signature) != 1:
                        raise SystemExit('missing unique lifecycle seam: ' + signature)
                    text = text.replace(signature, signature + '\temucap_rpcs3::native_fxo_lifetime::' + call + '();\n', 1)
        prepared[path] = text
        units.append({'path': str(path), 'source_sha256': hashlib.sha256((source/path).read_bytes()).hexdigest(),
                      'overlay_sha256': hashlib.sha256(text.encode()).hexdigest(), 'sites': row['sites'],
                      'kind': 'translation_unit' if path.suffix == '.cpp' else 'header_emitter_coverage_required'})
    text = fs.read_optional(typemap)
    if text is None:
        raise SystemExit('missing composed Native typemap header')
    if 'emucap_created_nonempty()' not in text:
        anchor = '\t\tbool is_init() const noexcept\n\t\t{\n\t\t\treturn m_info != nullptr;\n\t\t}\n'
        if text.count(anchor) != 1:
            raise SystemExit('missing unique typemap nonempty accessor seam')
        text = text.replace(anchor, anchor + '''
        // Read only under the actual retained lifecycle reader.
        bool emucap_created_nonempty() const noexcept
        {
            return m_info && m_order && m_info[-1] && m_order[-1];
        }
''', 1)
    prepared[typemap] = text
    manifest = {'pin': PIN, 'wrapper': 'native_fxo_lifetime::access_v1',
        'units': units, 'direct_site_count': sum(len(r['sites']) for r in rows),
        'native_mutator_bodies_changed': False, 'native_layout_changed': False,
        'complete_hook_coverage': False,
        'remaining_contract': 'header emitters, aliases and callback/constructor outer scopes require verification'}
    prepared[Path('fxo-lifetime-manifest.json')] = json.dumps(manifest, indent=2) + '\n'
    fs.commit(prepared)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('source', type=Path)
    parser.add_argument('root', type=Path)
    args = parser.parse_args()
    apply(args.source, args.root)
