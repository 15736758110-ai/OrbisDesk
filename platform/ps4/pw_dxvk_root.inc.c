/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* Resolve the real process's selection before the loader can reuse a basename.
 * Shared-world guests retain their existing DLL policy. An exclusive launch
 * starts a new Wine process and reads the profile before resolving imports. */
static WCHAR pw_dxvk_exe[64];

static BOOL pw_root_dxvk_alternate(void)
{
    const UNICODE_STRING *image;
    const WCHAR *base, *end, *cursor;
    WCHAR key[72];
    char *data, *line;
    UNICODE_STRING path = RTL_CONSTANT_STRING( L"\\??\\C:\\orbis\\overlay.ini" );
    OBJECT_ATTRIBUTES attr;
    IO_STATUS_BLOCK io;
    HANDLE file;
    static int selected = -1;
    SIZE_T i, length;

    if (selected >= 0) return selected;
    if (!NtCurrentTeb()->Peb->ProcessParameters) return FALSE;
    image = &NtCurrentTeb()->Peb->ProcessParameters->ImagePathName;
    if (!image->Buffer || !image->Length) return FALSE;
    base = image->Buffer;
    end = base + image->Length / sizeof(WCHAR);
    for (cursor = base; cursor < end; ++cursor)
        if (*cursor == '\\' || *cursor == '/') base = cursor + 1;
    length = end - base;
    selected = 0;
    if (length < 5 || length >= 64 || (length == 12 && !wcsnicmp( base, L"explorer.exe", 12 ))) return FALSE;
    memcpy( pw_dxvk_exe, base, length * sizeof(WCHAR) );
    memcpy( key, L"dxvk.", 5 * sizeof(WCHAR) );
    memcpy( key + 5, base, length * sizeof(WCHAR) );
    length += 5;

    InitializeObjectAttributes( &attr, &path, OBJ_CASE_INSENSITIVE, NULL, NULL );
    if (NtOpenFile( &file, FILE_READ_DATA | SYNCHRONIZE, &attr, &io,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE )) return FALSE;
    if ((data = RtlAllocateHeap( GetProcessHeap(), 0, 65537 )))
    {
        if (!NtReadFile( file, NULL, NULL, NULL, &io, data, 65537, NULL, NULL ) && io.Information < 65537)
        {
            data[io.Information] = 0;
            for (line = data; *line;)
            {
                char *next = strchr( line, '\n' );
                char *limit = next ? next : line + strlen( line );
                if (limit > line && limit[-1] == '\r') --limit;
                if ((SIZE_T)(limit - line) == length + 6 && !memcmp( line + length, "=3.1.1", 6 ))
                {
                    for (i = 0; i < length; ++i)
                        if (RtlUpcaseUnicodeChar( (unsigned char)line[i] ) != RtlUpcaseUnicodeChar( key[i] )) break;
                    if (i == length) { selected = 1; break; }
                }
                if (!next) break;
                line = next + 1;
            }
        }
        RtlFreeHeap( GetProcessHeap(), 0, data );
    }
    NtClose( file );
    if (selected) ERR( "PWDXVK selected=3.1.1 image=%s scope=root-process\n", debugstr_us(image) );
    return selected;
}

static BOOL pw_dxvk_wine_override( const WCHAR *dll )
{
    WCHAR path[128], dll_key[16];
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES attr;
    HANDLE user, key;
    ULONG required;
    WCHAR *data;
    SIZE_T length;
    BOOL builtin = FALSE;
    ULONG buffer[32];
    KEY_VALUE_PARTIAL_INFORMATION *info = (void *)buffer;

    if (RtlOpenCurrentUser( KEY_READ, &user )) return FALSE;
    wcscpy( path, L"Software\\Wine\\AppDefaults\\" );
    wcscat( path, pw_dxvk_exe );
    wcscat( path, L"\\DllOverrides" );
    RtlInitUnicodeString( &name, path );
    InitializeObjectAttributes( &attr, &name, OBJ_CASE_INSENSITIVE, user, NULL );
    if (!NtOpenKey( &key, KEY_READ, &attr ))
    {
        wcscpy( dll_key, dll );
        dll_key[wcslen(dll) - 4] = 0;
        RtlInitUnicodeString( &name, dll_key );
        if (!NtQueryValueKey( key, &name, KeyValuePartialInformation, info, sizeof(buffer), &required ) &&
                info->Type == REG_SZ)
        {
            data = (WCHAR *)info->Data;
            for (length = 0; length < info->DataLength / sizeof(WCHAR) && data[length] &&
                    data[length] != ','; ++length) {}
            builtin = (length == 1 && !wcsnicmp( data, L"b", 1 )) ||
                      (length == 7 && !wcsnicmp( data, L"builtin", 7 ));
        }
        NtClose( key );
    }
    NtClose( user );
    return builtin;
}

static const WCHAR *pw_root_dxvk_path( const WCHAR *name )
{
#ifdef _WIN64
# define PW_DXVK_DIRECTORY L"C:\\windows\\system32\\orbis-dxvk-3.1.1\\"
#else
# define PW_DXVK_DIRECTORY L"C:\\windows\\syswow64\\orbis-dxvk-3.1.1\\"
#endif
    static const struct { const WCHAR *name, *path; } dlls[] =
    {
        { L"d3d8.dll", PW_DXVK_DIRECTORY L"d3d8.dll" },
        { L"d3d9.dll", PW_DXVK_DIRECTORY L"d3d9.dll" },
        { L"d3d10core.dll", PW_DXVK_DIRECTORY L"d3d10core.dll" },
        { L"d3d11.dll", PW_DXVK_DIRECTORY L"d3d11.dll" },
        { L"dxgi.dll", PW_DXVK_DIRECTORY L"dxgi.dll" },
        { L"dxvk_dxgi.dll", PW_DXVK_DIRECTORY L"dxgi.dll" },
    };
    UINT i;

    for (i = 0; i < ARRAY_SIZE(dlls); ++i)
        if (!wcsicmp( name, dlls[i].name ))
            return pw_root_dxvk_alternate() && !pw_dxvk_wine_override( dlls[i].name ) ? dlls[i].path : name;
    return name;
#undef PW_DXVK_DIRECTORY
}
