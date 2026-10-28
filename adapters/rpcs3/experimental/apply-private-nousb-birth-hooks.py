#!/usr/bin/env python3
"""External NoUSB BIRTH ONLY overlay; Guest guards are composed separately."""
from pathlib import Path
import argparse,hashlib,importlib.util,json,re,subprocess
from overlay_files import TemporaryOverlay
HERE=Path(__file__).resolve().parent
spec=importlib.util.spec_from_file_location('nousb_input_birth',HERE/'apply-native-input-hooks.py')
base=importlib.util.module_from_spec(spec);spec.loader.exec_module(base)
USB=Path('rpcs3/Emu/Cell/lv2/sys_usbd.cpp')
SYSTEM=Path('rpcs3/Emu/System.cpp')
MANIFEST=Path('private-nousb-birth-manifest.json')
TARGETS=(*base.TARGETS,USB)
PREFIX='emucap_rpcs3::private_nousb::'
SOURCE_CLASS=None
def sha(raw):return hashlib.sha256(raw).hexdigest()
def change(text,old,new,tag):
    marker='// EMUCAP_PRIVATE_NOUSB:'+tag+'\n'
    if new in text:
        if text.count(new)!=1:raise SystemExit('duplicate NoUSB birth seam '+tag)
        return text
    if marker in text or text.count(old)!=1:raise SystemExit('unknown NoUSB birth seam '+tag)
    return text.replace(old,new,1)
def insert(text,seam,code,tag):
    return change(text,seam,seam+'\t// EMUCAP_PRIVATE_NOUSB:'+tag+'\n'+code,tag)
def transform(relative,text):
    if relative not in (SYSTEM,USB):return text
    include='#include "native_nousb_profile.h" // EMUCAP_PRIVATE_NOUSB:include\n'
    if include in text:
        if text.count(include)!=1:raise SystemExit('duplicate NoUSB include')
    else:
        seam=('#include "native_input_profile.h" // EMUCAP_PRIVATE_INPUT:include\n'
              if relative==SYSTEM else '#include "stdafx.h"\n')
        text=change(text,seam,seam+include,'include')
    if relative==SYSTEM:
        return insert(text,'void init_fxo_for_exec(utils::serial* ar, bool full = false)\n{\n',
            '\t'+PREFIX+'before_fxo_v1(ar);\n','pre-fxo-before-retainer')
    original=(SOURCE_CLASS if SOURCE_CLASS is not None else '')
    if original:
        actual=text[text.index('class usb_handler_thread\n{\n'):text.index('\nvoid LIBUSB_CALL callback_transfer')]
        allowed='\tfriend struct '+PREFIX+'NativeAccessV1; // EMUCAP_PRIVATE_NOUSB:friend\n'
        if actual.replace(allowed,'')!=original:raise SystemExit('NoUSB Native USB fields/layout drift')
    text=change(text,'class usb_handler_thread\n{\n',
        'class usb_handler_thread\n{\n\tfriend struct '+PREFIX+'NativeAccessV1; // EMUCAP_PRIVATE_NOUSB:friend\n','friend')
    for signature,call,tag in (
        ('usb_handler_thread::usb_handler_thread()','constructor_v1','constructor'),
        ('usb_handler_thread::~usb_handler_thread()','destructor_v1','destructor'),
        ('void usb_handler_thread::operator()()','worker_v1','worker')):
        text=insert(text,signature+'\n{\n','\tif ('+PREFIX+call+'(this)) return;\n',tag)
    # Same-TU methods/callbacks are the actual public/member aliases. No Guest
    # sys_usbd entry or HLE/table/dispatcher body is changed by this birth recipe.
    signatures=[]
    pattern=r'^[^\n;{}]*\busb_handler_thread::([A-Za-z_]\w*)\([^;{}]*?\)(?: const)?\n\{\n'
    for match in re.finditer(pattern,text,re.M):
        if match[1] not in ('usb_handler_thread','operator'):signatures.append((match[0],'member-'+match[1]))
    for signature,tag in signatures:
        text=insert(text,signature,'\t'+PREFIX+'reject_external_v1("'+tag+'");\n',tag)
    callbacks=[
        ('void LIBUSB_CALL callback_transfer(struct libusb_transfer* transfer)','transfer-callback'),
        ('static int LIBUSB_CALL hotplug_callback(libusb_context* /*ctx*/, libusb_device* /*dev*/, libusb_hotplug_event event, void* /*user_data*/)','hotplug-callback'),
        ('static void LIBUSB_CALL log_cb(libusb_context* /*ctx*/, enum libusb_log_level level, const char* str)','libusb-log-callback'),
        ('void connect_usb_controller(u8 index, input::product_type type)','connect-controller'),
        ('void reconnect_usb(u32 assigned_number)','reconnect'),
        ('void set_usb_device_attached(usb_device* dev, bool attached)','set-attached'),
        ('void handle_hotplug_event(bool connected, bool source_is_libusb)','hotplug-event')]
    for signature,tag in callbacks:
        text=insert(text,signature+'\n{\n','\t'+PREFIX+'reject_external_v1("'+tag+'");\n',tag)
    eof=(HERE/'private_nousb_native.inc').read_text()
    if '// EMUCAP_PRIVATE_NOUSB:actual-native-endpoints-v1' in text:
        if text.count(eof)!=1:raise SystemExit('conflicting NoUSB Native EOF endpoints')
    else:text+='\n'+eof
    return text
