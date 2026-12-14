#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""PEAK run-0084: a GPU buffer with no free direct memory range of its size is made of pieces
(tools/vk-h0/patch-crema-pieces.py). The patch's helpers are taken from the patch script and run against a first-fit
model of the kernel's direct memory and a page table model of its mappings: every page of the buffer must map to its
own physical page, in order, whatever pieces it was made of."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
source = (root/'tools/vk-h0/patch-crema-pieces.py').read_text()
start = source.index('/* OrbisDesk: GPU buffer pieces (see')
helpers = source[start:source.index('int\nac_drm_bo_alloc(', start)]
helpers = helpers.replace('\\\\n', '\\n')
code = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#define MIN2(a, b) ((a) < (b) ? (a) : (b))
#define MAX2(a, b) ((a) > (b) ? (a) : (b))
#define PS4_PAGE 0x4000ull
#define PS4_MAP_FIXED 0x10
static uint64_t util_next_power_of_two64(uint64_t v) { uint64_t p = 1; while (p < v) p <<= 1; return p; }
static int logs;
#define ps4_log(...) (++logs)
struct ps4_pw_piece;
struct amdgpu_bo { uint32_t handle; uint64_t size; off_t phys; unsigned pw_npieces; struct ps4_pw_piece *pw_pieces; };

#define PAGES 4096                     /* 64 MiB of direct memory in 16 KiB pages */
static unsigned char used[PAGES];
static int allocs, fail_map_at = -1, maps;
size_t sceKernelGetDirectMemorySize(void) { return (size_t)PAGES * PS4_PAGE; }
int sceKernelAllocateDirectMemory(off_t s, off_t e, size_t l, size_t al, int t, off_t *o)
{
    size_t n = l / PS4_PAGE, a = al / PS4_PAGE;
    assert(l % PS4_PAGE == 0 && al % PS4_PAGE == 0);
    allocs++;
    for (long p = s / PS4_PAGE; p + (long)n <= e / (long)PS4_PAGE; p += a)
    {
        size_t k;
        for (k = 0; k < n && !used[p + k]; k++);
        if (k == n) { memset(used + p, 1, n); *o = p * PS4_PAGE; return 0; }
    }
    return (int)0x80020023;
}
int sceKernelReleaseDirectMemory(off_t s, size_t l)
{
    for (size_t i = 0; i < l / PS4_PAGE; i++) { assert(used[s / PS4_PAGE + i]); used[s / PS4_PAGE + i] = 0; }
    return 0;
}
/* virtual address space: VPAGES pages from VBASE; each page maps a physical page, is reserved (-2) or free (-1) */
#define VPAGES 8192
#define VBASE ((uintptr_t)0x10000000)
static long vmap[VPAGES];
static long vpage(void *a) { long v = (long)(((uintptr_t)a - VBASE) / PS4_PAGE); assert(v >= 0 && v < VPAGES); return v; }
int sceKernelReserveVirtualRange(void **addr, size_t len, int flags, size_t align)
{
    size_t n = len / PS4_PAGE;
    for (long v = 0; v + (long)n <= VPAGES; v++)
    {
        size_t k;
        for (k = 0; k < n && vmap[v + k] == -1; k++);
        if (k == n) { for (k = 0; k < n; k++) vmap[v + k] = -2; *addr = (void *)(VBASE + v * PS4_PAGE); return 0; }
    }
    return -1;
}
int sceKernelMapDirectMemory(void **addr, size_t len, int prot, int flags, off_t phys, size_t align)
{
    assert(flags & PS4_MAP_FIXED);  /* a pieced buffer always maps into a reservation */
    assert(len % PS4_PAGE == 0 && phys % PS4_PAGE == 0);
    if (maps++ == fail_map_at) return -3;
    long v = vpage(*addr);
    for (size_t i = 0; i < len / PS4_PAGE; i++) { assert(used[phys / PS4_PAGE + i]); vmap[v + i] = phys / PS4_PAGE + i; }
    return 0;
}
int sceKernelMunmap(void *addr, size_t len)
{
    long v = vpage(addr);
    for (size_t i = 0; i < len / PS4_PAGE; i++) vmap[v + i] = -1;
    return 0;
}
static int ps4_reserve(uint64_t addr, uint64_t size)
{
    long v = vpage((void *)(uintptr_t)addr);
    for (size_t i = 0; i < size / PS4_PAGE; i++) { assert(vmap[v + i] == -1); vmap[v + i] = -2; }
    return 1;
}
''' + helpers + r'''
static void fragment(void)
{
    /* every other 1.5 MiB taken: 32 MiB free in total, no free range of 2 MiB */
    memset(used, 0, sizeof(used));
    for (long p = 0; p < PAGES; p += 192) memset(used + p, 1, 96);
}
static long free_pages(void) { long n = 0; for (int i = 0; i < PAGES; i++) n += !used[i]; return n; }

