#!/usr/bin/env python3
"""One friend-only RSXFIFO header in a private whole-root /tmp overlay."""
import sys
sys.dont_write_bytecode=True
from pathlib import Path
import argparse,hashlib,os,stat,subprocess
from overlay_files import TemporaryOverlay

PIN='2d103407f8715a4feff64012bd2d195878965822'
HEADER='rpcs3/Emu/RSX/RSXFIFO.h'
FORWARD='\nnamespace emucap_rpcs3::fifo_state { struct NativeAccess; } // EMUCAP FIFO forward\n'
FRIEND='\n\t\t\tfriend struct emucap_rpcs3::fifo_state::NativeAccess; // EMUCAP FIFO friend'
ANCHOR='\t\tclass FIFO_control\n\t\t{'
FIELDS='''\t\t\tmutable rsx::thread* m_thread;
\t\t\tRsxDmaControl* m_ctrl = nullptr;
\t\t\tconst rsx::rsx_iomap_table* m_iotable;
\t\t\tu32 m_internal_get = 0;

\t\t\tu32 m_memwatch_addr = 0;
\t\t\tu32 m_memwatch_cmp = 0;

\t\t\tu32 m_command_reg = 0;
\t\t\tu32 m_command_inc = 0;
\t\t\tu32 m_remaining_commands = 0;
\t\t\tu32 m_args_ptr = 0;
\t\t\tu32 m_cmd = ~0u;

\t\t\tu32 m_cache_addr = 0;
\t\t\tu32 m_cache_size = 0;
\t\t\talignas(64) std::byte m_cache[8][128];'''

def unpatch(text):
    if text.count(FORWARD)!=1 or text.count(FRIEND)!=1:
        raise SystemExit('partial/conflicting FIFO header overlay')
    return text.replace(FORWARD,'',1).replace(FRIEND,'',1)

def patch(text):
    if text.count(ANCHOR)!=1 or text.count(FIELDS)!=1:
        raise SystemExit('unsupported FIFO native type/fields')
    if 'EMUCAP FIFO' in text:
        unpatch(text)
        return text
    if text.count('#pragma once')!=1:
        raise SystemExit('unsupported FIFO header guard')
    result=text.replace('#pragma once','#pragma once'+FORWARD,1).replace(ANCHOR,ANCHOR+FRIEND,1)
    if unpatch(result)!=text:raise SystemExit('FIFO patch changed prior header bytes')
    return result

def read_exact(files,relative):
    # Reuse anchored no-follow traversal; newline='' retains prior EOF bytes,
    # including mixed line endings, unlike an ordinary text-mode read.
    parent=files._parent(relative,False)
    if parent is None:return None
    try:
        try:leaf=os.open(Path(relative).name,os.O_RDONLY|os.O_NOFOLLOW,dir_fd=parent)
        except FileNotFoundError:return None
        with os.fdopen(leaf,'r',newline='') as stream:
            info=os.fstat(stream.fileno())
            if not stat.S_ISREG(info.st_mode) or info.st_nlink!=1:
                raise SystemExit('FIFO input is not one private regular file')
            return stream.read()
    finally:os.close(parent)

def apply(source,destination):
    source=source.resolve();files=TemporaryOverlay(destination,source)
    files.preflight([HEADER]) # Complete write set, before any mutation.
    if subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()!=PIN:
        raise SystemExit('native FIFO pin mismatch')
    original=source/HEADER
    if not original.resolve().is_relative_to(source):raise SystemExit('FIFO source escapes checkout')
    before=read_exact(files,HEADER)
    if before is None:before=original.read_bytes().decode()
    after=patch(before)
    if read_exact(files,HEADER)!=after:files.commit({HEADER:after})
    print('FIFO friend-only whole-root header; pin',PIN,'SHA256',hashlib.sha256(after.encode()).hexdigest(),'prior EOF preserved')

if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('source',type=Path);parser.add_argument('destination',type=Path)
    args=parser.parse_args();apply(args.source,args.destination)