def apply(source,destination):
    global SOURCE_CLASS
    source=Path(source).resolve();destination=Path(destination).absolute()
    for cursor in (destination,*destination.parents):
        if cursor==Path('/tmp'):break
        if cursor.is_symlink():raise SystemExit('NoUSB root/ancestor alias')
    overlay=TemporaryOverlay(destination,source)
    overlay.preflight((*TARGETS,MANIFEST,base.MANIFEST))
    pin=subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()
    if pin!=base.PIN:raise SystemExit('NoUSB Native pin mismatch')
    exact={'rpcs3/Emu/Cell/lv2/sys_usbd.cpp': '9663d9b3d5be80901bad9af1403f3f6bd7c7d618f52577b7b623909ab9536446', 'rpcs3/Emu/System.cpp': 'fc4811472eb12f796f0b66239106f691d5df842c539e70b9c6cec1d5a0912f27'}
    for rel,expected in exact.items():
        if sha((source/rel).read_bytes())!=expected:raise SystemExit('NoUSB original Native body drift '+rel)
    for rel,expected in base.HEADERS.items():
        if sha((source/rel).read_bytes())!=expected:raise SystemExit('NoUSB input header drift '+rel)
    usb_original=(source/USB).read_text()
    SOURCE_CLASS=usb_original[usb_original.index('class usb_handler_thread\n{\n'):usb_original.index('\nvoid LIBUSB_CALL callback_transfer')]
    prepared={};inputs={}
    for relative in TARGETS:
        original=(source/relative).read_text();text=overlay.read_optional(relative)
        if text is None:text=original
        if relative in base.TARGETS:text=base.transform(relative,text,original)
        prepared[relative]=transform(relative,text);inputs[str(relative)]=sha(original.encode())
    prepared[base.MANIFEST]=json.dumps({'schema':1,'pin':pin,'profile':'private-digital-v1',
        'admission_supported':False,'complete_writer_coverage':False,'native_build_or_run':False,
        'source_sha256':{k:v for k,v in inputs.items() if Path(k) in base.TARGETS},
        'unsupported_dependencies':['MCP/sys_io closure remains separate']},indent=2,sort_keys=True)+'\n'
    prepared[MANIFEST]=json.dumps({'schema':1,'pin':pin,'optional_mode':'digital-nousb-v1',
        'runtime_abi':'emucap-private-input-before-backup-nousb-v1','birth_only':True,
        'guest_ingress_guards_required_separately':True,'execution_bound':False,
        'admission_supported':False,'native_build_or_run':False,'source_sha256':inputs},indent=2,sort_keys=True)+'\n'
    overlay.commit(prepared)
    print('External NoUSB birth overlay prepared; Guest guards required; execution/admission FALSE')
if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('source',type=Path);p.add_argument('destination',type=Path)
    args=p.parse_args();apply(args.source,args.destination)
