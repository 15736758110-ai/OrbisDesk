/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "pw_cpu_profile_runtime.h"
#include "pw_wine_context.h"
#include "../../third_party/hde32/hde32.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

/* A site is only patched with PW_CPUID_CLEAN_BYTES of error-free decoding on both sides: data that happens to hold
 * 0F A2 (opcode tables, the encrypted payload of Steam's .bind stub) breaks the decoding near it, real code does not.
 * A skipped site only sees the host CPU; a patched data byte would corrupt the program. */
enum {PW_CPUID_SITE_MAX=4096,PW_SIGILL_ORBIS=4,PW_CPUID_CLEAN_BYTES=64};
static _Atomic int active,native_backend;
/* The profile is written by the loader and read by CPUID traps and the translator on other threads: a sequence
 * count (odd while it is written) lets readers copy it without a lock, which a signal handler cannot take. */
static _Atomic unsigned selected_sequence;
static atomic_flag selected_writing=ATOMIC_FLAG_INIT;
static struct pw_cpu_profile selected;
static _Atomic uintptr_t cpuid_sites[PW_CPUID_SITE_MAX];

void pw_cpu_profile_set_backend(int native_wow64)
{
    atomic_store_explicit(&native_backend,!!native_wow64,memory_order_release);
}

void pw_cpu_profile_set_active(const struct pw_cpu_profile *profile)
{
    while(atomic_flag_test_and_set_explicit(&selected_writing,memory_order_acquire)) {}
    atomic_fetch_add_explicit(&selected_sequence,1,memory_order_acq_rel);
    atomic_thread_fence(memory_order_release);
    if(profile) selected=*profile;
    else memset(&selected,0,sizeof(selected));
    atomic_store_explicit(&active,!!profile,memory_order_relaxed);
    atomic_fetch_add_explicit(&selected_sequence,1,memory_order_release);
    atomic_flag_clear_explicit(&selected_writing,memory_order_release);
}

/* a consistent copy of the profile; 0 when none is active */
static int selected_copy(struct pw_cpu_profile *out)
{
    unsigned before,after;
    int on;
    do {
        before=atomic_load_explicit(&selected_sequence,memory_order_acquire);
        if(before&1) continue;
        on=atomic_load_explicit(&active,memory_order_relaxed);
        memcpy(out,(const void *)&selected,sizeof(*out));
        atomic_thread_fence(memory_order_acquire);
        after=atomic_load_explicit(&selected_sequence,memory_order_relaxed);
    } while((before&1) || before!=after);
    return on;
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
    struct pw_cpu_profile profile;
    char brand[48];
    size_t brand_length;
    (void)subleaf;
    if(!pw_cpu_profile_active() || !selected_copy(&profile)) return;
    if(leaf==0) {
        memcpy(&regs[1],profile.vendor,4);
        memcpy(&regs[3],profile.vendor+4,4);
        memcpy(&regs[2],profile.vendor+8,4);
    } else if(leaf==1 || leaf==0x80000001u) {
        regs[0]=profile.signature;
    } else if(leaf==0x80000000u) {
        if(regs[0]<0x80000004u) regs[0]=0x80000004u;
    } else if(leaf>=0x80000002u && leaf<=0x80000004u) {
        memset(brand,0,sizeof(brand));
        brand_length=strlen(profile.brand);
        if(brand_length>sizeof(brand)) brand_length=sizeof(brand);
        memcpy(brand,profile.brand,brand_length);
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

/* the length of the instruction at offset, 0 when it does not decode */
static unsigned decode_at(const uint8_t *code,size_t size,size_t offset)
{
    uint8_t bytes[16]={0};
    hde32s instruction;
    size_t available=size-offset,copy=available<15?available:15;
    unsigned length;
    memcpy(bytes,code+offset,copy);
    length=hde32_disasm(bytes,&instruction);
    return !length || length>15 || (instruction.flags&F_ERROR) || length>available?0:length;
}

static int decodes_cleanly(const uint8_t *code,size_t size,size_t offset)
{
    size_t end=size-offset>PW_CPUID_CLEAN_BYTES?offset+PW_CPUID_CLEAN_BYTES:size;
    while(offset<end) {
        unsigned length=decode_at(code,size,offset);
        if(!length) return 0;
        offset+=length;
    }
    return 1;
}

/* A linear sweep that steps one byte past anything that does not decode, so data in the middle of a section does
 * not end the scan (it used to stop there, missing every later site). */
int pw_cpu_profile_patch_text(void *base,size_t size)
{
    uint8_t *code=base;
    size_t offset=0,clean_from=0;
    int patched=0;
    if(!code || !size || !pw_cpu_profile_native_intercept()) return 0;
    while(offset<size) {
        unsigned length=decode_at(code,size,offset);
        if(!length) {offset++;clean_from=offset;continue;}
        if(length==2 && code[offset]==0x0f && code[offset+1]==0xa2 && offset-clean_from>=PW_CPUID_CLEAN_BYTES &&
           decodes_cleanly(code,size,offset+2) && cpuid_site_add((uintptr_t)(code+offset))) {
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
