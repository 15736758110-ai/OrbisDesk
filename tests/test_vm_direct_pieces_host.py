#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""run-0071 (PEAK): Wine's commits search direct memory above a third first, and a commit run with no single
piece of direct memory that large is mapped in pieces (halving to 256 KiB) instead of page by page. The two helpers
are taken from tools/build-audio-ps4.py and run against a first-fit model of the kernel's direct memory."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
source = (root/'tools/build-audio-ps4.py').read_text()
allocate = source[source.index('static int pw_direct_allocate('):source.index('static unsigned int pw_direct_quiet;')]
pieces = source[source.index('#define PW_DIRECT_PIECE_MIN'):
                source.index('/* OrbisDesk W172: see tools/build-audio-ps4.py. virtual_mutex')]
pieces = pieces.replace('\\\\n', '\\n')
code = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
static int lines;
#define ERR(...) (++lines)
static size_t host_page_size = 0x4000, host_page_mask = 0x3fff;
#define PAGES (1 << 16)  /* 1 GiB of 16 KiB pages */
static unsigned char used[PAGES];
static long starts[8];
static int calls, maps;
size_t sceKernelGetDirectMemorySize(void) { return (size_t)PAGES * 0x4000; }
int sceKernelAllocateDirectMemory(long s, long e, size_t l, size_t al, int t, long *o)
{
    size_t n = l / 0x4000;
    assert(l % 0x4000 == 0 && al == 0x4000 && !t);
    if (calls < 8) starts[calls] = s;
    calls++;
    for (long p = s / 0x4000; p + (long)n <= e / 0x4000; p++)
    {
        size_t k;
        for (k = 0; k < n && !used[p + k]; k++);
        if (k == n) { memset(used + p, 1, n); *o = p * 0x4000; return 0; }
        p += k;
    }
    return (int)0x80020023;
}
static unsigned int pw_direct_quiet;
static int pw_direct_allocate( size_t size, long *offset );
static int pw_direct_map( char *addr, size_t size, int unix_prot )
{
    long offset;
    (void)addr; (void)unix_prot;
    if (pw_direct_allocate( size, &offset )) return -1;
    maps++;
    return 0;
}
''' + allocate + pieces + r'''
int main(void)
{
    char base[1];
    long offset;
    long floor = ((long)PAGES * 0x4000 / 3) & ~0x1fffffL;

    /* Wine's commits start above a third, 2 MiB aligned */
    assert(!pw_direct_allocate(0x100000, &offset) && calls == 1 && starts[0] == floor && offset == floor);
    /* the upper part full: the whole range, from the bottom */
    memset(used, 1, PAGES); memset(used, 0, 64); calls = 0;
    assert(!pw_direct_allocate(0x100000, &offset) && offset == 0 && calls == 2 && starts[1] == 0);
    /* 512 KiB free in each MiB: a 4 MiB run is 8 pieces, no page path */
    memset(used, 1, PAGES);
    for (int p = PAGES / 2; p < PAGES; p += 64) memset(used + p, 0, 32);
    maps = 0;
    assert(!pw_direct_map_pieces(base, 0x400000, 3) && maps == 8 && lines == 1);
    /* only 16 KiB holes: not below 256 KiB, the page path takes the run */
    memset(used, 1, PAGES);
    for (int p = 0; p < PAGES; p += 4) used[p] = 0;
    maps = 0;
    assert(pw_direct_map_pieces(base, 0x100000, 3) && !maps && lines == 2);
    /* a run of 256 KiB or less: one try, as before, not logged */
    assert(pw_direct_map_pieces(base, 0x8000, 3) && lines == 2);
    puts("PASS VM direct pieces: Wine's commits above a third first, runs in pieces down to 256 KiB, then the page path");
    return 0;
}
'''
with tempfile.TemporaryDirectory() as temporary:
    path = Path(temporary)
    (path/'check.c').write_text(code)
    subprocess.run(['cc', '-std=gnu11', '-Wall', '-Wextra', '-Werror', '-O1', '-g', '-fsanitize=address,undefined',
                    str(path/'check.c'), '-o', str(path/'check')], check=True)
    subprocess.run([str(path/'check')], check=True, timeout=15)
