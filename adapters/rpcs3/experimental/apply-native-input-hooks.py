#!/usr/bin/env python3
"""Private opt-in input birth overlay. Never installs/builds/promotes admission."""
from pathlib import Path
import argparse,hashlib,importlib.util,json,re,subprocess
from overlay_files import TemporaryOverlay

PIN='2d103407f8715a4feff64012bd2d195878965822'
TARGETS=tuple(map(Path,('rpcs3/Input/pad_thread.h','rpcs3/Input/mouse_gyro_handler.h',
    'rpcs3/Input/pad_thread.cpp','rpcs3/Input/mouse_gyro_handler.cpp',
    'rpcs3/main_application.cpp','rpcs3/Emu/Cell/Modules/cellPad.cpp','rpcs3/Emu/System.cpp',
    'rpcs3/Emu/Audio/audio_utils.cpp')))
MANIFEST=Path('private-input-manifest.json')
HEADERS={
    'rpcs3/Emu/Io/pad_types.h':'b4c0cb3532420028f4c332ce60ca29ed0ec0bc6cf915e65594fd7f142fc013a0',
    'rpcs3/Emu/Io/ps_move_data.h':'35c1cf844c3212733f6a125c88aa45fce7ce0ce105fb29b6eecd6e30518b84f0',
    'rpcs3/Input/pad_thread.h':'4c1e6731c0b6306bcf819a20aa5a5bd3b6f382d40f58d333dda2f0a5422e1ba5',
    'rpcs3/Input/mouse_gyro_handler.h':'12b6537e4e50ba02e997a379df9fc0b331090ea8ec17cfaa2817b7808c1fc008',
    'rpcs3/Emu/Cell/Modules/cellPad.h':'11d3000baaaa15b2b8c7d0d1c80e68ab898b0756c6d973ed820bf5104b6674ad',
    'rpcs3/Emu/Io/pad_config_types.h':'16b9e49b0cd87c3876e8a80d051c56a8598fe4319d5fbdec00f0fe4d01954e14',
}
NAMESPACE='emucap_rpcs3::native_input_profile::'

def change(text,old,new,tag):
    marker='// EMUCAP_PRIVATE_INPUT:'+tag
    if new in text:
        if text.count(new)!=1:raise SystemExit('duplicate private input patch '+tag)
        return text
    if marker in text or text.count(old)!=1:raise SystemExit('unknown/conflicting private input seam '+tag)
    return text.replace(old,new,1)

def insert(text,seam,code,tag):
    return change(text,seam,seam+'\t// EMUCAP_PRIVATE_INPUT:'+tag+'\n'+code,tag)

def guard(text,seam,tag):
    return insert(text,seam,'\t'+NAMESPACE+'reject_external_v1("'+tag+'");\n',tag)

