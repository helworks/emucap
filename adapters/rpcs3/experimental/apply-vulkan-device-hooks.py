#!/usr/bin/env python3
"""Const-only Vulkan census access in a /tmp header overlay; never patch cache."""
from pathlib import Path
import argparse
import os
import re
import subprocess

PIN = '2d103407f8715a4feff64012bd2d195878965822'
FRIEND = '\n    friend struct emucap_rpcs3::vulkan_device::NativeAccess;'
DECL = ('\nnamespace emucap_rpcs3::vulkan_device { struct NativeAccess; '
        'struct Boundary; class Census; }\n')
CLASSES = {
    'VK/VKGSRender.h': 'VKGSRender', 'RSXThread.h': 'thread',
    'RSXZCULL.h': 'ZCULL_control', 'Host/RSXDMAWriter.h': 'RSXDMAWriter',
    'Common/surface_store.h': 'surface_store', 'Common/ranged_map.hpp': 'ranged_map',
    'Common/surface_cache_dma.hpp': 'surface_cache_dma',
    'Common/texture_cache.h': 'texture_cache',
    'Common/texture_cache_utils.h': 'cached_texture_section',
    'VK/VKTextureCache.h': 'cached_texture_section',
    'VK/VKRenderTargets.h': 'render_target', 'VK/VKDMA.h': 'dma_block',
    'VK/VKQueryPool.h': 'query_pool_manager', 'VK/VKAsyncScheduler.h': 'AsyncTaskScheduler',
    'VK/vkutils/image.h': 'image_view', 'VK/vkutils/commands.h': 'command_buffer',
    'VK/VKGSRenderTypes.hpp': 'command_buffer_chain',
    'Common/TextureUtils.h': 'sampled_image_descriptor_base',
}


def apply(source, destination):
    source, destination = source.resolve(), destination.resolve()
    if not destination.is_relative_to(Path('/tmp')) or source == destination or source in destination.parents:
        raise SystemExit('Vulkan device overlay must be under /tmp and outside native source/cache')
    actual = subprocess.check_output(['git', '--no-optional-locks', '-C', str(source),
                                      'rev-parse', 'HEAD'], text=True).strip()
    if actual != PIN:
        raise SystemExit(f'native pin mismatch: {actual}')
    rsx = source / 'rpcs3/Emu/RSX'
    root = destination / 'Emu/RSX'
    # Copy headers rather than symlinking: relative includes must not re-enter
    # the unmodified physical RSX tree and define a second class body.
    headers = {p.relative_to(rsx): p.read_bytes() for p in rsx.rglob('*')
               if p.is_file() and p.suffix in ('.h', '.hpp', '.inl')}
    edits = {}
    for relative in headers:
        target = root / relative
        if not target.resolve().is_relative_to(destination):
            raise SystemExit(f'header overlay escapes through a symlink: {target}')
    for relative, cls in CLASSES.items():
        target = root / relative
        text = target.read_text() if target.exists() else headers[Path(relative)].decode()
        if FRIEND.strip() not in text:
            pattern = r'\b(?:class|struct) ' + cls + r'\b[^;{]*\{'
            found = list(re.finditer(pattern, text))
            if len(found) != 1:
                raise SystemExit(f'exact class anchor missing/ambiguous: {relative} {cls}')
            pos = found[0].end()
            text = text[:pos] + FRIEND + text[pos:]
            if text.count('#pragma once') != 1:
                raise SystemExit(f'pragma anchor missing: {relative}')
            text = text.replace('#pragma once', '#pragma once' + DECL, 1)
        if relative == 'VK/VKGSRender.h' and 'emucap_vulkan_census(' not in text:
            anchor = '\tu64 get_cycles() final;'
            if text.count(anchor) != 1:
                raise SystemExit('exact public accessor anchor missing')
            text = text.replace(anchor,
                '\tbool emucap_vulkan_census(const emucap_rpcs3::vulkan_device::Boundary&, '
                'emucap_rpcs3::vulkan_device::Census&, std::string&) const;\n' + anchor)
        edits[Path(relative)] = text.encode()
    for relative, data in headers.items():
        target = root / relative
        if not target.exists():
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(data)
    for relative, data in edits.items():
        (root / relative).write_bytes(data)
    # Follow real quoted relative includes outside RSX (for example
    # rsx_cache.h -> ../system_config.h). Preserve the native relative graph.
    pending = [rsx / relative for relative in headers]
    visited = set()
    while pending:
        original = pending.pop()
        if original in visited:
            continue
        visited.add(original)
        for name in re.findall(r'^\s*#include\s+"([^"]+)"', original.read_text(errors='replace'), re.M):
            dependency = (original.parent / name).resolve()
            if not dependency.is_file() or not dependency.is_relative_to(source):
                continue
            target = (destination / os.path.relpath(dependency, source / 'rpcs3')).resolve()
            if not target.is_relative_to(destination.parent):
                raise SystemExit(f'include escapes temporary overlay: {dependency}')
            if not target.exists():
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(dependency.read_bytes())
            pending.append(dependency)
    print('Vulkan const accessor/friends overlay', destination, 'pin', actual,
          'no data/vtable/layout changes; native cache untouched')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('destination', type=Path)
    args = parser.parse_args()
    apply(args.source, args.destination)
