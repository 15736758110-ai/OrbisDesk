#!/usr/bin/env python3
"""OrbisDesk (PEAK run-0071, run-0084): a GPU buffer with no free range of its size is made of pieces.

Crema (ac_ps4_drm.c, OrbisDesk's copy in the Mesa tree) gives every buffer one physically contiguous range of direct
memory (sceKernelAllocateDirectMemory). After a long session the free direct memory is split into many ranges, and a
large buffer fails even with more than enough free in total: PEAK (Unity, -force-vulkan) had a 178962432-byte image
refused nine times with 348 MB of direct memory free (run-0084), and Unity crashed right after it.

The GPU reaches a buffer through its virtual address (the mapping's GPU protection bits), not its physical one, so a
buffer's pages need not be physically next to each other. When the single range fails (after the quarantine has been
released, as before), a buffer of PS4_PW_PIECES_FROM or more is made of pieces: the largest power of two that fits,
halving down to PS4_PW_PIECE_MIN (or the buffer's alignment, if larger) when a size has no free range left. Each
piece keeps the buffer's alignment and every piece but the last is a multiple of it, so each piece's address in
the buffer is as aligned as its physical start. Every mapping of the buffer (RADV's VA map, Crema's own CPU map,
W126's placed CPU map) maps the pieces that cover it one after another at the right addresses; a CPU map that picks
its own address reserves the whole range first. Freeing releases every piece. A buffer stays a single range
whenever one is free, as before. "radv/ps4: bo of N bytes in K pieces" gives each pieced buffer (the first 32).

Run by tools/vk-h0/build-mesa.sh (VARIANT=wine) after patch-mesa-placed.py, on the Mesa tree's ac_ps4_drm.c.
"""
import argparse, pathlib
parser = argparse.ArgumentParser(); parser.add_argument('source', type=pathlib.Path)
path = parser.parse_args().source
text = path.read_text()
marker = '/* OrbisDesk: GPU buffer pieces */'
if marker in text:
    raise SystemExit(0)

