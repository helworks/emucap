#!/usr/bin/env python3
"""Pure content_permission EOF reader and method/friend-only /tmp overlays."""
from pathlib import Path
import argparse,hashlib,subprocess
from overlay_files import TemporaryOverlay
PIN='2d103407f8715a4feff64012bd2d195878965822'
NS='emucap_rpcs3::content_permission'
HEADERS={'Loader/PSF.h':'\tclass entry final\n\t{','util/init_mutex.hpp':'\tclass init_mutex\n\t{'}
FILES=(*HEADERS,'Emu/Cell/Modules/cellGame.cpp')
FORWARD='\nnamespace emucap_rpcs3::content_permission {struct NativeAccess;} // EMUCAP content permission forward\n'
FRIEND='\n\t\tfriend struct emucap_rpcs3::content_permission::NativeAccess; // EMUCAP content permission friend'
MARKER='// EMUCAP content permission exact EOF reader'
def registrar():
    return '''
// EMUCAP content permission exact EOF reader
#include "emucap_rpcs3_content_permission.h"
namespace {
bool emucap_content_permission_read(emucap_rpcs3::content_permission::View& output,std::string& error) {
  using namespace emucap_rpcs3::content_permission;
  View view;
  if(!g_fxo->is_init())view.presence=Presence::fxo_uninitialized;
  else if(const auto* native=g_fxo->try_get<::content_permission>()) {
    view.presence=Presence::present;view.init=NativeAccess::mutex(native->init);
    if(view.init!=InitPhase::uninitialized&&view.init!=InitPhase::initialized){error="content permission native mutex has active init/reset/access users";return false;}
    view.dir=native->dir;view.temp=native->temp;
    view.can_create=native->can_create.load();view.exists=native->exists.load();view.mode=static_cast<u32>(native->mode.load());
    view.sfo.reserve(native->sfo.size());
    for(const auto& [key,entry]:native->sfo)view.sfo.emplace_back(NativeAccess::entry(key,entry));
  } else view.presence=Presence::absent;
  output=std::move(view);error.clear();return true;
}
[[maybe_unused]] const bool emucap_content_permission_registered=[] {
  emucap_rpcs3::content_permission::register_reader(emucap_content_permission_read);return true;
}();
}
'''
def unpatch_header(text):
    if text.count(FORWARD)!=1 or text.count(FRIEND)!=1:raise SystemExit('partial/conflicting content header overlay')
    return text.replace(FORWARD,'',1).replace(FRIEND,'',1)
def unpatch_tu(text):
    suffix=registrar()
    if text.count(MARKER)!=1 or not text.endswith(suffix):raise SystemExit('partial/conflicting content EOF overlay')
    return text[:-len(suffix)]
def apply(source,destination):
    source=source.resolve();overlay=TemporaryOverlay(destination,source)
    # All three inputs/outputs must be private, disjoint and no-follow BEFORE
    # preparation; commit repeats the complete preflight before anchored writes.
    overlay.preflight(FILES)
    if subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()!=PIN:
        raise SystemExit('native pin mismatch')
    prepared={}
    for relative in FILES:
        before=overlay.read_optional(relative)
        if before is None:before=(source/'rpcs3'/relative).read_text()
        if relative in HEADERS:
            if FORWARD in before or FRIEND in before:unpatch_header(before);after=before
            else:
                anchor=HEADERS[relative]
                if before.count(anchor)!=1 or before.count('#pragma once')!=1:raise SystemExit('native header anchor drift: '+relative)
                after=before.replace('#pragma once','#pragma once'+FORWARD,1).replace(anchor,anchor+FRIEND,1)
                if unpatch_header(after)!=before:raise SystemExit('prior header bytes changed')
        elif MARKER in before:unpatch_tu(before);after=before
        else:
            if before.count('struct content_permission final\n{')!=1:raise SystemExit('native content type anchor drift')
            after=before+registrar()
            if unpatch_tu(after)!=before:raise SystemExit('prior TU bytes changed')
        prepared[relative]=after
    overlay.commit(prepared)
    print('content permission exact EOF + two friend-only headers; TemporaryOverlay ALL3 preflight/no-follow atomic dirfd writes; disjoint /tmp roots',flush=True)
def function(text,signature):
    start=text.index(signature);i=text.index('{',start)+1;depth=1
    while depth:depth+=(text[i]=='{')-(text[i]=='}');i+=1
    return text[start:i]
def test_unit(source,here):
    native=(source/'rpcs3/Emu/Cell/Modules/cellGame.cpp').read_text()
    start=native.index('struct content_permission final\n{');i=native.index('{',start)+1;depth=1
    while depth:depth+=(native[i]=='{')-(native[i]=='}');i+=1
    context=native[start:i+1]
    psf=(source/'rpcs3/Loader/PSF.cpp').read_text()
    signatures=('entry::entry(format type, u32 max_size, std::string_view value, bool allow_truncate) noexcept',
        'entry::entry(u32 value) noexcept','const std::string& entry::as_string() const','u32 entry::as_integer() const',
        'entry& entry::operator =(std::string_view value)','entry& entry::operator =(u32 value)')
    methods='\n'.join(function(psf,s) for s in signatures)
    print('exact content_permission declaration SHA256',hashlib.sha256(context.encode()).hexdigest(),flush=True)
    print('exact PSF constructors/accessors/assignments SHA256',hashlib.sha256(methods.encode()).hexdigest(),flush=True)
    return '''#include "stdafx.h"
#include "Emu/IdManager.h"
#include "Loader/PSF.h"
#include "util/init_mutex.hpp"
#include "emucap_rpcs3_content_permission.h"
LOG_CHANNEL(cellGame);
'''+context+'\nnamespace psf {\n'+methods+'\n}\n'+registrar()+'\n#include "'+str(here/'content_permission_test.cpp')+'"\n'
if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('source',type=Path);parser.add_argument('destination',type=Path)
    args=parser.parse_args();apply(args.source,args.destination)