def transform(relative,text,original):
    name=str(relative)
    if relative.suffix=='.h':
        kind='pad_thread' if relative.name=='pad_thread.h' else 'mouse_gyro_handler'
        prepared=original.replace('#pragma once','#pragma once\n#include "native_input_profile.h"',1)
        seam='class '+kind+'\n{\n'
        if prepared.count(seam)!=1:raise SystemExit('unknown Native class declaration')
        prepared=prepared.replace(seam,seam+'\tfriend struct '+NAMESPACE+'Reader;\n',1)
        if kind=='pad_thread':
            for signature,tag in [
                ('\tstatic inline void set_enabled(bool enabled)\n\t{\n','set_enabled'),
                ('\tstatic inline void reset(std::string_view title_id)\n\t{\n','reset'),
                ('\tstatic inline void SetIntercepted(bool intercepted)\n\t{\n','intercept-wrapper')]:
                prepared=guard(prepared,signature,tag)
        # Exact field layout/source prefix. Preserve independent EOF helpers.
        if text.startswith(prepared):return text
        if not text.startswith(original):raise SystemExit('unknown Native header fields/layout '+name)
        return prepared+text[len(original):]
    text=change(text,'#include "stdafx.h"\n',
        '#include "stdafx.h"\n#include "native_input_profile.h" // EMUCAP_PRIVATE_INPUT:include\n','include')
    if relative.name=='pad_thread.cpp':
        text=insert(text,'pad_thread::pad_thread(void* curthread, void* curwindow, std::string_view title_id) : m_curthread(curthread), m_curwindow(curwindow)\n{\n',
            '\t'+NAMESPACE+'claim_birth_v1(this, curthread, curwindow);\n','birth')
        text=insert(text,'pad_thread::~pad_thread()\n{\n','\t'+NAMESPACE+'retire_v1(this);\n','retire')
        text=insert(text,'void pad_thread::operator()()\n{\n',
            '\tif ('+NAMESPACE+'run_private_v1(*this)) return;\n','run')
        for signature,tag in [
            ('void pad_thread::Init()','Init'),
            ('void pad_thread::SetRumble(u32 pad, u8 large_motor, u8 small_motor)','rumble'),
            ('void pad_thread::SetIntercepted(bool intercepted)','intercept'),
            ('void pad_thread::InitLddPad(u32 handle, const u32* port_status)','ldd-init'),
            ('s32 pad_thread::AddLddPad()','ldd-add'),
            ('void pad_thread::UnregisterLddPad(u32 handle)','ldd-remove'),
            ('std::shared_ptr<PadHandlerBase> pad_thread::GetHandler(pad_handler type)','handler-creation'),
            ('void pad_thread::InitPadConfig(cfg_pad& cfg, pad_handler type, std::shared_ptr<PadHandlerBase>& handler)','config-init'),
            ('void pad_thread::open_home_menu()','home-menu')]:
            text=guard(text,signature+'\n{\n',tag)
    elif relative.name=='mouse_gyro_handler.cpp':
        for signature,tag in [
            ('void mouse_gyro_handler::clear()','gyro-clear'),
            ('bool mouse_gyro_handler::toggle_enabled()','gyro-toggle'),
            ('void mouse_gyro_handler::set_enabled(bool enabled)','gyro-enable'),
            ('void mouse_gyro_handler::apply_gyro(const std::shared_ptr<Pad>& pad)','gyro-apply')]:
            text=guard(text,signature+'\n{\n',tag)
        # Preserve Native's genuine no-effect disabled path. Any enabled
        # dispatch still rejects before event decoding or the first store.
        disabled='void mouse_gyro_handler::handle_event(QEvent* ev, const QWindow& win)\n{\n\tif (!m_enabled)\n\t\treturn;\n'
        text=insert(text,disabled,'\t'+NAMESPACE+'reject_external_v1("gyro-event");\n','gyro-event')
    elif relative.name=='main_application.cpp':
        text=insert(text,'\tg_emu_callbacks.init_pad_handler = [this](std::string_view title_id)\n\t{\n',
            '\t\t'+NAMESPACE+'CreatorV1 emucap_input_creator;\n','creator')
        old='>>(get_thread(), m_game_window, title_id));'
        new='>>('+NAMESPACE+'requested() ? nullptr : get_thread(), '+NAMESPACE+'requested() ? nullptr : m_game_window, title_id)); // EMUCAP_PRIVATE_INPUT:qt-args'
        text=change(text,old,new,'qt-args')
        if '// EMUCAP_PRIVATE_INPUT:join' not in text:
            calls=list(re.finditer(r'^\t\tensure\([^\n]*init<named_thread<pad_thread>>[^\n]*\);[^\n]*$',text,re.M))
            if len(calls)!=1:raise SystemExit('unknown actual Pad creator call')
            call=calls[0].group()
            replacement=call.replace('\t\tensure(','\t\tauto* emucap_input_actual = ensure(',1)
            replacement+='\n\t\t'+NAMESPACE+'finish_birth_v1(*emucap_input_actual); // EMUCAP_PRIVATE_INPUT:join'
            text=text[:calls[0].start()]+replacement+text[calls[0].end():]
        for callback,tag in (('update_emu_settings','settings-update'),('save_emu_settings','settings-save')):
            text=insert(text,'\tg_emu_callbacks.'+callback+' = [this]()\n\t{\n',
                '\t\t'+NAMESPACE+'reject_external_v1("'+tag+'");\n',tag)
        text=insert(text,'\tg_emu_callbacks.init_kb_handler = [this]()\n\t{\n',
            '\t\tif ('+NAMESPACE+'requested() && g_cfg.io.keyboard.get() != keyboard_handler::null)\n'
            '\t\t\t'+NAMESPACE+'reject_external_v1("physical keyboard creator");\n','keyboard-creator')
        text=insert(text,'\tg_emu_callbacks.init_mouse_handler = [this]()\n\t{\n',
            '\t\tif ('+NAMESPACE+'requested() && (g_cfg.io.mouse.get() != mouse_handler::null || g_cfg.io.move.get() != move_handler::null))\n'
            '\t\t\t'+NAMESPACE+'reject_external_v1("physical mouse/Move creator");\n','mouse-creator')
    elif relative.name=='cellPad.cpp':
        for signature,condition,tag in [
            ('error_code cellPadSetSensorMode(u32 port_no, u32 mode)','mode','sensor-mode'),
            ('error_code cellPadSetPortSetting(u32 port_no, u32 port_setting)',
             'port_setting & CELL_PAD_SETTING_SENSOR_ON','sensor-setting')]:
            text=insert(text,signature+'\n{\n','\tif ('+NAMESPACE+'requested() && ('+condition+')) return CELL_PAD_ERROR_UNSUPPORTED_GAMEPAD;\n',tag)
    elif relative.name=='System.cpp':
        # Compose the real static seal in memory when this recipe is exercised
        # alone. All targets still pass preflight before the single commit.
        spec=importlib.util.spec_from_file_location('private_static_seams',Path(__file__).with_name('apply-static-profile-hooks.py'))
        static=importlib.util.module_from_spec(spec);spec.loader.exec_module(static)
        if static.INCLUDE not in text:
            anchor='#include "native_input_profile.h" // EMUCAP_PRIVATE_INPUT:include\n'
            text=text.replace(anchor,anchor+static.INCLUDE,1)
        for old,new in ((static.OLD,static.NEW),(static.RESTORE,static.RESTORE_NEW),(static.DIRECTORY,static.DIRECTORY_NEW)):
            if new not in text:
                if text.count(old)!=1:raise SystemExit('unknown static/input System seam')
                text=text.replace(old,new,1)
        select='''            if (emucap_rpcs3::native_input_profile::requested()) {
                std::string error;
                if (m_config_mode != cfg_mode::config_override ||
                    !emucap_rpcs3::native_input_profile::select_before_backup_v1(error)) {
                    sys_log.error("Private input rejects boot before birth: %s", error);
                    return game_boot_result::currently_restricted;
                }
            } // EMUCAP_PRIVATE_INPUT:select
'''
        text=change(text,static.OLD,select+static.OLD,'select')
        end='            } // EMUCAP_STATIC_PROFILE_SEAL\n'
        confirm='''            if (emucap_rpcs3::native_input_profile::requested()) {
                std::string error;
                if (!emucap_rpcs3::native_input_profile::confirm_static_seal_v1(error)) {
                    sys_log.error("Private input rejects static seal before birth: %s", error);
                    return game_boot_result::currently_restricted;
                }
            } // EMUCAP_PRIVATE_INPUT:confirmed
'''
        text=change(text,end,end+confirm,'confirmed')
        text=insert(text,'void Emulator::SaveSettings(std::string_view settings, const std::string& title_id)\n{\n',
            '\t'+NAMESPACE+'ConfigWriterV1 emucap_input_config_writer;\n','save-settings')
    elif relative.name=='audio_utils.cpp':
        for name,signature in (('volume','\tvoid change_volume(s32 delta)\n\t{\n'),
                               ('mute','\tvoid toggle_mute()\n\t{\n')):
            text=insert(text,signature,'\t\t'+NAMESPACE+'reject_external_v1("audio-'+name+'");\n','audio-'+name)
    return text