int main(void)
{
    for (int i = 0; i < VPAGES; i++) vmap[i] = -1;

    /* 20 MiB with no single range: pieces of 1 MiB (the 1.5 MiB gaps hold one each) */
    fragment();
    long before = free_pages();
    struct amdgpu_bo b = { .handle = 7, .size = 20ull << 20 };
    off_t phys;
    assert(sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), b.size, PS4_PAGE, 0, &phys));
    assert(ps4_pw_alloc_pieces(&b, b.size, PS4_PAGE, 0) == 0);
    assert(b.pw_npieces == 20 && b.phys == b.pw_pieces[0].phys);
    for (unsigned i = 0; i < b.pw_npieces; i++) assert(b.pw_pieces[i].len == PS4_PW_PIECE_MIN);
    assert(before - free_pages() == (long)(b.size / PS4_PAGE));

    /* a CPU map picks its address: the whole buffer, page by page in order */
    void *at = NULL;
    assert(ps4_pw_map(&b, &at, 0, b.size, 3, 0) == 0);
    long v = vpage(at);
    uint64_t off = 0;
    for (unsigned i = 0; i < b.pw_npieces; i++)
        for (uint64_t o = 0; o < b.pw_pieces[i].len; o += PS4_PAGE, off += PS4_PAGE)
            assert(vmap[v + off / PS4_PAGE] == (b.pw_pieces[i].phys + (off_t)o) / (long)PS4_PAGE);
    sceKernelMunmap(at, b.size);

    /* a fixed map of a middle part (offset inside a piece, across three pieces) at a reserved window */
    void *win = NULL;
    assert(sceKernelReserveVirtualRange(&win, 4ull << 20, 0, PS4_PAGE) == 0);
    void *a2 = win;
    const uint64_t o2 = (1ull << 20) + 0x8000, l2 = (2ull << 20) + 0x10000;
    assert(ps4_pw_map(&b, &a2, o2, l2, 3, PS4_MAP_FIXED) == 0 && a2 == win);
    for (uint64_t o = 0; o < l2; o += PS4_PAGE)
    {
        uint64_t bo = o2 + o;
        struct ps4_pw_piece *p = &b.pw_pieces[bo / PS4_PW_PIECE_MIN];
        assert(vmap[vpage(win) + o / PS4_PAGE] == (p->phys + (off_t)(bo % PS4_PW_PIECE_MIN)) / (long)PS4_PAGE);
    }
    assert(vmap[vpage(win) + l2 / PS4_PAGE] == -2);  /* the rest of the window is still reserved */

    /* past the buffer's memory: refused, nothing left mapped */
    void *a3 = NULL;
    assert(ps4_pw_map(&b, &a3, b.size - (1ull << 20), 2ull << 20, 3, 0) != 0);

    /* a map that fails halfway gives the caller's window back as a reservation */
    sceKernelMunmap(win, 4ull << 20);
    assert(sceKernelReserveVirtualRange(&win, 4ull << 20, 0, PS4_PAGE) == 0);
    a2 = win;
    fail_map_at = maps + 2;
    assert(ps4_pw_map(&b, &a2, 0, 4ull << 20, 3, PS4_MAP_FIXED) != 0);
    fail_map_at = -1;
    for (int i = 0; i < 256; i++) assert(vmap[vpage(win) + i] == -2);

    ps4_pw_release_pieces(b.pw_pieces, b.pw_npieces);
    free(b.pw_pieces);
    assert(free_pages() == before);

    /* more than there is: nothing kept */
    struct amdgpu_bo big = { .handle = 8, .size = 40ull << 20 };
    assert(ps4_pw_alloc_pieces(&big, big.size, PS4_PAGE, 0) != 0 && big.pw_npieces == 0 && free_pages() == before);

    /* a 2 MiB aligned buffer: pieces of 2 MiB at least, none fit, nothing kept */
    struct amdgpu_bo al = { .handle = 9, .size = 8ull << 20 };
    assert(ps4_pw_alloc_pieces(&al, al.size, 2ull << 20, 0) != 0 && free_pages() == before);

    /* free memory in one range: big pieces first (16 MiB then 4 MiB for 20 MiB) */
    memset(used, 0, sizeof(used));
    struct amdgpu_bo c = { .handle = 10, .size = 20ull << 20 };
    assert(ps4_pw_alloc_pieces(&c, c.size, PS4_PAGE, 0) == 0);
    assert(c.pw_npieces == 2 && c.pw_pieces[0].len == 16ull << 20 && c.pw_pieces[1].len == 4ull << 20);
    ps4_pw_release_pieces(c.pw_pieces, c.pw_npieces);
    free(c.pw_pieces);

    printf("crema pieces: ok (%d log lines)\n", logs);
    return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    c = Path(tmp)/'t.c'
    c.write_text(code)
    exe = Path(tmp)/'t'
    subprocess.run(['cc', '-std=c11', '-D_DEFAULT_SOURCE', '-Wall', '-Werror', '-Wno-unused-function', '-o', str(exe), str(c)],
                   check=True)
    subprocess.run([str(exe)], check=True)

# the patch applies to the expected contexts: each edit's old text is checked by the script itself; here only that
# every mapping of a buffer in Crema's file goes through ps4_pw_map
for needle in ("ps4_pw_map(b, &addr, 0, b->size", "ps4_pw_map(b, &at, 0, size", "ps4_pw_map(b, &a, offset, map_size"):
    assert needle in source, needle
print('patch-crema-pieces: ok')
