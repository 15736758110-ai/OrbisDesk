#!/usr/bin/env python3
"""native/native_heap.c's contended acquisition: a waiter spins for up to HEAP_SPIN_US before it sleeps. Two real
threads: a short hold by the owner is taken over without sleeping, and a long hold still sleeps (the waiter does
not burn a core)."""
import pathlib, subprocess, tempfile

root = pathlib.Path(__file__).resolve().parents[1]
head = r'''
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
int pw_native_log_fd=-1;
uintptr_t pw_native_raw_syscall=0;
static volatile int hold_us,holding,sleeps_seen;
void *scePthreadSelf(void) {return (void *)pthread_self();}
int sceKernelUsleep(unsigned usec) {++sleeps_seen;return usleep(usec);}
static uint64_t tsc_hz;
uint64_t sceKernelGetTscFrequency(void) {return tsc_hz;}
void pw_wine_signal_redeliver(unsigned bits) {(void)bits;}
int (*pw_wine_signal_defer_hook)(unsigned);
static void spin_us(int us) {struct timespec a,b;clock_gettime(CLOCK_MONOTONIC,&a);
    do clock_gettime(CLOCK_MONOTONIC,&b); while((b.tv_sec-a.tv_sec)*1000000L+(b.tv_nsec-a.tv_nsec)/1000<us);}
/* the owner holds the lock inside the allocation for hold_us */
void *__real_malloc(size_t size) {(void)size;if(hold_us){holding=1;spin_us(hold_us);}return malloc(16);}
void *__real_calloc(size_t n,size_t size) {return calloc(n,size);}
void *__real_realloc(void *p,size_t size) {return realloc(p,size);}
void *__real_memalign(size_t a,size_t size) {(void)a;return malloc(size);}
void *__real___memalign(size_t a,size_t size) {(void)a;return malloc(size);}
void *__real_aligned_alloc(size_t a,size_t size) {(void)a;return malloc(size);}
void __real_free(void *p) {free(p);}
int __real_posix_memalign(void **p,size_t a,size_t size) {(void)a;*p=malloc(size);return 0;}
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
static void *owner_thread(void *arg) {(void)arg;__wrap_free(__wrap_malloc(8));return NULL;}
/* the owner takes the lock and holds it for us; this thread allocates meanwhile; sleeps taken by this thread */
static int contend(int us) {
    pthread_t t;hold_us=us;holding=0;
    assert(!pthread_create(&t,NULL,owner_thread,NULL));
    while(!holding) {}
    int before=sleeps_seen;
    int saved=hold_us;hold_us=0;            /* this thread's own allocation does not hold */
    __wrap_free(__wrap_malloc(8));
    int slept=sleeps_seen-before;
    hold_us=saved;pthread_join(t,NULL);hold_us=0;
    return slept;
}
int main(void) {
    /* the TSC rate, as libkernel reports it on the console */
    struct timespec a,b;uint64_t t0=__builtin_ia32_rdtsc();clock_gettime(CLOCK_MONOTONIC,&a);
    spin_us(20000);uint64_t t1=__builtin_ia32_rdtsc();clock_gettime(CLOCK_MONOTONIC,&b);
    tsc_hz=(t1-t0)*1000000000ull/(uint64_t)((b.tv_sec-a.tv_sec)*1000000000L+(b.tv_nsec-a.tv_nsec));
    /* a 10 us hold: taken over by spinning, best of a few tries (a host scheduler can preempt) */
    int short_slept=1;for(int i=0;i<20&&short_slept;i++) short_slept=contend(10);
    assert(!short_slept);
    /* a 5 ms hold: longer than the spin budget, the waiter sleeps */
    assert(contend(5000)>0);
    puts("PASS: short holds are taken over by spinning, long holds still sleep");
    return 0;
}
'''
with tempfile.TemporaryDirectory() as d:
    d = pathlib.Path(d)
    (d/'check.c').write_text(head + (root/'native/native_heap.c').read_text() + tail)
    subprocess.run(['cc','-std=gnu11','-Wall','-Wextra','-Werror','-O1','-g','-fsanitize=address,undefined','-no-pie',
                    '-pthread',str(d/'check.c'),'-o',str(d/'check')],check=True)
    subprocess.run([str(d/'check')],check=True,timeout=120)
