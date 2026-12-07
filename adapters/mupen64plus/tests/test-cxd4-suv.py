"""Exercise actual CXD4 SUV, including Tiny3D's second-vertex element 4.

Reference: ares/n64/rsp/interpreter-vpu.cpp RSP::SUV and the hardware
experiments documented at https://emudev.org/2020/03/28/RSP.
The independent oracle expands each lane to its big-endian byte pair.
"""
from pathlib import Path
import os
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[1]
source = Path(sys.argv[1]) if len(sys.argv) > 1 else root / 'work/mupen64plus-rsp-cxd4/su.c'
text = source.read_text()
start = text.index('void SUV(unsigned vt, unsigned element, signed offset, unsigned base)')
end = text.index('\n/*', start)
harness = r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef uint32_t u32;
typedef uint16_t u16;
typedef uint8_t u8;
static uint8_t DMEM[4096];
static int16_t VR[32][8];
static int32_t SR[32];
static unsigned warnings;
#define BES(x) ((x) ^ 3u)
void message(const char* unused) { (void)unused; warnings++; }
'''
harness += text[start:end]
harness += r'''
int main(void) {
  const uint16_t lanes[8] = {0xff80,0x817f,0x1234,0x5678,0xabcd,0x0102,0x7fff,0x0081};
  uint8_t bytes[16];
  for (unsigned n=0;n<8;n++) {
    VR[3][n]=(int16_t)lanes[n]; bytes[2*n]=lanes[n]>>8; bytes[2*n+1]=lanes[n];
  }
  const uint32_t bases[] = {0,8,0xff8,0xfffffffc,0x7ffffffc};
  const int offsets[] = {0,1,-1,63,-64};
  unsigned cases=0;
  for (unsigned selection=0;selection<16;selection++) for(unsigned b=0;b<5;b++)
  for(unsigned align=0;align<8;align++) for(unsigned off=0;off<5;off++) {
    unsigned e=(selection+4)&15;
    uint8_t expected[4096]; memset(expected,0xa5,sizeof expected); memset(DMEM,0xa5,sizeof DMEM);
    SR[2]=(int32_t)(bases[b]+align);
    const uint32_t addr=((uint32_t)SR[2]+(uint32_t)(offsets[off]*8))&0xfff;
    for (unsigned n=0;n<8;n++) {
      unsigned k=(e+n)&15, lane=k&7;
      unsigned value=k<8 ? ((unsigned)bytes[2*lane]<<1)|(bytes[2*lane+1]>>7) : bytes[2*lane];
      expected[BES((addr+n)&0xfff)]=(uint8_t)value;
    }
    SUV(3,e,offsets[off],2);
    if(memcmp(DMEM,expected,4096) || warnings) {
      fprintf(stderr,"FAIL SUV element=%u address=%03x offset=%d warnings=%u\n",e,addr,offsets[off],warnings); return 1;
    }
    cases++;
  }
  printf("PASS: actual SUV %u cases, all elements/alignment/wrap/signed offsets\n",cases);
}
'''
with tempfile.TemporaryDirectory() as temporary:
    directory = Path(temporary)
    (directory / 'suv.c').write_text(harness)
    subprocess.run(['cc','-std=c11','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all',str(directory/'suv.c'),'-o',str(directory/'suv')],check=True)
    subprocess.run([str(directory/'suv')],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0'))
