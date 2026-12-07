"""Compile pinned DMA functions; repeated transfers must keep their selected SP bank."""
from pathlib import Path
import subprocess,tempfile,sys,os
root=Path(__file__).resolve().parents[1]
src=Path(sys.argv[1]) if len(sys.argv)>1 else root/'work/mupen64plus-rsp-cxd4/su.c'
s=src.read_text();a=s.index('void SP_DMA_READ(void)\n{');b=s.index('/*** scalar, R4000',a)
harness=r'''
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
static unsigned regs[16];
static unsigned *CR[16];
static unsigned char bank[8192], ram[262144];
static unsigned char *DMEM=bank,*DRAM=ram;
static unsigned su_max_address=sizeof(ram)-8;
#define SP_RD_LEN_REG 2
#define SP_WR_LEN_REG 3
#define SP_DMA_BUSY_REG 6
#define SP_STATUS_REG 4
#define SP_STATUS_DMA_BUSY 4
#define GET_RCP_REG(i) regs[i]
static void message(const char* text) { (void)text; }
'''
harness+=s[a:b]
harness+=r'''
static void require(int ok,const char* text) { if(!ok){fprintf(stderr,"FAIL: %s\n",text);exit(1);} }
int main(void) {
 for(unsigned i=0;i<16;i++)CR[i]=&regs[i];
 for(unsigned selected=0;selected<2;selected++){
  memset(bank,0x77,sizeof(bank));memset(bank+selected*4096,0xfc,4096);memset(ram,0,sizeof(ram));
  regs[0]=selected*4096;regs[1]=0;regs[3]=(37u<<12)|4095u;SP_DMA_WRITE();
  for(unsigned i=0;i<38*4096;i++)require(ram[i]==0xfc,"38-block Z clear crossed DMEM/IMEM bank");
  memset(ram,0,sizeof(ram));
  regs[0]=selected*4096;regs[1]=0;regs[3]=(39u<<12)|3839u;SP_DMA_WRITE();
  for(unsigned i=0;i<40*3840;i++)require(ram[i]==0xfc,"actual 320x240x16 Z clear crossed SP bank");
  memset(bank,0x77,sizeof(bank));memset(ram,0x31,sizeof(ram));
  regs[0]=selected*4096;regs[1]=0;regs[2]=(3u<<12)|4095u;SP_DMA_READ();
  for(unsigned i=0;i<4096;i++){
   require(bank[selected*4096+i]==0x31,"repeated DMA read data missing");
   require(bank[(1-selected)*4096+i]==0x77,"DMA read overwrote the other SP bank");
  }
 }
 puts("PASS: actual CXD4 READ/WRITE preserve both banks across repeated 4KiB DMA");
}
'''
with tempfile.TemporaryDirectory() as tmp:
 p=Path(tmp);(p/'test.c').write_text(harness)
 subprocess.run(['cc','-std=c11','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',str(p/'test.c'),'-o',str(p/'test')],check=True)
 subprocess.run([str(p/'test')],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0'))
