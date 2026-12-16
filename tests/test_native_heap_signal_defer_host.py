#!/usr/bin/env python3
"""native/native_heap.c's signal deferral (05.34, replacing PR #127's sigmask guard): while a thread owns the
serialized SDK allocator, its own SIGQUIT (Wine's thread termination) and SIGUSR1 (its suspension) are recorded,
not run, and sent again once the lock is released, with no system call per allocation. A thread that does not own
the lock (a waiter, or nobody owns it) runs them at once; nested allocations redeliver once, at the outermost
release."""
import pathlib, subprocess, tempfile

root = pathlib.Path(__file__).resolve().parents[1]
head = r'''
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int pw_native_log_fd=-1;
uintptr_t pw_native_raw_syscall=0;
static uintptr_t me=0x1000;
static unsigned redelivered,redeliveries,deferred_now,signal_bit,inner;
void *scePthreadSelf(void) {return (void *)me;}
int sceKernelUsleep(unsigned usec) {(void)usec;assert(0);return 0;}
void pw_wine_signal_redeliver(unsigned bits) {redelivered|=bits;++redeliveries;}
int (*pw_wine_signal_defer_hook)(unsigned);
uint64_t sceKernelGetTscFrequency(void) {return 1000000000;}
int pw_native_heap_defer_signal(unsigned bit);
void *__wrap_malloc(size_t);
void __wrap_free(void *);
/* a signal arriving inside the allocator, as the dispatcher asks */
static void *inside(void) {
    if(signal_bit) deferred_now+=pw_native_heap_defer_signal(signal_bit);
    void *p=malloc(16);
    if(inner){inner=0;__wrap_free(__wrap_malloc(8));}
    return p;
}
void *__real_malloc(size_t size) {(void)size;return inside();}
void *__real_calloc(size_t n,size_t size) {(void)n;(void)size;return inside();}
void *__real_realloc(void *p,size_t size) {(void)p;(void)size;return inside();}
void *__real_memalign(size_t a,size_t size) {(void)a;(void)size;return inside();}
void *__real___memalign(size_t a,size_t size) {(void)a;(void)size;return inside();}
void *__real_aligned_alloc(size_t a,size_t size) {(void)a;(void)size;return inside();}
void __real_free(void *p) {free(p);}
int __real_posix_memalign(void **p,size_t a,size_t size) {(void)a;(void)size;*p=inside();return 0;}
void *__real___mmap(void *a,size_t l,int p,int f,int fd,long o) {(void)a;(void)l;(void)p;(void)f;(void)fd;(void)o;return (void *)-1;}
int __real___munmap(void *a,size_t l) {(void)a;(void)l;return 0;}
int sceKernelAllocateDirectMemory(long s,long e,size_t l,size_t a,int t,long *o) {(void)s;(void)e;(void)l;(void)a;(void)t;(void)o;return -1;}
int sceKernelReserveVirtualRange(void **a,size_t l,int f,size_t al) {(void)a;(void)l;(void)f;(void)al;return -1;}
int sceKernelMapDirectMemory(void **a,size_t l,int p,int f,long o,size_t al) {(void)a;(void)l;(void)p;(void)f;(void)o;(void)al;return -1;}
int sceKernelReleaseDirectMemory(long o,size_t l) {(void)o;(void)l;return 0;}
size_t sceKernelGetDirectMemorySize(void) {return 0;}
long pw_native_syscall_at(uintptr_t entry,long call,long fd,long buffer,long size) {(void)entry;(void)call;(void)fd;(void)buffer;return size;}
'''
tail = r'''
int main(void) {
    /* nobody owns the lock: the signal runs at once */
    assert(pw_native_heap_defer_signal(1)==0&&pw_native_heap_defer_signal(2)==0);
    /* the owner's SIGQUIT: deferred inside, sent again after the release, once */
    signal_bit=1;__wrap_free(__wrap_malloc(32));
    assert(deferred_now==1&&redelivered==1&&redeliveries==1);
    /* SIGUSR1 inside a nested allocation: one redelivery, at the outermost release */
    redelivered=redeliveries=deferred_now=0;signal_bit=2;inner=1;
    __wrap_free(__wrap_malloc(32));
    assert(deferred_now==2&&redelivered==2&&redeliveries==1);
    /* released: the word carries no stale bits, the next owner does not inherit them */
    redelivered=redeliveries=deferred_now=0;signal_bit=0;
    __wrap_free(__wrap_malloc(32));
    assert(redeliveries==0);
    /* any handle, aligned or not: its bits never mix with the deferral bits */
    me=0x1003;signal_bit=1;
    __wrap_free(__wrap_malloc(32));
    assert(deferred_now==1&&redelivered==1&&redeliveries==1);
    puts("PASS: owner's SIGQUIT/SIGUSR1 deferred until release, redelivered once, immediate otherwise");
    return 0;
}
'''
with tempfile.TemporaryDirectory() as d:
    d = pathlib.Path(d)
    (d/'check.c').write_text(head + (root/'native/native_heap.c').read_text() + tail)
    subprocess.run(['cc','-std=gnu11','-Wall','-Wextra','-Werror','-O1','-g','-fsanitize=address,undefined','-no-pie',
                    str(d/'check.c'),'-o',str(d/'check')],check=True)
    subprocess.run([str(d/'check')],check=True)
