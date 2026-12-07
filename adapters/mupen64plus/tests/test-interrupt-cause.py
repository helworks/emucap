"""Exercise the pinned core's real pending/taken interrupt helpers.

Cause.ExcCode describes the exception taken, not merely an asserted IRQ line.
The test compiles actual function bodies, with queue/delivery stubs at the edges.

Usage: python3 tests/test-interrupt-cause.py path/to/src/device/r4300/interrupt.c
Requires a C compiler with AddressSanitizer and UndefinedBehaviorSanitizer.
"""
from pathlib import Path
import os
import subprocess
import sys
import tempfile

source = Path(sys.argv[1]).read_text()
def function(name):
    start = source.index('void ' + name + '(')
    opening = source.index('{', start)
    depth = 1
    position = opening + 1
    while depth:
        depth += (source[position] == '{') - (source[position] == '}')
        position += 1
    return source[start:position]

harness = r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CP0_STATUS_REG 12
#define CP0_CAUSE_REG 13
#define CP0_COUNT_REG 9
#define CP0_STATUS_IE 1u
#define CP0_STATUS_EXL 2u
#define CP0_STATUS_ERL 4u
#define CP0_CAUSE_EXCCODE_MASK 0x7cu
#define CHECK_INT 42
#define M64MSG_ERROR 1
struct node { struct { uint32_t count,type; } data; struct node* next; };
struct pool { int unused; };
struct cp0 { uint32_t regs[32]; unsigned next; int cycles; struct {struct pool pool; struct node* first;} q; };
struct r4300_core { struct cp0 cp0; };
static struct node queued;
static unsigned allocations,delivered;
static uint32_t delivered_cause;
uint32_t* r4300_cp0_regs(struct cp0* c) { return c->regs; }
unsigned* r4300_cp0_next_interrupt(struct cp0* c) { return &c->next; }
int* r4300_cp0_cycle_count(struct cp0* c) { return &c->cycles; }
struct node* alloc_node(struct pool* p) { (void)p; ++allocations; return &queued; }
void DebugMessage(int level,const char* text,...) { (void)level; (void)text; }
void exception_general(struct r4300_core* r) { ++delivered; delivered_cause=r->cp0.regs[CP0_CAUSE_REG]; }
'''
harness += '\n'.join(function(name) for name in
                     ['r4300_check_interrupt','raise_maskable_interrupt','check_int_handler'])
harness += r'''
static void require(int ok,const char* text) {
    if(!ok) { fprintf(stderr,"FAIL: %s\n",text); exit(1); }
}
int main(void) {
    const uint32_t exception = 0x1000002cu; /* Coprocessor 1 unusable. */
    const uint32_t statuses[] = {0,2,3,4,5,6,7}; /* IRQ must not be taken. */
    struct r4300_core r;
    for(unsigned n=0;n<sizeof(statuses)/sizeof(statuses[0]);n++) {
        memset(&r,0,sizeof r); allocations=delivered=0;
        r.cp0.regs[12]=statuses[n]|0x8400;
        r.cp0.regs[13]=exception;
        r4300_check_interrupt(&r,0x400,1);
        require((r.cp0.regs[13]&0x7c)==0x2c,"asserting pending IRQ erased an active exception before CPU dispatch");
        require((r.cp0.regs[13]&0x400)!=0,"pending IRQ line missing");
        require(!allocations&&!delivered,"masked/EXL/ERL IRQ must not deliver or queue");
        raise_maskable_interrupt(&r,0x8000);
        require((r.cp0.regs[13]&0x7c)==0x2c,"masked timer IRQ erased an active Coprocessor exception");
        require(!delivered,"masked timer IRQ must not deliver");
        r4300_check_interrupt(&r,0x400,0);
        require(!(r.cp0.regs[13]&0x400)&&(r.cp0.regs[13]&0x7c)==0x2c,"clearing IRQ line changed exception identity");
        check_int_handler(&r);
        require(!delivered,"stale queued CHECK_INT must not enter an exception");
    }
    memset(&r,0,sizeof r); allocations=delivered=0;
    r.cp0.regs[12]=0x401; r.cp0.regs[13]=exception;
    r4300_check_interrupt(&r,0x400,1);
    require(allocations==1&&!delivered,"enabled pending IRQ must queue a check first");
    require((r.cp0.regs[13]&0x7c)==0x2c,"queued-but-not-taken IRQ changed exception identity");
    check_int_handler(&r);
    require(delivered==1&&(delivered_cause&0x7c)==0&&(delivered_cause&0x400),"taken CHECK_INT must install interrupt ExcCode");
    memset(&r,0,sizeof r); allocations=delivered=0;
    r.cp0.regs[12]=0x8001; r.cp0.regs[13]=exception;
    raise_maskable_interrupt(&r,0x8000);
    require(delivered==1&&(delivered_cause&0x7c)==0&&(delivered_cause&0x8000),"taken timer IRQ must install interrupt ExcCode");
    memset(&r,0,sizeof r); delivered=0;
    r.cp0.regs[12]=1; r.cp0.regs[13]=exception;
    raise_maskable_interrupt(&r,0x8000);
    require(!delivered&&(r.cp0.regs[13]&0x7c)==0x2c,"IRQ disabled by IM must preserve exception identity");
    puts("PASS: actual core helpers preserve exception identity while IRQ pending and clear it only on taken IRQ");
}
'''
with tempfile.TemporaryDirectory() as temporary:
    directory=Path(temporary)
    (directory/'interrupt.c').write_text(harness)
    subprocess.run(['cc','-std=c11','-Wall','-Wextra','-Werror',
                    '-fsanitize=address,undefined','-fno-sanitize-recover=all',
                    str(directory/'interrupt.c'),'-o',str(directory/'interrupt')],check=True)
    subprocess.run([str(directory/'interrupt')],check=True,
                   env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0'))