edits = [
    # the buffer remembers its pieces
    ('''   bool write_combined; /* garlic memory (VRAM); else CPU-cached onion */
};
''', '''   bool write_combined; /* garlic memory (VRAM); else CPU-cached onion */
   /* OrbisDesk: GPU buffer pieces */
   unsigned pw_npieces;          /* 0: one range at phys; else the pieces, in buffer order */
   struct ps4_pw_piece *pw_pieces;
};
'''),
    # helpers, just before the allocation
    ('''int
ac_drm_bo_alloc(ac_drm_device *dev, struct amdgpu_bo_alloc_request *req, ac_drm_bo *out)
{''', '''/* OrbisDesk: GPU buffer pieces (see tools/vk-h0/patch-crema-pieces.py) */
struct ps4_pw_piece {
   off_t phys;
   uint64_t len;
};
#define PS4_PW_PIECES_FROM 0x200000ull /* buffers smaller than this stay one range */
#define PS4_PW_PIECE_MIN 0x100000ull
#define PS4_PW_PIECES_MAX 1024u

static void
ps4_pw_release_pieces(struct ps4_pw_piece *p, unsigned n)
{
   for (unsigned i = 0; i < n; i++)
      sceKernelReleaseDirectMemory(p[i].phys, p[i].len);
}

/* total bytes of direct memory in pieces of `align` alignment; 0 or a kernel error */
static int
ps4_pw_alloc_pieces(struct amdgpu_bo *bo, uint64_t total, uint64_t align, int type)
{
   const uint64_t min = MAX2(PS4_PW_PIECE_MIN, align);
   uint64_t chunk = util_next_power_of_two64(total);
   if (chunk > total)
      chunk >>= 1;
   if (chunk < min)
      return -1;
   struct ps4_pw_piece *p = calloc(PS4_PW_PIECES_MAX, sizeof(*p));
   if (!p)
      return -1;
   unsigned n = 0;
   uint64_t done = 0;
   int r = 0;
   while (done < total) {
      const uint64_t want = MIN2(chunk, total - done);
      if (n == PS4_PW_PIECES_MAX) {
         r = -1;
         break;
      }
      off_t phys;
      r = sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), want, align, type, &phys);
      if (r) {
         if (chunk / 2 < min)
            break;
         chunk /= 2;
         continue;
      }
      p[n].phys = phys;
      p[n].len = want;
      n++;
      done += want;
   }
   if (r) {
      ps4_pw_release_pieces(p, n);
      free(p);
      return r;
   }
   struct ps4_pw_piece *fit = realloc(p, n * sizeof(*p));
   bo->pw_pieces = fit ? fit : p;
   bo->pw_npieces = n;
   bo->phys = bo->pw_pieces[0].phys;
   return 0;
}

/* Maps [offset, offset + len) of the buffer, at *addr with PS4_MAP_FIXED (over a reservation) or where the kernel
 * puts it: one call for a single range, one for each piece it covers for a pieced buffer. */
static int
ps4_pw_map(struct amdgpu_bo *b, void **addr, uint64_t offset, uint64_t len, int prot, int flags)
{
   if (!b->pw_npieces)
      return sceKernelMapDirectMemory(addr, len, prot, flags, b->phys + offset, PS4_PAGE);
   uint8_t *base = *addr;
   if (!(flags & PS4_MAP_FIXED)) {
      void *a = NULL;
      int rr = sceKernelReserveVirtualRange(&a, len, 0, PS4_PAGE);
      if (rr)
         return rr;
      base = a;
   }
   uint64_t start = 0, mapped = 0;
   int r = 0;
   for (unsigned i = 0; i < b->pw_npieces && mapped < len; i++) {
      const uint64_t end = start + b->pw_pieces[i].len;
      const uint64_t lo = MAX2(offset, start), hi = MIN2(offset + len, end);
      if (lo < hi) {
         void *at = base + (lo - offset);
         r = sceKernelMapDirectMemory(&at, hi - lo, prot, PS4_MAP_FIXED, b->pw_pieces[i].phys + (lo - start),
                                      PS4_PAGE);
         if (!r && at != (void *)(base + (lo - offset)))
            r = -1;
         if (r)
            break;
         mapped = hi - offset;
      }
      start = end;
   }
   if (!r && mapped < len)
      r = -1; /* past the buffer's memory */
   if (r) {
      static unsigned logged;
      if (logged++ < 16)
         ps4_log("radv/ps4: mapping pieced bo %u (+%#llx, %#llx bytes) at %p failed after %#llx bytes (%#x)\\n",
                 b->handle, (unsigned long long)offset, (unsigned long long)len, (void *)base,
                 (unsigned long long)mapped, r);
      if (flags & PS4_MAP_FIXED) {
         /* the caller's window: what was mapped goes back to a reservation */
         if (mapped) {
            sceKernelMunmap(base, mapped);
            ps4_reserve((uint64_t)(uintptr_t)base, mapped);
         }
      } else {
         sceKernelMunmap(base, len);
      }
      return r;
   }
   *addr = base;
   return 0;
}

int
ac_drm_bo_alloc(ac_drm_device *dev, struct amdgpu_bo_alloc_request *req, ac_drm_bo *out)
{'''),
    # no single range: pieces
    ('''   if (r) {
      ps4_log("radv/ps4: allocating %llu bytes of direct memory failed (%#x)\\n",
              (unsigned long long)bo->size, r);
      free(bo);
      return -ENOMEM;
   }
''', '''   if (r && bo->size + PS4_TAIL >= PS4_PW_PIECES_FROM) {
      const int single = r;
      r = ps4_pw_alloc_pieces(bo, bo->size + PS4_TAIL, align, type);
      static unsigned logged;
      if (logged++ < 32)
         ps4_log("radv/ps4: bo of %llu bytes %s %u pieces (no single free range: %#x)\\n",
                 (unsigned long long)bo->size, r ? "did not fit in" : "in", bo->pw_npieces, single);
      if (r)
         r = single;
   }
   if (r) {
      ps4_log("radv/ps4: allocating %llu bytes of direct memory failed (%#x)\\n",
              (unsigned long long)bo->size, r);
      free(bo);
      return -ENOMEM;
   }
'''),
    # free every piece
    ('''   const int rr = sceKernelReleaseDirectMemory(b->phys, b->size + PS4_TAIL);
''', '''   int rr = 0;
   if (b->pw_npieces) {
      ps4_pw_release_pieces(b->pw_pieces, b->pw_npieces);
      free(b->pw_pieces);
      b->pw_pieces = NULL;
      b->pw_npieces = 0;
   } else {
      rr = sceKernelReleaseDirectMemory(b->phys, b->size + PS4_TAIL);
   }
'''),
    # Crema's own CPU map
    ('''      if (sceKernelMapDirectMemory(&addr, b->size, PS4_PROT_CPU_RW | PS4_PROT_GPU_RW, 0, b->phys,
                                   PS4_PAGE)) {''', '''      if (ps4_pw_map(b, &addr, 0, b->size, PS4_PROT_CPU_RW | PS4_PROT_GPU_RW, 0)) {'''),
    # W126's placed CPU map
    ('''   int r = sceKernelMapDirectMemory(&at, size, PS4_PROT_CPU_RW, PS4_MAP_FIXED, b->phys, PS4_PAGE);
''', '''   int r = ps4_pw_map(b, &at, 0, size, PS4_PROT_CPU_RW, PS4_MAP_FIXED);
'''),
    # RADV's VA map
    ('''      int r = sceKernelMapDirectMemory(&a, map_size,
                                       PS4_PROT_CPU_RW | (gpu_ro ? PS4_PROT_GPU_READ : PS4_PROT_GPU_RW),
                                       PS4_MAP_FIXED, b->phys + offset, PS4_PAGE);
''', '''      int r = ps4_pw_map(b, &a, offset, map_size,
                         PS4_PROT_CPU_RW | (gpu_ro ? PS4_PROT_GPU_READ : PS4_PROT_GPU_RW), PS4_MAP_FIXED);
'''),
    # the overlap report compares single ranges only
    ('''         if (y && x->phys < y->phys + (off_t)y->size && y->phys < x->phys + (off_t)x->size) {''',
     '''         if (y && !x->pw_npieces && !y->pw_npieces && x->phys < y->phys + (off_t)y->size &&
             y->phys < x->phys + (off_t)x->size) {'''),
]
for old, new in edits:
    if text.count(old) != 1:
        raise SystemExit('patch-crema-pieces: unexpected context (%d matches): %s' % (text.count(old), old[:70]))
    text = text.replace(old, new, 1)
path.write_text(text)
print('crema pieces', path)
