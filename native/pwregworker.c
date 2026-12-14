/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* pwregworker.dll (05.84): the control overlay's registry worker for a program that runs alone.
 *
 * The overlay (native/hw_overlay.c) reads and writes the program's Wine settings (GRAPHICS, EXECUTION MODE, DLL
 * OVERRIDES, SHARE SETTINGS) through a worker that polls its requests from a guest: Explorer's desktop runs it
 * (platform/ps4/pw_overlay_registry_guest.inc.c, tools/build-explorer-hw.py). A program the title starts alone (a PS4
 * Home tile, launch.txt, a 32-bit relaunch) has no Explorer, so the overlay's requests timed out ("NO ANSWER FROM THE
 * REGISTRY": Titan Quest alone, wow64native, 05.83). The process's ntdll loads this DLL once its static imports are
 * attached, unless the program is explorer.exe (tools/wine_steamstub_startup.py, tools/build-guest-hw.py): the same
 * worker, built here for both architectures (tools/build-pwregworker.py). The registry is the prefix's either way.
 * Its lines go through OutputDebugStringA (warn+debugstr, with traces). */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif

static void pw_log(const char *format, ...)
{
    char line[1024];
    va_list ap;

    va_start(ap, format);
    vsnprintf(line, sizeof(line), format, ap);
    va_end(ap);
    line[sizeof(line) - 1] = 0;
    OutputDebugStringA(line);
}
#define ERR(...) pw_log(__VA_ARGS__)
static const char *debugstr_a(const char *text) { return text ? text : "(null)"; }

/* the title's native side (native/hw_pad.c) through xinput1_3's Unix library, call 3, answered in place in the
 * 1024-byte profile buffer, as Explorer's orbis_native_call (tools/build-explorer-hw.py); loaded once */
static BOOL orbis_native_call(const char *request, char *reply, size_t size)
{
    typedef LONG (WINAPI *query_fn)(HANDLE, LPCVOID, ULONG, PVOID, SIZE_T, SIZE_T *);
    typedef LONG (WINAPI *dispatch_fn)(UINT64, unsigned int, void *);
    struct { USHORT Length, MaximumLength; WCHAR *Buffer; } name = { 18, 20, (WCHAR *)L"xinput1_3" };
    struct { char exe[1024]; UINT32 load; } params;
    static void **dispatcher;
    static UINT64 library[2];
    static LONG state;  /* 0 not tried, 1 ready, 2 no library */

    if (!state)
    {
        HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        query_fn query = ntdll ? (query_fn)(void *)GetProcAddress(ntdll, "NtQueryVirtualMemory") : NULL;
        void **export = ntdll ? (void **)(void *)GetProcAddress(ntdll, "__wine_unix_call_dispatcher") : NULL;
        UINT64 res[2] = {0};

        if (query && export && *export &&
            !query(GetCurrentProcess(), &name, 1002 /* MemoryWineLoadUnixLibByName */, res, sizeof(res), NULL))
        {
            library[0] = res[0];
            library[1] = res[1];
            dispatcher = export;
            InterlockedExchange(&state, 1);
        }
        else
        {
            InterlockedExchange(&state, 2);
            pw_log("PWOVERLAY registry worker alone: no pad library\n");
        }
    }
    if (state != 1) return FALSE;
    ZeroMemory(&params, sizeof(params));
    lstrcpynA(params.exe, request, sizeof(params.exe));
    if (((dispatch_fn)*dispatcher)(library[1], 3, &params)) return FALSE;
    params.exe[sizeof(params.exe) - 1] = 0;
    lstrcpynA(reply, params.exe, (int)size);
    return TRUE;
}

#include "../platform/ps4/pw_overlay_registry_guest.inc.c"

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(instance);
        orbis_overlay_registry_start();
    }
    return TRUE;
}
