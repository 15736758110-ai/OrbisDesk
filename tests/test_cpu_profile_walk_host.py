#!/usr/bin/env python3
"""Host check of the CPU-profile CPUID finder (platform/ps4/pw_cpu_profile_runtime.c, #314).

It follows code from its seeds and patches only the CPUID instructions it reaches: never a 0F A2 that is data (a
jump table after an indirect jump) or code nothing reaches. Never a console acceptance claim."""
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
STUB = r'''
#include <stdint.h>
typedef struct {struct {uint64_t mc_rip,mc_rax,mc_rbx,mc_rcx,mc_rdx;} uc_mcontext;} PwOrbisUcontext;
'''
TEST = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "pw_cpu_profile_runtime.h"
int main(void){
  struct pw_cpu_profile profile={"t","T","AuthenticAMD",0x6a0,"Brand"};
  /* 0x00 entry: call 0x10; jmp [table] (indirect: the walk stops); 0x0c..: the table, data holding 0F A2
   * 0x10 function: mov eax,0; cpuid; ret
   * 0x20 a function nothing calls: cpuid; ret
   * 0x30 a function only a weak seed names: cpuid; ret; then data that still decodes */
  static uint8_t image[0x80];
  memset(image,0x90,sizeof(image));
  uint8_t entry[]={0xe8,0x0b,0,0,0, 0xff,0x24,0x85,0x0c,0,0,0, 0x0f,0xa2,0x0f,0xa2};
  memcpy(image,entry,sizeof(entry));
  uint8_t function[]={0xb8,0,0,0,0, 0x0f,0xa2, 0xc3};
  memcpy(image+0x10,function,sizeof(function));
  uint8_t lone[]={0x0f,0xa2,0xc3};
  memcpy(image+0x20,lone,sizeof(lone));memcpy(image+0x30,lone,sizeof(lone));
  struct pw_code_range range={0,sizeof(image)};
  uint32_t seed=0,weak=0x30;
  assert(!pw_cpu_profile_patch_image(image,sizeof(image),&range,1,&seed,1,&weak,1));  /* no profile: nothing */
  pw_cpu_profile_set_backend(1);pw_cpu_profile_set_active(&profile);
  int patched=pw_cpu_profile_patch_image(image,sizeof(image),&range,1,&seed,1,&weak,1);
  printf("patched=%d\n",patched);
  assert(image[0x16]==0x0b);                       /* the called function's CPUID */
  assert(image[0x0d]==0xa2 && image[0x0f]==0xa2);  /* the table after the indirect jump: data, untouched */
  assert(image[0x21]==0xa2);                       /* code nothing reaches: untouched */
  assert(image[0x31]==0x0b);                       /* the weak seed's CPUID, clean code after it */
  assert(patched==2);
  uint32_t regs[4]={0};pw_cpu_profile_apply_cpuid(0,0,regs);
  assert(!memcmp(&regs[1],"Auth",4) && !memcmp(&regs[3],"enti",4) && !memcmp(&regs[2],"cAMD",4));
  pw_cpu_profile_set_active(NULL);regs[0]=7;pw_cpu_profile_apply_cpuid(1,0,regs);assert(regs[0]==7);
  puts("PASS: CPUID sites from reached code only; tables and unreached code untouched; profile on and off");
  return 0;
}
'''
with tempfile.TemporaryDirectory() as d:
    d = pathlib.Path(d)
    (d / 'pw_wine_context.h').write_text(STUB)
    (d / 'test.c').write_text(TEST)
    exe = d / 'test'
    cmd = ['cc', '-std=gnu11', '-O1', '-Wall', '-I' + str(d), '-I' + str(ROOT / 'platform/ps4'),
           str(d / 'test.c'), str(ROOT / 'platform/ps4/pw_cpu_profile_runtime.c'),
           str(ROOT / 'third_party/hde32/hde32.c'), '-o', str(exe)]
    subprocess.run(cmd, check=True)
    sys.exit(subprocess.run([str(exe)]).returncode)
