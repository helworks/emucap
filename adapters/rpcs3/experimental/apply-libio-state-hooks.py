#!/usr/bin/env python3
"""Append one pure typed observer of hidden libio_sys_config; /tmp only."""
from pathlib import Path
import argparse
import hashlib
import json
import subprocess

PIN = '2d103407f8715a4feff64012bd2d195878965822'
RELATIVE = 'Emu/Cell/Modules/sys_io_.cpp'
NATIVE_DEFINITION = '''struct libio_sys_config
{
\tshared_mutex mtx;
\ts32 init_ctr = 0;
\tu32 ppu_id = 0;
\tu32 queue_id = 0;

\t~libio_sys_config() noexcept
\t{
\t}

\tvoid save_or_load(utils::serial& ar)
\t{
\t\tar(init_ctr, ppu_id, queue_id);
\t}
};'''
BODY = r'''
// EMUCAP_LIBIO_STATE_BEGIN
#include "emucap_rpcs3_libio_state.h"
#include "emucap_rpcs3.h"
#include <shared_mutex>
namespace emucap_rpcs3::libio_state {
bool capture(const ::libio_sys_config* source,std::span<const PpuRef> ppus,
             std::span<const QueueRef> queues,const FrozenBoundary& boundary,
             State& output,std::string& error) {
  const auto* pause=emucap_rpcs3_pause_coordinator();
  if(!detail::valid_boundary(boundary,pause,error)) return false;
  if(!source) return detail::project(false,0,0,0,ppus,queues,boundary,pause,output,error);
  std::shared_lock lock(const_cast<::shared_mutex&>(source->mtx),std::try_to_lock);
  if(!lock.owns_lock()) { error="native libio configuration mutex is busy";return false; }
  return detail::project(true,source->init_ctr,source->ppu_id,source->queue_id,
                         ppus,queues,boundary,pause,output,error);
}
}
// EMUCAP_LIBIO_STATE_END
'''


def patch(text):
    newline = '\r\n' if '\r\n' in text else '\n'
    definition = NATIVE_DEFINITION.replace('\n', newline)
    body = BODY.replace('\n', newline)
    if text.count(definition) != 1:
        raise SystemExit('unsupported/missing/ambiguous libio_sys_config definition; possible opaque native callbacks or new fields')
    if text.endswith(body) and text.count(body) == 1:
        return text
    if 'EMUCAP_LIBIO_STATE_' in text:
        raise SystemExit('conflicting libio state overlay')
    return text + body


def apply(source, destination):
    source, destination = source.resolve(), destination.resolve()
    if not destination.is_relative_to(Path('/tmp')) or source == destination or source in destination.parents:
        raise SystemExit('libio overlay must be under /tmp outside native checkout')
    if subprocess.check_output(['git', '--no-optional-locks', '-C', str(source), 'rev-parse', 'HEAD'], text=True).strip() != PIN:
        raise SystemExit('native pin mismatch')
    original, target = source / 'rpcs3' / RELATIVE, destination / RELATIVE
    before = (target if target.exists() else original).read_bytes()
    after = patch(before.decode()).encode()
    target.parent.mkdir(parents=True, exist_ok=True)
    if not target.exists() or before != after:
        target.write_bytes(after)
    manifest = json.dumps(dict(pin=PIN, original=str(original), overlay=str(target),
                               original_sha256=hashlib.sha256(original.read_bytes()).hexdigest(),
                               overlay_sha256=hashlib.sha256(after).hexdigest(), layout_change=False), indent=2) + '\n'
    manifest_path = destination / 'libio-state-manifest.json'
    if not manifest_path.exists() or manifest_path.read_text() != manifest:
        manifest_path.write_text(manifest)
    print('typed libio configuration observer:', target)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('source', type=Path)
    parser.add_argument('destination', type=Path)
    args = parser.parse_args()
    apply(args.source, args.destination)
