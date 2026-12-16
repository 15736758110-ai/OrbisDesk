/* OrbisDesk 05.51 (05.50 run-0150, Cyberpunk 2077: "radv/amdgpu: failed to initialize device", DXVK's factory
 * failed and the game stopped on its breakpoint).
 *
 * In explorer's process the kernel's default range (where a map at NULL lands) is Wine's, and a big program fills
 * it: Cyberpunk's own reservations had already gone to the high range (anon_mmap_alloc). Crema then could not map
 * a new device's fence page (sceKernelMapDirectMemory at NULL, ac_ps4_drm.c ps4_map_new) and the device failed
 * without a line; its buffer CPU maps and the native heap's direct maps take the same call.
 *
 * Linked with --wrap=sceKernelMapDirectMemory (tools/build-wine-hardware.py, the Wine executable only): a map with
 * no address and no MAP_FIXED that fails is asked once more with Crema's GPU window hint (256 GiB, below the GPU's
 * 40-bit limit), where the kernel searches upward. A map with an address keeps its answer. The first 16 retries
 * write one PWMAPHINT line each to stderr (the run log). */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

#define PW_MAP_FIXED 0x10
#define PW_MAP_HINT 0x4000000000ULL /* Crema's PS4_VA_HINT */
#define PW_GPU_VA_LIMIT 0x10000000000ULL

int __real_sceKernelMapDirectMemory(void **addr, size_t len, int prot, int flags, long phys, size_t align);

static unsigned pw_map_hint_lines;

int __wrap_sceKernelMapDirectMemory(void **addr, size_t len, int prot, int flags, long phys, size_t align)
{
    void *want = addr ? *addr : NULL;
    int rc = __real_sceKernelMapDirectMemory(addr, len, prot, flags, phys, align);
    void *at = (void *)(uintptr_t)PW_MAP_HINT;
    int hint_rc;

    if (!rc || !addr || want || (flags & PW_MAP_FIXED)) return rc;
    hint_rc = __real_sceKernelMapDirectMemory(&at, len, prot, flags, phys, align);
    if (__atomic_add_fetch(&pw_map_hint_lines, 1, __ATOMIC_RELAXED) <= 16)
    {
        char line[192];
        int n = snprintf(line, sizeof(line),
                         "PWMAPHINT direct map %#zx bytes at NULL failed %#x; from %#llx: %#x at %p%s\n", len,
                         (unsigned)rc, (unsigned long long)PW_MAP_HINT, (unsigned)hint_rc, hint_rc ? NULL : at,
                         !hint_rc && (uintptr_t)at + len > PW_GPU_VA_LIMIT ? " (above the GPU's 1 TiB)" : "");
        if (n > 0) write(2, line, (size_t)n < sizeof(line) ? (size_t)n : sizeof(line) - 1);
    }
    if (hint_rc)
    {
        *addr = NULL;
        return rc;
    }
    *addr = at;
    return 0;
}
