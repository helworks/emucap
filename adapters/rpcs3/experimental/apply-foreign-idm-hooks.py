#!/usr/bin/env python3
"""Emit isolated, layout-preserving typed-IDM registrars and a compile manifest.

No native source/cache mutation: output is restricted to /tmp overlays. Each
registrar is appended to the actual defining TU, where hidden types are complete.
Compile manifest units with their ORIGINAL flags, -I overlay, -I host and
-I original_source.parent. Link the helper once, replacing those original TUs.
"""
from pathlib import Path
import argparse
import hashlib
import json
import subprocess

PIN = '2d103407f8715a4feff64012bd2d195878965822'
GROUPS = {
    'Emu/Cell/Modules/cellJpgDec.cpp': ['CellJpgDecSubHandle'],
    'Emu/Cell/Modules/sys_heap.cpp': ['HeapInfo'],
    'Emu/Cell/Modules/cellVpost.cpp': ['VpostInstance'],
    'Emu/NP/clans_client.cpp': ['clan::clan_request_ctx'],
    'Emu/NP/np_contexts.cpp': ['commerce2_ctx', 'lookup_title_ctx', 'lookup_transaction_ctx',
        'match2_ctx', 'matching_ctx', 'score_ctx', 'score_transaction_ctx', 'signaling_ctx',
        'tus_ctx', 'tus_transaction_ctx'],
    'Emu/Cell/lv2/sys_config.cpp': ['lv2_config_handle', 'lv2_config_service', 'lv2_config_service_listener'],
    'Emu/Cell/lv2/sys_fs.cpp': ['lv2_fs_object'],
    'Emu/Cell/lv2/sys_io.cpp': ['lv2_io_buf'],
    'Emu/Cell/lv2/sys_net/lv2_socket.cpp': ['lv2_socket'],
    'Emu/Cell/lv2/sys_spu.cpp': ['lv2_spu_group'],
    'Emu/Cell/lv2/sys_storage.cpp': ['lv2_storage'],
    'Emu/Cell/Modules/sys_mempool.cpp': ['memory_pool_t'],
    'rpcs3qt/memory_viewer_panel.cpp': ['memory_viewer_handle'],
    'Emu/Cell/Modules/cellDmuxPamf.cpp': ['named_thread<dmux_pamf_spu_context>'],
    'Emu/Cell/Modules/cellSearch.cpp': ['search_object_t'],
    'Emu/Cell/Modules/sceNpSns.cpp': ['sns_fb_handle_t'],
    'Emu/Cell/lv2/sys_vm.cpp': ['sys_vm_t'],
    'Emu/Cell/Modules/sceNpTrophy.cpp': ['trophy_context_t', 'trophy_handle_t'],
    'Emu/Cell/Modules/cellVdec.cpp': ['vdec_context'],
}
ACCESSOR = '''
		// EMUCAP foreign IDM: accessor ONLY; existing descriptor/layout unchanged.
		template <typename T>
		static auto emucap_idm_descriptor(bool explicit_init = false) noexcept
		{
			const typeinfo* normal = std::addressof(stx::type_counter<typeinfo>::template type<std::decay_t<T>>);
			return explicit_init ? std::addressof(stx::typedata<typeinfo, std::decay_t<T>>()) : normal;
		}
'''


def registrar(types):
    body = '\n// EMUCAP foreign IDM typed EOF registration; no service/lifecycle calls.\n'
    body += '#include "Emu/IdManager.h"\n#include "emucap_rpcs3_foreign_idm.h"\nnamespace {\n'
    for index, native in enumerate(types):
        body += f'''[[maybe_unused]] const bool emucap_foreign_idm_{index} = [] {{
  emucap_rpcs3::foreign_idm::register_provider(+[]() -> std::array<emucap_rpcs3::foreign_idm::Binding, 2> {{
    using Map = id_manager::id_map<{native}>;
    const auto* normal = g_fxo->emucap_idm_descriptor<Map>(false);
    const auto* dynamic = g_fxo->emucap_idm_descriptor<Map>(true);
    const auto name = g_fxo->get_name<Map>();
    return {{emucap_rpcs3::foreign_idm::binding<Map>(name, normal, normal->destroy),
            emucap_rpcs3::foreign_idm::binding<Map>(name, dynamic, dynamic->destroy)}};
  }});
  return true;
}}();
'''
    return body + '}\n'


def apply(source, destination):
    source, destination = source.resolve(), destination.resolve()
    if not destination.is_relative_to(Path('/tmp')) or source == destination or source in destination.parents:
        raise SystemExit('foreign IDM overlay must be under /tmp and outside native source/cache')
    actual = subprocess.check_output(['git', '--no-optional-locks', '-C', str(source), 'rev-parse', 'HEAD'], text=True).strip()
    if actual != PIN:
        raise SystemExit(f'native pin mismatch: {actual}')
    header = source / 'rpcs3/util/fixed_typemap.hpp'
    baseline = header.read_text()
    anchor = '\t\t// Obtain object pointer (may be uninitialized memory)\n'
    if baseline.count(anchor) != 1:
        raise SystemExit('native descriptor accessor anchor missing/ambiguous')
    patched = baseline.replace(anchor, ACCESSOR + '\n' + anchor)
    # Executable invariant: removing the method restores the ENTIRE original.
    assert patched.replace(ACCESSOR + '\n', '', 1) == baseline
    target = destination / 'util/fixed_typemap.hpp'
    target.parent.mkdir(parents=True, exist_ok=True)
    if target.exists() and target.read_text() != patched:
        raise SystemExit('conflicting existing fixed_typemap overlay; merge explicitly')
    target.write_text(patched)
    # Quoted include resolution inside the original stdafx would bypass -I.
    # Copy it unchanged into overlay so it picks the overlay's util/ header.
    stdafx = source / 'rpcs3/stdafx.h'
    (destination / 'stdafx.h').write_bytes(stdafx.read_bytes())
    units = []
    for relative, types in GROUPS.items():
        original = source / 'rpcs3' / relative
        text = original.read_text()
        target = destination / relative
        output = text + registrar(types)
        target.parent.mkdir(parents=True, exist_ok=True)
        if target.exists() and target.read_text() != output:
            raise SystemExit(f'conflicting existing TU overlay: {relative}')
        target.write_text(output)
        units.append(dict(original=str(original), overlay=str(target),
            include_original_parent=str(original.parent), types=types,
            original_sha256=hashlib.sha256(original.read_bytes()).hexdigest(),
            overlay_sha256=hashlib.sha256(output.encode()).hexdigest()))
    manifest = dict(pin=actual, type_count=sum(map(len, GROUPS.values())), units=units,
        native_header_sha256=hashlib.sha256(header.read_bytes()).hexdigest(),
        layout_change=False, accessor_only=True)
    assert manifest['type_count'] == 31
    (destination / 'foreign-idm-manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    print(f'foreign IDM overlay: {manifest["type_count"]} typed registrars / {len(units)} defining TUs; layout unchanged; pin {actual}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('destination', type=Path)
    args = parser.parse_args()
    apply(args.source, args.destination)
