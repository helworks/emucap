#!/usr/bin/env python3
"""Own-overlay entry fences for native Thread.cpp; original SDK stays read-only."""
from pathlib import Path
import argparse
NS='emucap_rpcs3::private_thread_writer_fence'
INCLUDE='#include "private_thread_writer_fence.h" // EMUCAP_EXCLUDED_THREAD_WRITERS\n'
def apply(text):
    if INCLUDE in text:raise ValueError('excluded-thread fences already installed')
    if text.count('#include "Thread.h"')!=1:raise ValueError('native Thread.cpp include changed')
    result=text.replace('#include "Thread.h"', '#include "Thread.h"\n'+INCLUDE,1)
    for signature in ('void thread_base::start()', 'void thread_base::notify()',
                      'void thread_base::push(shared_ptr<thread_future> task)'):
        anchor=signature+'\n{'
        if result.count(anchor)!=1:raise ValueError('native writer anchor changed: '+signature)
        guard='\n\tauto emucap_writer='+NS+'::actual_registry().writer(this);\n\tif (!emucap_writer.allowed()) std::abort(); // before ANY inherited writer effect\n'
        result=result.replace(anchor,anchor+guard,1)
    anchor='thread_base::~thread_base() noexcept\n{'
    if result.count(anchor)!=1:raise ValueError('native thread destructor anchor changed')
    result=result.replace(anchor,anchor+'\n\t'+NS+'::actual_registry().retire(this); // FXO lifetime must already be excluded\n',1)
    return result
if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('--source',type=Path,required=True);p.add_argument('--overlay',type=Path,required=True);a=p.parse_args()
    src=a.source/'Utilities/Thread.cpp';dst=a.overlay/'Utilities/Thread.cpp'
    data=dst.read_text() if dst.exists() else src.read_text()
    result=apply(data);dst.parent.mkdir(parents=True,exist_ok=True);dst.write_text(result)
    print('actual inherited start/notify/push fenced; registration alone grants no Native capture')