def apply(source,destination):
    source=Path(source).resolve()
    destination=Path(destination).absolute()
    for cursor in (destination,*destination.parents):
        if cursor==Path('/tmp'):break
        if cursor.is_symlink():raise SystemExit('overlay root/ancestor symlink is forbidden')
    overlay=TemporaryOverlay(destination,source)
    overlay.preflight((*TARGETS,MANIFEST))
    pin=subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()
    if pin!=PIN:raise SystemExit('private input Native pin mismatch')
    for name,expected in HEADERS.items():
        if hashlib.sha256((source/name).read_bytes()).hexdigest()!=expected:
            raise SystemExit('unknown Native typed source '+name)
    prepared={};inputs={}
    for relative in TARGETS:
        original=(source/relative).read_text()
        text=overlay.read_optional(relative)
        if text is None:text=original
        prepared[relative]=transform(relative,text,original)
        inputs[str(relative)]=hashlib.sha256(original.encode()).hexdigest()
    manifest={'schema':1,'pin':PIN,'profile':'private-digital-v1','admission_supported':False,
        'complete_writer_coverage':False,'native_build_or_run':False,'source_sha256':inputs,
        'unsupported_dependencies':['sys_io dequeued continuation and Guest10000us ledger',
            'MCP producer bookkeeping/owner transaction','pending opaque tasks/retained lifetimes']}
    prepared[MANIFEST]=json.dumps(manifest,sort_keys=True,indent=2)+'\n'
    overlay.commit(prepared)
    print('Private input /tmp birth overlay; admission/complete writer coverage FALSE')

if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('source',type=Path);parser.add_argument('destination',type=Path)
    args=parser.parse_args();apply(args.source,args.destination)
