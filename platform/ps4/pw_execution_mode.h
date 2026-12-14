/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Shared PE-side execution profile identity. Include after Win32/NLS declarations. */
#ifndef PW_EXECUTION_MODE_H
#define PW_EXECUTION_MODE_H
#include <wchar.h>
/* PW_EXEC_TRANSLATOR: exclusive, and a 32-bit program runs with the prospero-win x86 translator (wowprospero.dll)
 * instead of wow64native.dll; explorer's 32-bit world shares one WoW64 backend, so only a relaunch can change it */
enum pw_execution_mode { PW_EXEC_AUTO, PW_EXEC_GUEST, PW_EXEC_SEPARATE, PW_EXEC_EXCLUSIVE, PW_EXEC_TRANSLATOR, PW_EXEC_COUNT };
static const WCHAR *pw_execution_names[] = {L"auto",L"guest",L"separate",L"exclusive",L"translator"};
static inline BOOL pw_execution_key(const WCHAR *exe,WCHAR *normalized,WCHAR *key)
{
    WCHAR full[MAX_PATH];DWORD length;unsigned i;ULONGLONG hash=0xcbf29ce484222325ULL;
    if(!exe || !(length=GetFullPathNameW(exe,MAX_PATH,full,NULL)) || length>=MAX_PATH)return FALSE;
    for(i=0;i<length;i++)if(full[i]=='/')full[i]='\\';
    if(!LCMapStringW(LOCALE_INVARIANT,LCMAP_LOWERCASE,full,-1,normalized,MAX_PATH))return FALSE;
    for(i=0;normalized[i];i++){hash^=normalized[i];hash*=0x100000001b3ULL;}
    swprintf(key,MAX_PATH+64,L"Software\\OrbisDesk\\Execution\\%016llx",hash);
    return TRUE;
}
static inline enum pw_execution_mode pw_execution_parse(const WCHAR *value)
{
    unsigned i;for(i=0;value && i<PW_EXEC_COUNT;i++)if(!wcsicmp(value,pw_execution_names[i]))return (enum pw_execution_mode)i;
    return PW_EXEC_AUTO;
}
static inline BOOL pw_execution_retired_seed(const WCHAR *name)
{
    return !wcsicmp(name,L"d3d11test64.exe") || !wcsicmp(name,L"d3d11tests64.exe");
}
#endif
