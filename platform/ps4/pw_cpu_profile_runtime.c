/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "pw_cpu_profile_runtime.h"
#include "pw_wine_context.h"
#include "../../third_party/hde32/hde32.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

enum {PW_CPUID_SITE_MAX=4096,PW_SIGILL_ORBIS=4};
static _Atomic int active,native_backend;
static struct pw_cpu_profile selected;
static _Atomic uintptr_t cpuid_sites[PW_CPUID_SITE_MAX];

void pw_cpu_profile_set_backend(int native_wow64)
{
    atomic_store_explicit(&native_backend,!!native_wow64,memory_order_release);
}

void pw_cpu_profile_set_active(const struct pw_cpu_profile *profile)
{
    atomic_store_explicit(&active,0,memory_order_release);
    if(!profile) {memset(&selected,0,sizeof(selected));return;}
    selected=*profile;
    atomic_store_explicit(&active,1,memory_order_release);
}

int pw_cpu_profile_active(void)
{
    return atomic_load_explicit(&active,memory_order_acquire);
}

int pw_cpu_profile_native_intercept(void)
{
    return pw_cpu_profile_active() && atomic_load_explicit(&native_backend,memory_order_acquire);
}

void pw_cpu_profile_apply_cpuid(uint32_t leaf,uint32_t subleaf,uint32_t regs[4])
{
    char brand[48];
    size_t brand_length;
    (void)subleaf;
    if(!pw_cpu_profile_active()) return;
    if(leaf==0) {
        memcpy(&regs[1],selected.vendor,4);
        memcpy(&regs[3],selected.vendor+4,4);
        memcpy(&regs[2],selected.vendor+8,4);
    } else if(leaf==1 || leaf==0x80000001u) {
        regs[0]=selected.signature;
    } else if(leaf==0x80000000u) {
        if(regs[0]<0x80000004u) regs[0]=0x80000004u;
    } else if(leaf>=0x80000002u && leaf<=0x80000004u) {
        memset(brand,0,sizeof(brand));
        brand_length=strlen(selected.brand);
        if(brand_length>sizeof(brand)) brand_length=sizeof(brand);
        memcpy(brand,selected.brand,brand_length);
        memcpy(regs,brand+(leaf-0x80000002u)*16,16);
    }
}

static int cpuid_site_add(uintptr_t address)
{
    for(unsigned i=0;i<PW_CPUID_SITE_MAX;i++) {
        uintptr_t site=atomic_load_explicit(&cpuid_sites[i],memory_order_relaxed);
        if(site==address) return 1;
        if(!site && atomic_compare_exchange_strong_explicit(&cpuid_sites[i],&site,address,
                memory_order_release,memory_order_relaxed)) return 1;
    }
    return 0;
}

int pw_cpu_profile_patch_text(void *base,size_t size)
{
    uint8_t *code=base;
    size_t offset=0;
    int patched=0;
    if(!code || !size || !pw_cpu_profile_native_intercept()) return 0;
    while(offset<size) {
        uint8_t bytes[16]={0};
        hde32s instruction;
        size_t available=size-offset,copy=available<15?available:15;
        unsigned length;
        memcpy(bytes,code+offset,copy);
        length=hde32_disasm(bytes,&instruction);
        if(!length || length>15 || (instruction.flags&F_ERROR) || length>available) break;
        if(length==2 && bytes[0]==0x0f && bytes[1]==0xa2 && cpuid_site_add((uintptr_t)(code+offset))) {
            /* UD2 preserves instruction length. SIGILL identifies the exact site in the host signal bridge. */
            code[offset+1]=0x0b;
            patched++;
        }
        offset+=length;
    }
    return patched;
}

void pw_cpu_profile_unmap(void *base,size_t size)
{
    uintptr_t start=(uintptr_t)base,end=start+size;
    if(end<start) return;
    for(unsigned i=0;i<PW_CPUID_SITE_MAX;i++) {
        uintptr_t site=atomic_load_explicit(&cpuid_sites[i],memory_order_relaxed);
        if(site>=start && site<end) atomic_store_explicit(&cpuid_sites[i],0,memory_order_release);
    }
}

int pw_cpu_profile_handle_trap(int signal,void *context)
{
    PwOrbisUcontext *uc=context;
    uintptr_t rip;
    /* A PE image can stay mapped after its title profile is cleared or the next title selects another backend.
     * Registered UD2 sites must still complete as host CPUID in Auto mode; an active profile overlays identity. */
    if(signal!=PW_SIGILL_ORBIS || !uc) return 0;
    rip=(uintptr_t)uc->uc_mcontext.mc_rip;
    for(unsigned i=0;i<PW_CPUID_SITE_MAX;i++) {
        if(atomic_load_explicit(&cpuid_sites[i],memory_order_acquire)!=rip) continue;
        uint32_t regs[4],leaf=(uint32_t)uc->uc_mcontext.mc_rax,subleaf=(uint32_t)uc->uc_mcontext.mc_rcx;
        __asm__ volatile("cpuid":"=a"(regs[0]),"=b"(regs[1]),"=c"(regs[2]),"=d"(regs[3])
                         :"a"(leaf),"c"(subleaf));
        pw_cpu_profile_apply_cpuid(leaf,subleaf,regs);
        uc->uc_mcontext.mc_rax=regs[0];uc->uc_mcontext.mc_rbx=regs[1];
        uc->uc_mcontext.mc_rcx=regs[2];uc->uc_mcontext.mc_rdx=regs[3];
        uc->uc_mcontext.mc_rip=rip+2;
        return 1;
    }
    return 0;
}
