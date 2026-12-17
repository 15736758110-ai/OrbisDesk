/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "pw_cpu_profile_runtime.h"
#include "pw_wine_context.h"
#include "../../third_party/hde32/hde32.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* CPUID sites are found by following the image's control flow from places that are code for certain (the entry
 * point, exports, TLS callbacks), never by sweeping bytes: a section can hold data that happens to read 0F A2 (jump
 * tables, constants, a packer's payload), and a patched data byte would corrupt the program. A missed site only sees
 * the host CPU. Weak seeds (function pointers found in data) may still be data, so their sites also need
 * PW_CPUID_CLEAN_BYTES of error-free decoding after them. */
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

/* the range holding rva, or NULL */
static const struct pw_code_range *range_of(const struct pw_code_range *ranges,int count,uint32_t rva)
{
    for(int i=0;i<count;i++) if(rva>=ranges[i].start && rva<ranges[i].end) return &ranges[i];
    return NULL;
}

struct walk {uint32_t *items;size_t count,capacity;};
static int walk_push(struct walk *walk,uint32_t rva)
{
    if(walk->count==walk->capacity) {
        size_t capacity=walk->capacity?walk->capacity*2:256;
        uint32_t *items=realloc(walk->items,capacity*sizeof(*items));
        if(!items) return 0;
        walk->items=items;walk->capacity=capacity;
    }
    walk->items[walk->count++]=rva;
    return 1;
}

/* Recursive descent: decode from each seed, follow direct jumps, calls and conditional branches, stop at returns,
 * indirect jumps, int3, hlt, ud2 and anything that does not decode. Returns the sites patched. */
static int walk_code(uint8_t *base,const struct pw_code_range *ranges,int range_count,uint8_t *seen,
                     struct walk *walk,int weak)
{
    int patched=0;
    while(walk->count) {
        uint32_t rva=walk->items[--walk->count];
        for(;;) {
            const struct pw_code_range *range=range_of(ranges,range_count,rva);
            hde32s in;
            uint32_t target;
            unsigned length;
            int relative,stop=0;
            if(!range || (seen[rva>>3]&(1u<<(rva&7)))) break;
            seen[rva>>3]|=1u<<(rva&7);
            length=decode_at(base+range->start,range->end-range->start,rva-range->start);
            if(!length) break;
            {
                uint8_t bytes[16]={0};
                size_t left=range->end-rva;
                memcpy(bytes,base+rva,left<15?left:15);
                hde32_disasm(bytes,&in);
            }
            relative=(in.flags&F_RELATIVE)!=0;
            target=rva+length+(uint32_t)((in.flags&F_IMM8)?(int32_t)(int8_t)in.imm.imm8:
                                          (in.flags&F_IMM32)?(int32_t)in.imm.imm32:0);
            if(in.opcode==0x0f && in.opcode2==0xa2 && length==2 &&
               (!weak || decodes_cleanly(base+range->start,range->end-range->start,rva+2-range->start)) &&
               cpuid_site_add((uintptr_t)(base+rva))) {
                /* UD2 keeps the instruction's length; SIGILL names the exact site in the host signal bridge */
                base[rva+1]=0x0b;
                patched++;
            }
            switch(in.opcode) {
            case 0xc3: case 0xc2: case 0xcb: case 0xca: case 0xcf: case 0xcc: case 0xf4: stop=1;break;
            case 0xe9: case 0xeb: if(relative) rva=target;else stop=1;continue;
            case 0xe8: case 0xe0: case 0xe1: case 0xe2: case 0xe3:
                if(relative && !walk_push(walk,target)) stop=1;
                break;
            case 0xff: if(in.modrm_reg==4 || in.modrm_reg==5) stop=1;break;  /* jmp through a register or memory */
            case 0x0f:
                if(in.opcode2==0x0b) stop=1;  /* ud2 */
                else if(in.opcode2>=0x80 && in.opcode2<=0x8f && relative && !walk_push(walk,target)) stop=1;
                break;
            default:
                if(in.opcode>=0x70 && in.opcode<=0x7f && relative && !walk_push(walk,target)) stop=1;
            }
            if(stop) break;
            rva+=length;
        }
    }
    return patched;
}

int pw_cpu_profile_patch_image(void *image,size_t size,const struct pw_code_range *ranges,int range_count,
                               const uint32_t *seeds,size_t seed_count,const uint32_t *weak_seeds,size_t weak_count)
{
    struct walk walk={0};
    uint8_t *seen;
    int patched=0;
    if(!image || !size || size>0x7fffffff || !range_count || !pw_cpu_profile_native_intercept()) return 0;
    if(!(seen=calloc(size/8+1,1))) return 0;
    /* every certain seed first, so code they reach is never first seen through a weak one */
    for(size_t i=0;i<seed_count;i++) if(seeds[i]<size) walk_push(&walk,seeds[i]);
    patched+=walk_code(image,ranges,range_count,seen,&walk,0);
    for(size_t i=0;i<weak_count;i++) if(weak_seeds[i]<size) walk_push(&walk,weak_seeds[i]);
    patched+=walk_code(image,ranges,range_count,seen,&walk,1);
    free(walk.items);free(seen);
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
