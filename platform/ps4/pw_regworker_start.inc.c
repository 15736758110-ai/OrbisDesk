/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* 05.84: ntdll's loader_init, once the process's static imports are attached and the loader lock is released: a
 * program that runs alone (a PS4 Home tile, launch.txt, a 32-bit relaunch) loads pwregworker.dll, the control
 * overlay's registry worker (native/pwregworker.c), which Explorer runs itself on the desktop. Not for Explorer, nor
 * for the 32-bit world's host (its guests belong to Explorer's desktop), nor on the 64-bit side of a WoW64 process
 * (its 32-bit ntdll loads the i386 DLL). A DLL that does not load costs the program nothing: only logged.
 * Included by tools/build-guest-hw.py and tools/wine_steamstub_startup.py. */
static BOOL ps4_regworker_image_is( const UNICODE_STRING *image, const WCHAR *tail )
{
    const size_t length = image->Buffer ? image->Length / sizeof(WCHAR) : 0, count = wcslen( tail );

    return length >= count && !wcsnicmp( image->Buffer + length - count, tail, count );
}

static void ps4_regworker_start(void)
{
    const UNICODE_STRING *image = &NtCurrentTeb()->Peb->ProcessParameters->ImagePathName;
    UNICODE_STRING name;
    HMODULE module;
    NTSTATUS status;

#ifdef _WIN64
    if (NtCurrentTeb()->WowTebOffset) return;
#endif
    if (ps4_regworker_image_is( image, L"\\explorer.exe" ) || ps4_regworker_image_is( image, L"\\orbis32host.exe" ))
        return;
    RtlInitUnicodeString( &name, L"pwregworker.dll" );
    status = LdrLoadDll( NULL, 0, &name, &module );
    if (status) ERR( "PWOVERLAY registry worker alone: pwregworker.dll not loaded, status %#lx\n", status );
}
