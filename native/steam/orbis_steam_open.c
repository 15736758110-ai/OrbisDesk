/* SPDX-License-Identifier: GPL-3.0-or-later */
/* C:\orbis\steam-open.exe: "Open Steam Client" in OrbisDesk's Start menu and on its Desktop. A 64-bit
 * guest that asks the title's native side to open the Steam client (native/steam/steam_client.cpp,
 * pw_hw_steam_open), through the same channel kernelbase's overlay closer uses (tools/build-guest-hw.py
 * ps4_overlay_call, W239): xinput1_3's Unix library, call 3 (unix_pad_profile), whose 1024-byte profile buffer
 * native/hw_pad.c reads as a request ("<steam-open>") and answers in place ("opened", "busy",
 * "error ..."). The client then takes the screen and the pad until it exits; this program ends at once.
 *
 * "steam-open.exe --register <app>" (2026-11-25), run by the Steam client when it opens and right before Play:
 * the prefix's Steam registration points at OrbisDesk again. A game's own Steam emulator (a repack's
 * ColdClient-style launcher) writes itself there as Steam, and Steam-aware programs opened later went to it
 * (hardware: AC2's SteamStub opened GTA IV's repack launcher through steam://, then loaded its steamclient.dll).
 * OrbisDesk has no Windows Steam client: its client is native. So this program is Steam's executable and the
 * steam:// handler (a URL opens the client), and ActiveProcess says Steam is not running (no pid, no client
 * DLL) instead of naming someone else's. It also clears the Steam variables a game's emulator left in this
 * environment. What it found and did goes to Z:\orbisdesk\steam\registry-owner.txt for the client's log.
 *
 * Built by tools/build-steam-hosted.py with x86_64-w64-mingw32-gcc. */
#include <windows.h>
#include <winternl.h>
#include <tlhelp32.h>

#include <errno.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "steam_computer_name.h"

#include "../../platform/ps4/pw_shell_open.h"  /* the launch requests' environment line */
#include "../../platform/ps4/pw_execution_mode.h"

#define PW_ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

/* Wine's MemoryWineLoadUnixLibByName (include/winternl.h), and the pad profile call's parameters
 * (tools/build-xinput-hw.py, struct xinput_profile_params) */
#define MEMORY_WINE_LOAD_UNIX_LIB_BY_NAME 1002
struct pad_profile_params {
    char exe[1024];  /* the 1024-byte xinput profile buffer */
    UINT32 load;
};
typedef NTSTATUS(WINAPI *unix_call_dispatcher)(UINT64 handle, unsigned int code, void *args);
NTSTATUS WINAPI NtQueryVirtualMemory(HANDLE process, LPCVOID address, ULONG klass, PVOID buffer, SIZE_T length,
                                     SIZE_T *result);

/* A request to the title's native side (native/hw_pad.c): `request` in, its answer (at most 1023 bytes) out. 0 when it
 * answered; 1 when the native side can't be reached here; 2 when the call failed. */
static int native_request(const char *request, char *answer, size_t size)
{
    UNICODE_STRING name;
    RtlInitUnicodeString(&name, L"xinput1_3");
    UINT64 result[2] = {0};
    void **dispatcher = (void **)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "__wine_unix_call_dispatcher");
    const NTSTATUS status = NtQueryVirtualMemory(GetCurrentProcess(), &name, MEMORY_WINE_LOAD_UNIX_LIB_BY_NAME, result,
                                                 sizeof(result), NULL);
    answer[0] = 0;
    if (status || !dispatcher || !*dispatcher) return 1;
    struct pad_profile_params params;
    memset(&params, 0, sizeof(params));
    lstrcpynA(params.exe, request, sizeof(params.exe));
    if (((unix_call_dispatcher)*dispatcher)(result[1], 3, &params)) return 2;
    params.exe[sizeof(params.exe) - 1] = 0;
    lstrcpynA(answer, params.exe, (int)size);
    return 0;
}

#define OWN_EXE L"C:\\orbis\\steam-open.exe"
#define OWN_DIR L"C:\\orbis\\steam"
#define RESULT_FILE L"Z:\\orbisdesk\\steam\\registry-owner.txt"

/* a string value, "" when absent */
static void read_string(HKEY root, const WCHAR *path, const WCHAR *name, WCHAR *out, DWORD chars)
{
    HKEY key;
    DWORD type = 0, size = (chars - 1) * sizeof(WCHAR);
    out[0] = 0;
    if (RegOpenKeyExW(root, path, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key)) return;
    if (RegQueryValueExW(key, name, NULL, &type, (BYTE *)out, &size) || (type != REG_SZ && type != REG_EXPAND_SZ))
        out[0] = 0;
    else
        out[size / sizeof(WCHAR)] = 0;
    RegCloseKey(key);
}

static int set_string(HKEY root, const WCHAR *path, const WCHAR *name, const WCHAR *value)
{
    HKEY key;
    if (RegCreateKeyExW(root, path, 0, NULL, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, NULL, &key, NULL)) return 0;
    const LONG rc = RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)value, (DWORD)((wcslen(value) + 1) * sizeof(WCHAR)));
    RegCloseKey(key);
    return rc == ERROR_SUCCESS;
}

static int set_dword(HKEY root, const WCHAR *path, const WCHAR *name, DWORD value)
{
    HKEY key;
    if (RegCreateKeyExW(root, path, 0, NULL, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, NULL, &key, NULL)) return 0;
    const LONG rc = RegSetValueExW(key, name, 0, REG_DWORD, (const BYTE *)&value, sizeof(value));
    RegCloseKey(key);
    return rc == ERROR_SUCCESS;
}

/* A clean install's optional Z: title sidecar (native/steam/steam_install.cpp). Keep the grammar
 * deliberately small: only value writes, and validate the entire file before changing Wine's
 * registry. This is an OrbisDesk seed format, not an arbitrary .reg script. */
#define SEED_MAX_BYTES (64 * 1024)
#define SEED_MAX_VALUES 192  /* each HKLM value is written to both views: a GOG game has Galaxy's key (11) plus its scripts' */
struct seed_value {
    HKEY hive;
    REGSAM view;
    WCHAR key[512];
    WCHAR name[256];
    WCHAR text[2048];
    DWORD type;
    DWORD number;
};

static char *seed_trim(char *text)
{
    while (*text == ' ' || *text == '\t') ++text;
    size_t n = strlen(text);
    while (n && (text[n - 1] == ' ' || text[n - 1] == '\t' || text[n - 1] == '\r')) text[--n] = 0;
    return text;
}

static int seed_wide(const char *text, WCHAR *out, int chars)
{
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, out, chars) != 0;
}

static int seed_quoted(char **cursor, char *out, size_t size)
{
    char *p = *cursor;
    size_t n = 0;
    if (*p++ != '"') return 0;
    while (*p && *p != '"') {
        char c = *p++;
        if (c == '\\') {
            c = *p++;
            if (c == 'n') c = '\n';
            else if (c == 'r') c = '\r';
            else if (c == 't') c = '\t';
            else if (c != '\\' && c != '"') return 0;
        }
        if (!c || n + 1 >= size) return 0;
        out[n++] = c;
    }
    if (*p++ != '"') return 0;
    out[n] = 0;
    *cursor = p;
    return 1;
}

static int seed_parse(const WCHAR *path, struct seed_value values[SEED_MAX_VALUES], size_t *count, DWORD *bad_line)
{
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return (int)GetLastError();
    static char bytes[SEED_MAX_BYTES + 1];  /* static, not 64 KB of stack */
    DWORD got = 0;
    const BOOL read_ok = ReadFile(file, bytes, sizeof(bytes) - 1, &got, NULL);
    const DWORD read_error = read_ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(file);
    if (!read_ok) return (int)read_error;
    if (got == 0 || got >= SEED_MAX_BYTES) return ERROR_INVALID_DATA;
    bytes[got] = 0;
    char *line = bytes;
    if (got >= 3 && (unsigned char)bytes[0] == 0xef && (unsigned char)bytes[1] == 0xbb && (unsigned char)bytes[2] == 0xbf)
        line += 3;
    WCHAR current_key[512] = {0};
    HKEY current_hive = NULL;
    REGSAM current_view = KEY_WOW64_64KEY;
    *count = 0;
    DWORD number = 0;
    while (line && *line) {
        ++number;
        char *next = strchr(line, '\n');
        if (next) *next++ = 0;
        char *p = seed_trim(line);
        if (!*p || *p == ';' || *p == '#') { line = next; continue; }
        if (*p == '[') {
            char *end = strchr(p, ']');
            if (!end || end[1]) { *bad_line = number; return ERROR_INVALID_DATA; }
            *end = 0;
            p++;
            char *slash = strchr(p, '\\');
            if (!slash || !slash[1]) { *bad_line = number; return ERROR_INVALID_DATA; }
            *slash++ = 0;
            current_view = KEY_WOW64_64KEY;
            if (!strcmp(p, "HKCU")) current_hive = HKEY_CURRENT_USER;
            else if (!strcmp(p, "HKLM")) current_hive = HKEY_LOCAL_MACHINE;
            else if (!strcmp(p, "HKCU32")) current_hive = HKEY_CURRENT_USER, current_view = KEY_WOW64_32KEY;
            else if (!strcmp(p, "HKLM32")) current_hive = HKEY_LOCAL_MACHINE, current_view = KEY_WOW64_32KEY;
            else { *bad_line = number; return ERROR_INVALID_DATA; }
            if (!seed_wide(slash, current_key, (int)(sizeof(current_key) / sizeof(WCHAR)))) {
                *bad_line = number; return ERROR_INVALID_DATA;
            }
        } else {
            if (!current_hive || *count >= SEED_MAX_VALUES) { *bad_line = number; return ERROR_INVALID_DATA; }
            struct seed_value *value = &values[(*count)];
            memset(value, 0, sizeof(*value));
            value->hive = current_hive;
            value->view = current_view;
            memcpy(value->key, current_key, sizeof(current_key));
            char name[512], text[4096];
            p = seed_trim(line);
            if (!seed_quoted(&p, name, sizeof(name)) || !name[0] || *p++ != '=' || !seed_wide(name, value->name, 256)) {
                *bad_line = number; return ERROR_INVALID_DATA;
            }
            if (!strncmp(p, "string:", 7)) {
                p = seed_trim(p + 7);
                if (!seed_quoted(&p, text, sizeof(text)) || *seed_trim(p) || !seed_wide(text, value->text, 2048)) {
                    *bad_line = number; return ERROR_INVALID_DATA;
                }
                value->type = REG_SZ;
            } else if (!strncmp(p, "dword:", 6)) {
                char *end = NULL;
                unsigned long parsed;
                p = seed_trim(p + 6);
                if (*p == '-' || *p == '+') { *bad_line = number; return ERROR_INVALID_DATA; }
                errno = 0;
                if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) parsed = strtoul(p, &end, 16);
                else parsed = strtoul(p, &end, 10);
                if (end == p || errno == ERANGE || *seed_trim(end) || parsed > 0xffffffffUL) {
                    *bad_line = number; return ERROR_INVALID_DATA;
                }
                value->type = REG_DWORD;
                value->number = (DWORD)parsed;
            } else { *bad_line = number; return ERROR_INVALID_DATA; }
            ++*count;
        }
        line = next;
    }
    *bad_line = number;
    return *count ? ERROR_SUCCESS : ERROR_INVALID_DATA;
}

static int seed_write_state(const WCHAR *path, const char *state)
{
    HANDLE file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    DWORD wrote = 0;
    const DWORD size = (DWORD)strlen(state);
    const BOOL ok = WriteFile(file, state, size, &wrote, NULL) && wrote == size && FlushFileBuffers(file);
    CloseHandle(file);
    return ok;
}

/* The prefix a seed was applied to: a random id kept inside the Wine prefix (/data/wine-prefix), so a new prefix (a
 * clean OrbisDesk install, its data deleted) has another one and applies the game's seed again, while an update keeps
 * it. The state beside the game reads "applied <id>"; Big Picture reads the same file (RegistrySeedPrefixId). */
#define SEED_PREFIX_ID_PATH L"Z:\\wine-prefix\\orbisdesk-registry-seed.id"
static int seed_prefix_id(char id[24], int create)
{
    HANDLE file = CreateFileW(SEED_PREFIX_ID_PATH, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    if (file != INVALID_HANDLE_VALUE) {
        char text[24] = {0};
        DWORD got = 0;
        ReadFile(file, text, 16, &got, NULL);
        CloseHandle(file);
        if (got == 16 && strspn(text, "0123456789abcdef") == 16) { memcpy(id, text, 17); return 1; }
    }
    if (!create) return 0;
    LARGE_INTEGER counter;
    FILETIME now;
    QueryPerformanceCounter(&counter);
    GetSystemTimeAsFileTime(&now);
    unsigned long long mix = (unsigned long long)counter.QuadPart ^
                             ((unsigned long long)now.dwHighDateTime << 32 | now.dwLowDateTime) ^
                             ((unsigned long long)GetCurrentProcessId() << 40) ^ (unsigned long long)(ULONG_PTR)&counter;
    mix ^= mix >> 33; mix *= 0xff51afd7ed558ccdULL; mix ^= mix >> 33; mix *= 0xc4ceb9fe1a85ec53ULL; mix ^= mix >> 33;
    snprintf(id, 24, "%08lx%08lx", (unsigned long)(mix >> 32), (unsigned long)(mix & 0xffffffffUL));
    return seed_write_state(SEED_PREFIX_ID_PATH, id);
}

/* nothing to import: applied to this prefix, or a seed that never imports (none, legacy) */
static int seed_state_done(const char *state)
{
    char id[24];
    if (!strcmp(state, "none\n") || !strcmp(state, "legacy\n")) return 1;
    if (strncmp(state, "applied ", 8) || !seed_prefix_id(id, 0)) return 0;
    return !strncmp(state + 8, id, 16) && !strcmp(state + 24, "\n");
}

/* A seed applied to this prefix whose values went missing since (GOG Diablo, 2026-12-14: an older package's install
 * rebuilt system.reg without the keys made on the console, and its launcher found no GOG.com\Games key): each value
 * the registry no longer has is written again. Values still there stay as they are, so what the game changed since
 * (Diablo's volume) is kept. Nothing is reported as a failure: the game starts as it would have. */
static void restore_missing_seed_values(const WCHAR *seed_path)
{
    static struct seed_value values[SEED_MAX_VALUES]; size_t count = 0; DWORD bad_line = 0;
    if (seed_parse(seed_path, values, &count, &bad_line)) return;
    unsigned restored = 0, failed = 0; int touched_user = 0, touched_machine = 0;
    for (size_t i = 0; i < count; ++i) {
        struct seed_value *value = &values[i]; HKEY key;
        if (!RegOpenKeyExW(value->hive, value->key, 0, KEY_QUERY_VALUE | value->view, &key)) {
            const LONG query = RegQueryValueExW(key, value->name, NULL, NULL, NULL, NULL);
            RegCloseKey(key);
            if (query != ERROR_FILE_NOT_FOUND) continue;
        }
        LONG rc = RegCreateKeyExW(value->hive, value->key, 0, NULL, 0, KEY_SET_VALUE | value->view, NULL, &key, NULL);
        if (!rc) {
            const BYTE *data = value->type == REG_SZ ? (const BYTE *)value->text : (const BYTE *)&value->number;
            DWORD size = value->type == REG_SZ ? (DWORD)((wcslen(value->text) + 1) * sizeof(WCHAR)) : sizeof(DWORD);
            rc = RegSetValueExW(key, value->name, 0, value->type, data, size);
            RegCloseKey(key);
        }
        if (rc) { failed++; continue; }
        restored++;
        if (value->hive == HKEY_CURRENT_USER) touched_user = 1; else touched_machine = 1;
    }
    if (touched_user) RegFlushKey(HKEY_CURRENT_USER);
    if (touched_machine) RegFlushKey(HKEY_LOCAL_MACHINE);
    if (!restored && !failed) return;
    char line[128];
    snprintf(line, sizeof(line), "PWSTEAM registry_seed restored values=%u failed=%u of %u\n", restored, failed,
             (unsigned)count);
    DWORD wrote = 0; HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    if (err && err != INVALID_HANDLE_VALUE) WriteFile(err, line, (DWORD)strlen(line), &wrote, NULL);
}

static int apply_registry_seed(const WCHAR *seed_path, const WCHAR *state_path, char *failure, size_t failure_size)
{
    HANDLE state_file = CreateFileW(state_path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (state_file == INVALID_HANDLE_VALUE) { lstrcpynA(failure, "THE TITLE SEED STATE COULD NOT BE READ.", (int)failure_size); return 0; }
    char state[32] = {0}; DWORD got = 0;
    ReadFile(state_file, state, sizeof(state) - 1, &got, NULL); CloseHandle(state_file);
    if (seed_state_done(state)) {
        if (!strncmp(state, "applied ", 8)) restore_missing_seed_values(seed_path);
        return 1;
    }
    /* a failed seed is read again on every Play, so fixing the file is enough to retry it; one applied to another
     * prefix is applied again */
    if (strcmp(state, "pending\n") && strcmp(state, "failed\n") && strncmp(state, "applied", 7)) {
        lstrcpynA(failure, "THE TITLE SEED STATE IS NOT VALID.", (int)failure_size);
        return 0;
    }
    /* static, not on the stack: 64 values of about 5.6 KB (steam-open applies one seed per process) */
    static struct seed_value values[SEED_MAX_VALUES]; size_t count = 0; DWORD bad_line = 0;
    DWORD error = (DWORD)seed_parse(seed_path, values, &count, &bad_line);
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
        if (!seed_write_state(state_path, "none\n")) { lstrcpynA(failure, "THE TITLE SEED STATE COULD NOT BE SAVED.", (int)failure_size); return 0; }
        return 1;
    }
    if (error) {
        snprintf(failure, failure_size, "REGISTRY SEED IS INVALID (LINE %lu, ERROR %lu).", bad_line, error);
        seed_write_state(state_path, "failed\n");
        return 0;
    }
    int touched_user = 0, touched_machine = 0;
    for (size_t i = 0; i < count; ++i) {
        struct seed_value *value = &values[i]; HKEY key;
        LONG rc = RegCreateKeyExW(value->hive, value->key, 0, NULL, 0, KEY_SET_VALUE | value->view, NULL, &key, NULL);
        if (!rc) {
            const BYTE *data = value->type == REG_SZ ? (const BYTE *)value->text : (const BYTE *)&value->number;
            DWORD size = value->type == REG_SZ ? (DWORD)((wcslen(value->text) + 1) * sizeof(WCHAR)) : sizeof(DWORD);
            rc = RegSetValueExW(key, value->name, 0, value->type, data, size);
            RegCloseKey(key);
        }
        if (rc) {
            snprintf(failure, failure_size, "REGISTRY SEED VALUE %u FAILED (ERROR %ld).", (unsigned)(i + 1), rc);
            seed_write_state(state_path, "failed\n");
            return 0;
        }
        if (value->hive == HKEY_CURRENT_USER) touched_user = 1; else touched_machine = 1;
    }
    if ((touched_user && RegFlushKey(HKEY_CURRENT_USER)) || (touched_machine && RegFlushKey(HKEY_LOCAL_MACHINE))) {
        lstrcpynA(failure, "THE REGISTRY SEED COULD NOT BE FLUSHED TO THE PREFIX.", (int)failure_size);
        seed_write_state(state_path, "failed\n");
        return 0;
    }
    char prefix_id[24], applied[40];
    if (!seed_prefix_id(prefix_id, 1)) {
        lstrcpynA(failure, "THE REGISTRY WAS UPDATED, BUT ITS PREFIX ID COULD NOT BE SAVED.", (int)failure_size);
        return 0;
    }
    snprintf(applied, sizeof(applied), "applied %s\n", prefix_id);
    if (!seed_write_state(state_path, applied)) {
        lstrcpynA(failure, "THE REGISTRY WAS UPDATED, BUT ITS TITLE STATE COULD NOT BE SAVED.", (int)failure_size);
        return 0;
    }
    char line[128];
    snprintf(line, sizeof(line), "PWSTEAM registry_seed applied values=%u\n", (unsigned)count);
    DWORD wrote = 0; HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    if (err && err != INVALID_HANDLE_VALUE) WriteFile(err, line, (DWORD)strlen(line), &wrote, NULL);
    HANDLE log = CreateFileW(L"Z:\\orbisdesk\\steam\\registry-seed.txt", GENERIC_WRITE, FILE_SHARE_READ, NULL,
                             CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (log != INVALID_HANDLE_VALUE) {
        WriteFile(log, line, (DWORD)strlen(line), &wrote, NULL);
        CloseHandle(log);
    }
    return 1;
}

static void report_seed_failure(unsigned long app, const char *failure)
{
    char line[384];
    const int n = snprintf(line, sizeof(line), "PWSTEAM registry_seed failed app=%lu reason=%s\n", app,
                           failure && failure[0] ? failure : "unknown");
    if (n <= 0) return;
    DWORD wrote = 0;
    HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    if (err && err != INVALID_HANDLE_VALUE) WriteFile(err, line, (DWORD)n, &wrote, NULL);
    HANDLE file = CreateFileW(L"Z:\\orbisdesk\\steam\\registry-seed.txt", GENERIC_WRITE, FILE_SHARE_READ, NULL,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file != INVALID_HANDLE_VALUE) {
        WriteFile(file, line, (DWORD)n, &wrote, NULL);
        CloseHandle(file);
    }
}

/* An imported game's plan from its PS4 Home tile (native/home_link.h hl_plan_text) carries no seed lines: the
 * registry.seed in the game's directory, armed as Big Picture's Play arms it (PrepareNonSteamRegistrySeed: no state
 * yet is pending; applied, none and legacy are done). Steam installs always have their plan's own lines. */
static void imported_seed_paths(unsigned long app, const char *directory, char *seed, size_t seed_size, char *state,
                                size_t state_size)
{
    char seed_path[MAX_PATH * 3], state_path[MAX_PATH * 3], current[32] = {0};
    WCHAR wide_seed[MAX_PATH * 3], wide_state[MAX_PATH * 3];
    if (!(app & 0x80000000UL) || !directory[0] || seed[0] || state[0]) return;
    const size_t length = strlen(directory);
    const char *separator = directory[length - 1] == '\\' ? "" : "\\";
    int n = snprintf(seed_path, sizeof(seed_path), "%s%sregistry.seed", directory, separator);
    if (n < 0 || (size_t)n >= sizeof(seed_path) || (size_t)n >= seed_size) return;
    n = snprintf(state_path, sizeof(state_path), "%s.state", seed_path);
    if (n < 0 || (size_t)n >= sizeof(state_path) || (size_t)n >= state_size) return;
    if (!MultiByteToWideChar(CP_UTF8, 0, seed_path, -1, wide_seed, MAX_PATH * 3) ||
        !MultiByteToWideChar(CP_UTF8, 0, state_path, -1, wide_state, MAX_PATH * 3) ||
        GetFileAttributesW(wide_seed) == INVALID_FILE_ATTRIBUTES)
        return;
    HANDLE file = CreateFileW(wide_state, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        seed_write_state(wide_state, "pending\n");  /* if it fails, apply_registry_seed reports the unreadable state */
    } else {
        DWORD got = 0;
        ReadFile(file, current, sizeof(current) - 1, &got, NULL);
        CloseHandle(file);
        if (seed_state_done(current)) return;
    }
    memcpy(seed, seed_path, strlen(seed_path) + 1);
    memcpy(state, state_path, strlen(state_path) + 1);
}

/* The official Valve client host must live in OrbisDesk's tested headless child process. The host
 * is named steam.exe when installed, so Wine's per-image execution profile selects the helper path
 * already exercised by the separate-process probes. */
static int prepare_steam_host(void)
{
    const int ok = set_string(HKEY_CURRENT_USER, L"Software\\Wine\\AppDefaults\\steam.exe",
                              L"OrbisExecutionMode", L"separate");
    const LONG flushed = RegFlushKey(HKEY_CURRENT_USER);
    return ok && flushed == ERROR_SUCCESS ? 0 : 1;
}

static void delete_value(HKEY root, const WCHAR *path, const WCHAR *name)
{
    HKEY key;
    if (RegOpenKeyExW(root, path, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, &key)) return;
    RegDeleteValueW(key, name);
    RegCloseKey(key);
}

/* Ubisoft's launcher (2026-12-03): a game that needs Ubisoft Connect finds it through
 * HKLM\SOFTWARE\Ubisoft\Launcher InstallDir and loads <InstallDir>\ubiorbitapi_r2.dll or uplay_r1.dll from there.
 * For the games below the key names OrbisDesk's offline stand-ins in C:\orbis\ubisoft (native/ubisoft,
 * docs/UBISOFT_STANDIN.md); for any other game, and with no game (app 0), the key is taken out again if it names
 * them, so a game that carries Ubisoft's loader but starts without the launcher finds none, as before. A real Ubisoft
 * Connect's key is left alone except for the listed games. Both registry views: 32-bit games read Wow6432Node. */
#define UBISOFT_DIR L"C:\\orbis\\ubisoft\\"
static const unsigned long ubisoft_games[] = {
    33230,   /* Assassin's Creed II: ubiorbitapi_r2.dll */
    220240,  /* Far Cry 3: uplay_r1.dll */
    233270,  /* Far Cry 3 Blood Dragon: uplay_r1.dll */
};

static const char *register_ubisoft(unsigned long app)
{
    static const WCHAR *const keys[] = {L"Software\\Ubisoft\\Launcher", L"Software\\Wow6432Node\\Ubisoft\\Launcher"};
    int listed = 0;
    for (size_t i = 0; i < sizeof(ubisoft_games) / sizeof(ubisoft_games[0]); ++i)
        if (ubisoft_games[i] == app) listed = 1;
    if (listed && GetFileAttributesW(UBISOFT_DIR L"ubiorbitapi_r2.dll") == INVALID_FILE_ATTRIBUTES) return "missing";
    int ok = 1, cleared = 0;
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) {
        if (listed) {
            ok &= set_string(HKEY_LOCAL_MACHINE, keys[i], L"InstallDir", UBISOFT_DIR);
            continue;
        }
        WCHAR dir[MAX_PATH];
        dir[0] = 0;
        read_string(HKEY_LOCAL_MACHINE, keys[i], L"InstallDir", dir, MAX_PATH);
        if (!_wcsicmp(dir, UBISOFT_DIR)) {
            delete_value(HKEY_LOCAL_MACHINE, keys[i], L"InstallDir");
            cleared++;
        }
    }
    return listed ? (ok ? "standin" : "failed") : cleared ? "cleared" : "none";
}

/* "steam-open.exe --ubisoft <app>": only the Ubisoft key, before a Valve Steam (Online) game, whose Steam registration
 * stays as the Valve host wrote it */
static int register_ubisoft_only(const char *args)
{
    const unsigned long app = strtoul(args, NULL, 10);
    const char *ubisoft = register_ubisoft(app);
    const LONG flushed = RegFlushKey(HKEY_LOCAL_MACHINE);
    char line[128];
    const int n = snprintf(line, sizeof(line), "owner=host app=%lu ubisoft=%s flushed=%d\n", app, ubisoft,
                           flushed == ERROR_SUCCESS);
    HANDLE file = CreateFileW(RESULT_FILE, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file != INVALID_HANDLE_VALUE) {
        DWORD wrote = 0;
        WriteFile(file, line, (DWORD)(n > 0 ? n : 0), &wrote, NULL);
        CloseHandle(file);
    }
    return !strcmp(ubisoft, "failed") || !strcmp(ubisoft, "missing");
}

/* "none", "orbisdesk" or "other": who a value named as Steam */
static const char *owner_of(const WCHAR *value)
{
    if (!value[0]) return "none";
    return wcsstr(value, L"orbis\\steam") ? "orbisdesk" : "other";
}

static int register_steam(const char *args)
{
    const unsigned long app = strtoul(args, NULL, 10);
    static const WCHAR steam_key[] = L"Software\\Valve\\Steam";
    static const WCHAR process_key[] = L"Software\\Valve\\Steam\\ActiveProcess";
    WCHAR exe[MAX_PATH], dll[MAX_PATH], dll64[MAX_PATH], url[MAX_PATH * 2];
    read_string(HKEY_CURRENT_USER, steam_key, L"SteamExe", exe, MAX_PATH);
    read_string(HKEY_CURRENT_USER, process_key, L"SteamClientDll", dll, MAX_PATH);
    read_string(HKEY_CURRENT_USER, process_key, L"SteamClientDll64", dll64, MAX_PATH);
    read_string(HKEY_CLASSES_ROOT, L"steam\\shell\\open\\command", NULL, url, MAX_PATH * 2);
    const char *exe_owner = owner_of(exe), *url_owner = owner_of(url);
    const char *dll_owner = dll[0] || dll64[0] ? "other" : "none";

    int ok = 1;
    /* Steam's own keys (HKCU), naming OrbisDesk's pieces */
    ok &= set_string(HKEY_CURRENT_USER, steam_key, L"SteamExe", OWN_EXE);
    ok &= set_string(HKEY_CURRENT_USER, steam_key, L"SteamPath", OWN_DIR);
    ok &= set_dword(HKEY_CURRENT_USER, steam_key, L"RunningAppID", (DWORD)app);
    /* no Windows Steam client runs here: no pid, no client DLL */
    ok &= set_dword(HKEY_CURRENT_USER, process_key, L"pid", 0);
    ok &= set_dword(HKEY_CURRENT_USER, process_key, L"ActiveUser", 0);
    delete_value(HKEY_CURRENT_USER, process_key, L"SteamClientDll");
    delete_value(HKEY_CURRENT_USER, process_key, L"SteamClientDll64");
    /* where Steam is installed, for 64- and 32-bit readers */
    ok &= set_string(HKEY_LOCAL_MACHINE, L"Software\\Valve\\Steam", L"InstallPath", OWN_DIR);
    ok &= set_string(HKEY_LOCAL_MACHINE, L"Software\\Wow6432Node\\Valve\\Steam", L"InstallPath", OWN_DIR);
    /* steam:// opens OrbisDesk's client; the user's own Classes would override the machine's, so both */
    static const WCHAR command[] = L"\"" OWN_EXE L"\" \"%1\"";
    for (int i = 0; i < 2; ++i) {
        const HKEY hive = i ? HKEY_CURRENT_USER : HKEY_LOCAL_MACHINE;
        ok &= set_string(hive, L"Software\\Classes\\steam", NULL, L"URL:Steam Protocol");
        ok &= set_string(hive, L"Software\\Classes\\steam", L"URL Protocol", L"");
        ok &= set_string(hive, L"Software\\Classes\\steam\\DefaultIcon", NULL, OWN_EXE);
        ok &= set_string(hive, L"Software\\Classes\\steam\\shell\\open\\command", NULL, command);
    }
    /* the variables a game's emulator set: shared by the programs this desktop starts, so they are cleared here */
    static const WCHAR *const variables[] = {L"SteamAppId", L"SteamGameId", L"SteamOverlayGameId", L"SteamUser",
                                             L"SteamClientLaunch", L"SteamEnv"};
    int cleared = 0;
    for (size_t i = 0; i < sizeof(variables) / sizeof(variables[0]); ++i) {
        WCHAR value[8];
        SetLastError(0);
        if (GetEnvironmentVariableW(variables[i], value, 8) || GetLastError() != ERROR_ENVVAR_NOT_FOUND) {
            SetEnvironmentVariableW(variables[i], NULL);
            ++cleared;
        }
    }

    const char *ubisoft = register_ubisoft(app);

    /* Written to disk now (hardware 2026-11-26): a launcher in the separate process (Rockstar's, for GTA IV) runs
     * its own Wine, which reads the prefix's registry files when it starts; until this title's server saved them,
     * it still found another copy's emulator as Steam (ActiveProcess's SteamClientDll) and loaded it. On the
     * console flush_key writes the changed branches at once (tools/build-wine-delete-server.py, W190). */
    const LONG flushed_user = RegFlushKey(HKEY_CURRENT_USER), flushed_machine = RegFlushKey(HKEY_LOCAL_MACHINE);
    const int flushed = flushed_user == ERROR_SUCCESS && flushed_machine == ERROR_SUCCESS;

    /* for the client's log: owners and counts, never a path (it would name a game) */
    char line[256];
    const int n = snprintf(line, sizeof(line),
                           "owner=orbisdesk ok=%d app=%lu previous_exe=%s previous_client_dll=%s previous_url=%s "
                           "env_cleared=%d flushed=%d ubisoft=%s\n",
                           ok, app, exe_owner, dll_owner, url_owner, cleared, flushed, ubisoft);
    HANDLE file = CreateFileW(RESULT_FILE, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file != INVALID_HANDLE_VALUE) {
        DWORD wrote = 0;
        WriteFile(file, line, (DWORD)(n > 0 ? n : 0), &wrote, NULL);
        CloseHandle(file);
    }
    return ok ? 0 : 1;
}

/* "steam-open.exe --play <app>" (2026-11-26): a SteamStub game's Desktop and Start menu shortcut
 * (native/steam/steam_shortcut.cpp), and "steam-open.exe steam://run/<app>//<args>" or "steam://rungameid/<app>":
 * Steam's URL, which a game's launcher opens to have Steam start the game (hardware 2026-11-26: Rockstar's launcher
 * for GTA IV asks for steam://run/12210//-launchTitleInFolder "<folder>"). Both start what Play in the Steam client
 * would: the launch plan the client keeps for each installed game (native/steam/steam_bigpicture.inc.cpp,
 * RefreshLaunchPlan) names the program, its command line and folder, and whether gbe_fork's ColdClient loader takes
 * the game's ini; a URL's arguments go after the plan's. The registration goes to OrbisDesk first, as before Play.
 * The program is started here with CreateProcessW, the way Explorer starts a guest: not through Explorer's
 * title-launch request, whose single reply file a launcher in the separate process may be waiting on for this very
 * program. A plan that says the game can't start (SteamStub with full emulation off) is shown, and nothing starts.
 * What happened goes to Z:\orbisdesk\steam\url-run.txt and stderr, counts only: "PWSTEAM url run app=... args=...
 * plan=... launched=...". */
#define PLAN_DIR L"Z:\\orbisdesk\\steam\\launch\\"
#define COLDCLIENT_INI L"C:\\orbis\\steam\\coldclient\\ColdClientLoader.ini"
#define RUN_RESULT_FILE L"Z:\\orbisdesk\\steam\\url-run.txt"

static void show_utf8(const char *text, UINT icon)
{
    WCHAR wide[1024];
    if (!MultiByteToWideChar(CP_UTF8, 0, text, -1, wide, 1024)) lstrcpyW(wide, L"The game could not be started.");
    MessageBoxW(NULL, wide, L"OrbisDesk", MB_OK | icon);
}

/* the value of "key=" on its own line of the plan, "" when absent */
static void plan_value(const char *plan, const char *key, char *out, size_t size)
{
    const size_t length = strlen(key);
    out[0] = 0;
    for (const char *line = plan; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        if (strncmp(line, key, length) || line[length] != '=') continue;
        const char *value = line + length + 1;
        size_t n = 0;
        while (value[n] && value[n] != '\n' && value[n] != '\r' && n + 1 < size) ++n;
        memcpy(out, value, n);
        out[n] = 0;
        return;
    }
}

static void report_run(const char *how, unsigned long app, int args, const char *plan, int launched, DWORD error)
{
    char line[192];
    const int n = snprintf(line, sizeof(line), "PWSTEAM url run via=%s app=%lu args=%d plan=%s launched=%d error=%lu\n", how,
                           app, args, plan, launched, error);
    if (n <= 0) return;
    DWORD wrote = 0;
    HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    if (err && err != INVALID_HANDLE_VALUE) WriteFile(err, line, (DWORD)n, &wrote, NULL);
    HANDLE file = CreateFileW(RUN_RESULT_FILE, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file != INVALID_HANDLE_VALUE) {
        WriteFile(file, line, (DWORD)n, &wrote, NULL);
        CloseHandle(file);
    }
}

static HANDLE started_process;  /* the plan's process, kept by start_plan for --wait */
static int game_waited;         /* start_plan has waited for the game already (an Online plan) */
static DWORD launcher_process_id; /* excluded from the game-process count until its game exits */

/* A tile's start (--wait): this program is the title's main program and no Explorer runs, so it answers the launch
 * requests Explorer answers on the desktop (tools/patch-explorer-open.py, platform/ps4/pw_shell_open.h) while an
 * Online game is prepared and runs: Big Picture starts the Valve Steam host through them. */
static int serve_launches;
#define TITLE_LAUNCH_FILE L"Z:\\orbisdesk\\process-p014\\title-launch"
#define TITLE_LAUNCH_REPLY_FILE L"Z:\\orbisdesk\\process-p014\\title-launch-reply"

static void title_launch_reply(DWORD token, const char *what, DWORD value)
{
    char text[64];
    DWORD done = 0;
    const int n = snprintf(text, sizeof(text), "%lu %s %lu\n", token, what, value);
    HANDLE file = CreateFileW(TITLE_LAUNCH_REPLY_FILE, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL,
                              CREATE_ALWAYS, 0, NULL);
    if (file == INVALID_HANDLE_VALUE) return;
    if (n > 0) WriteFile(file, text, (DWORD)n, &done, NULL);
    CloseHandle(file);
}

struct title_launch_wait { HANDLE process, done; DWORD token; struct pw_launch_env_saved env; };

static DWORD WINAPI title_launch_waiter(void *arg)
{
    struct title_launch_wait *wait = arg;
    DWORD code = 0;
    WaitForSingleObject(wait->process, INFINITE);
    pw_launch_env_restore(&wait->env);  /* the request's variables stay while the program runs */
    if (!GetExitCodeProcess(wait->process, &code) || code == STILL_ACTIVE) code = 0;
    title_launch_reply(wait->token, "ended", code);
    if (wait->done) {
        SetEvent(wait->done);
        CloseHandle(wait->done);
    }
    CloseHandle(wait->process);
    HeapFree(GetProcessHeap(), 0, wait);
    return 0;
}

/* one waiting launch request, when there is one: started with CreateProcessW, "<token> started <pid>" or
 * "<token> failed <error>", then "<token> ended <code>" */
static void serve_title_launch(void)
{
    if (!serve_launches) return;
    char text[4096], *line[6] = {0}, *p;
    DWORD got = 0;
    HANDLE file = CreateFileW(TITLE_LAUNCH_FILE, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0,
                              NULL);
    if (file == INVALID_HANDLE_VALUE) return;
    ReadFile(file, text, sizeof(text) - 1, &got, NULL);
    CloseHandle(file);
    DeleteFileW(TITLE_LAUNCH_FILE);
    text[got] = 0;
    int k = 0;
    for (p = text; k < 6 && p && *p; k++) {
        line[k] = p;
        p = strchr(p, '\n');
        if (p) *p++ = 0;
    }
    if (!line[0] || !line[0][0]) return;
    static WCHAR image[MAX_PATH], command[1024], directory[MAX_PATH], environment[PW_LAUNCH_ENV_CHARS];
    environment[0] = 0;
    if (line[4]) MultiByteToWideChar(CP_UTF8, 0, line[4], -1, environment, PW_LAUNCH_ENV_CHARS - 1);
    image[0] = command[0] = directory[0] = 0;
    MultiByteToWideChar(CP_UTF8, 0, line[0], -1, image, MAX_PATH - 1);
    MultiByteToWideChar(CP_UTF8, 0, line[1] ? line[1] : line[0], -1, command, 1023);
    if (line[2]) MultiByteToWideChar(CP_UTF8, 0, line[2], -1, directory, MAX_PATH - 1);
    const DWORD token = line[3] ? strtoul(line[3], NULL, 10) : 0;
    /* with no folder, the program's own, as Explorer does */
    if (!directory[0]) {
        lstrcpynW(directory, image, MAX_PATH);
        WCHAR *slash = wcsrchr(directory, '\\');
        if (slash) *slash = 0;
        else directory[0] = 0;
    }
    STARTUPINFOW si;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof(pi));
    struct pw_launch_env_saved saved_env;
    /* the request's variables (pw_shell_open.h): guests share this process's environment, so they stay until the
     * program has ended (title_launch_waiter puts the previous values back) */
    pw_launch_env_set(environment, &saved_env);
    pw_play_confirmed_set(line[5] && !strcmp(line[5], "play"));  /* started with Play: no second dialog (pw_shell_open.h) */
    const BOOL started = CreateProcessW(image, command, NULL, NULL, FALSE, 0, NULL, directory[0] ? directory : NULL, &si, &pi);
    const DWORD error = started ? 0 : GetLastError();
    pw_play_confirmed_set(FALSE);
    if (!started) {
        pw_launch_env_restore(&saved_env);
        title_launch_reply(token, "failed", error);
        return;
    }
    CloseHandle(pi.hThread);
    /* the program's end event, as Explorer makes it (tools/patch-explorer-open.py): a separate process's
     * CreateProcess returns it as the program's process handle (native/pop_wine_child_stubs.c). Without it a
     * launcher started from a tile got no handle and waited for the game's end inside CreateProcess. Created
     * before the reply that lets that process open it. */
    WCHAR done_name[64];
    wsprintfW(done_name, L"Global\\PWTitleLaunch_%lu", token);
    HANDLE done = CreateEventW(NULL, TRUE, FALSE, done_name);
    title_launch_reply(token, "started", pi.dwProcessId);
    struct title_launch_wait *wait = HeapAlloc(GetProcessHeap(), 0, sizeof(*wait));
    HANDLE thread = NULL;
    if (wait) {
        wait->process = pi.hProcess;
        wait->done = done;
        wait->token = token;
        wait->env = saved_env;
        thread = CreateThread(NULL, 0, title_launch_waiter, wait, 0, NULL);
    }
    if (thread) CloseHandle(thread);
    else {
        pw_launch_env_restore(&saved_env);
        if (wait) HeapFree(GetProcessHeap(), 0, wait);
        if (done) {
            SetEvent(done);  /* nothing waits for the program: its end event says it has ended, as Explorer's */
            CloseHandle(done);
        }
        CloseHandle(pi.hProcess);  /* no end reply: the requester's own wait ends it */
    }
}

static void wait_pumping(HANDLE handle, DWORD time_ms);
static int game_processes(char *first, size_t size);
static void wait_for_game(unsigned long app, int baseline);

/* plan's command line and `extra`, started with CreateProcessW into started_process: 0, or the error */
static DWORD create_plan_process(const char *image, const char *command, const char *directory, const char *extra)
{
    const int args = extra && extra[0];
    char line[4096];
    snprintf(line, sizeof(line), "%s%s%s", command, args ? " " : "", args ? extra : "");
    static WCHAR wide_image[MAX_PATH * 2], wide_command[4096], wide_directory[MAX_PATH * 2];
    if (!MultiByteToWideChar(CP_UTF8, 0, image, -1, wide_image, MAX_PATH * 2) ||
        !MultiByteToWideChar(CP_UTF8, 0, line, -1, wide_command, 4096) ||
        !MultiByteToWideChar(CP_UTF8, 0, directory, -1, wide_directory, MAX_PATH * 2))
        return ERROR_INVALID_DATA;
    STARTUPINFOW si;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof(pi));
    if (!CreateProcessW(wide_image, wide_command, NULL, NULL, FALSE, 0, NULL, wide_directory[0] ? wide_directory : NULL,
                        &si, &pi)) {
        const DWORD error = GetLastError();
        return error ? error : ERROR_GEN_FAILURE;
    }
    CloseHandle(pi.hThread);
    started_process = pi.hProcess;
    return 0;
}

/* ---- a GOG game's redistributables (native/gog/gog_redist.h) ----
 * The plan's "redist_plan" names the packages Play wants run before the game, once per Wine prefix: Visual C++
 * 2005/2008, PhysX, OpenAL, the .NET desktop runtimes. Each line is "run<TAB><id><TAB><program><TAB><command
 * line><TAB><folder>"; each package starts as GOG Galaxy starts it, with its silent switches, and this program waits
 * for it, at most GOG_REDIST_TIMEOUT_MS before it is stopped. Its outcome goes to "redist_done" at once, after the
 * prefix's ID (seed_prefix_id), so a package that ran is not run again even if the title is closed before the game
 * starts. A package that fails is written down and the game starts all the same. What happened also goes to
 * Z:\orbisdesk\steam\gog-redist.txt and stderr, IDs and codes only: "PWSTEAM gog_redist id=... result=... code=...". */
#define GOG_REDIST_TIMEOUT_MS (600u * 1000u)  /* gog_redist.h kRedistTimeoutSeconds */
#define GOG_REDIST_PLAN_BYTES (64 * 1024)
#define GOG_REDIST_LOG L"Z:\\orbisdesk\\steam\\gog-redist.txt"

static void gog_redist_log(HANDLE log, const char *line)
{
    DWORD wrote = 0;
    HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    if (err && err != INVALID_HANDLE_VALUE) WriteFile(err, line, (DWORD)strlen(line), &wrote, NULL);
    if (log != INVALID_HANDLE_VALUE) WriteFile(log, line, (DWORD)strlen(line), &wrote, NULL);
}

/* the done file, started again with this prefix's ID when it names another (or none): 1, or 0 when it can't be written */
static int gog_redist_done_header(const WCHAR *path, const char *prefix_id)
{
    char expected[96], text[96] = {0};
    snprintf(expected, sizeof(expected), "odgog-redist-done 1\nprefix=%s\n", prefix_id);
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file != INVALID_HANDLE_VALUE) {
        DWORD got = 0;
        ReadFile(file, text, (DWORD)strlen(expected), &got, NULL);
        CloseHandle(file);
        if (got == strlen(expected) && !memcmp(text, expected, got)) return 1;
    }
    return seed_write_state(path, expected);
}

static void gog_redist_done_line(const WCHAR *path, const char *id, const char *result, DWORD code)
{
    char line[160];
    const int n = snprintf(line, sizeof(line), "%s\t%s\t%lu\n", id, result, code);
    if (n <= 0 || n >= (int)sizeof(line)) return;
    HANDLE file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD wrote = 0;
    WriteFile(file, line, (DWORD)n, &wrote, NULL);
    FlushFileBuffers(file);
    CloseHandle(file);
}

/* an installer's exit code as gog_redist.h names it */
static const char *gog_redist_result(DWORD code)
{
    if (code == 0 || code == ERROR_SUCCESS_REBOOT_REQUIRED || code == ERROR_SUCCESS_REBOOT_INITIATED) return "installed";
    if (code == ERROR_PRODUCT_VERSION || code == 5100) return "already";  /* 5100: Visual C++, a newer one is there */
    if (code == ERROR_INSTALL_ALREADY_RUNNING) return "busy";
    return "failed";
}

static void run_gog_redists(unsigned long app, const char *plan_path, const char *done_path)
{
    WCHAR wide_plan[MAX_PATH * 3], wide_done[MAX_PATH * 3];
    if (!MultiByteToWideChar(CP_UTF8, 0, plan_path, -1, wide_plan, MAX_PATH * 3) ||
        !MultiByteToWideChar(CP_UTF8, 0, done_path, -1, wide_done, MAX_PATH * 3))
        return;
    HANDLE log = CreateFileW(GOG_REDIST_LOG, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                             NULL);
    char line[256];
    /* static, not on the stack: steam-open runs one plan per process */
    static char plan[GOG_REDIST_PLAN_BYTES + 1];
    DWORD got = 0;
    HANDLE file = CreateFileW(wide_plan, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file != INVALID_HANDLE_VALUE) {
        ReadFile(file, plan, GOG_REDIST_PLAN_BYTES, &got, NULL);
        CloseHandle(file);
    }
    plan[got] = 0;
    char prefix_id[24];
    if (strncmp(plan, "odgog-redist-plan 1\n", 20) || !seed_prefix_id(prefix_id, 1) ||
        !gog_redist_done_header(wide_done, prefix_id)) {
        snprintf(line, sizeof(line), "PWSTEAM gog_redist app=%lu plan=%s\n", app, got ? "unusable" : "unreadable");
        gog_redist_log(log, line);
        if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
        return;
    }
    unsigned ran = 0, ok = 0;
    for (char *at = plan + 20, *next; at && *at; at = next) {
        next = strchr(at, '\n');
        if (next) *next++ = 0;
        char *field[5] = {0};
        int count = 0;
        for (char *p = at; count < 5 && p; ++count) {
            field[count] = p;
            p = strchr(p, '\t');
            if (p) *p++ = 0;
        }
        if (count != 5 || strcmp(field[0], "run") || !field[1][0] || strlen(field[1]) > 64) continue;
        static WCHAR image[MAX_PATH * 2], command[4096], directory[MAX_PATH * 2];
        STARTUPINFOW si;
        PROCESS_INFORMATION pi;
        memset(&si, 0, sizeof(si));
        si.cb = sizeof(si);
        memset(&pi, 0, sizeof(pi));
        const DWORD start = GetTickCount();
        const char *result;
        DWORD code = 0;
        if (!MultiByteToWideChar(CP_UTF8, 0, field[2], -1, image, MAX_PATH * 2) ||
            !MultiByteToWideChar(CP_UTF8, 0, field[3], -1, command, 4096) ||
            !MultiByteToWideChar(CP_UTF8, 0, field[4], -1, directory, MAX_PATH * 2)) {
            result = "not-started";
            code = ERROR_INVALID_DATA;
        } else if (!CreateProcessW(image, command, NULL, NULL, FALSE, 0, NULL, directory[0] ? directory : NULL, &si, &pi)) {
            result = "not-started";
            code = GetLastError();
        } else {
            CloseHandle(pi.hThread);
            wait_pumping(pi.hProcess, GOG_REDIST_TIMEOUT_MS);
            if (WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT) {
                /* an installer that waits for an answer nobody gives: stopped, so the game still starts */
                TerminateProcess(pi.hProcess, ERROR_TIMEOUT);
                WaitForSingleObject(pi.hProcess, 5000);
                result = "timeout";
                code = ERROR_TIMEOUT;
            } else {
                if (!GetExitCodeProcess(pi.hProcess, &code)) code = GetLastError();
                result = gog_redist_result(code);
            }
            CloseHandle(pi.hProcess);
        }
        gog_redist_done_line(wide_done, field[1], result, code);
        ++ran;
        if (!strcmp(result, "installed") || !strcmp(result, "already")) ++ok;
        snprintf(line, sizeof(line), "PWSTEAM gog_redist app=%lu id=%s result=%s code=%lu seconds=%lu\n", app, field[1],
                 result, code, (GetTickCount() - start) / 1000);
        gog_redist_log(log, line);
    }
    /* run once: a later --play reading the same launch plan finds no redistributable plan (Big Picture writes a new
     * one for packages still pending, from the done file) */
    DeleteFileW(wide_plan);
    snprintf(line, sizeof(line), "PWSTEAM gog_redist app=%lu ran=%u ok=%u\n", app, ran, ok);
    gog_redist_log(log, line);
    if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
}

/* Rockstar helper process support */
struct saved_wide_env {
    WCHAR value[MAX_PATH * 2];
    int present;
};

static void save_wide_env(const WCHAR *name, struct saved_wide_env *saved)
{
    const DWORD n = GetEnvironmentVariableW(name, saved->value, PW_ARRAY_SIZE(saved->value));
    saved->present = n != 0 && n < PW_ARRAY_SIZE(saved->value);
    if (!saved->present) saved->value[0] = 0;
}

static void restore_wide_env(const WCHAR *name, const struct saved_wide_env *saved)
{
    SetEnvironmentVariableW(name, saved->present ? saved->value : NULL);
}

struct saved_execution_mode {
    WCHAR normalized[MAX_PATH];
    WCHAR key[MAX_PATH + 64];
    WCHAR executable_path[MAX_PATH];
    WCHAR mode[32];
    int had_executable_path;
    int had_mode;
};

static void restore_execution_mode(struct saved_execution_mode *saved)
{
    if (saved->had_executable_path)
        set_string(HKEY_CURRENT_USER, saved->key, L"ExecutablePath", saved->executable_path);
    else
        delete_value(HKEY_CURRENT_USER, saved->key, L"ExecutablePath");
    if (saved->had_mode)
        set_string(HKEY_CURRENT_USER, saved->key, L"Mode", saved->mode);
    else
        delete_value(HKEY_CURRENT_USER, saved->key, L"Mode");
    RegFlushKey(HKEY_CURRENT_USER);
}

/* A failed game start must not leave the separate helper around to poison the next attempt. */
static void stop_rockstar_helper(HANDLE process)
{
    if (!process || process == INVALID_HANDLE_VALUE) return;
    if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT) {
        if (TerminateProcess(process, ERROR_PROCESS_ABORTED))
            WaitForSingleObject(process, INFINITE);
        else
            WaitForSingleObject(process, 5000);
    }
    CloseHandle(process);
}

/* The helper's ready file is shared through the Wine prefix. Accept only the complete decimal PID record it writes;
 * a prefix, overflow, sign, or trailing data must not become another process's identity. */
static int parse_rockstar_ready_pid(const char *text, size_t size, DWORD *pid)
{
    static const char prefix[] = "ok pid=";
    size_t at = sizeof(prefix) - 1;
    unsigned long value = 0;
    if (size <= at || memcmp(text, prefix, at) || text[at] < '0' || text[at] > '9') return 0;
    do {
        const unsigned digit = (unsigned)(text[at] - '0');
        if (value > (MAXDWORD - digit) / 10) return 0;
        value = value * 10 + digit;
        ++at;
    } while (at < size && text[at] >= '0' && text[at] <= '9');
    /* The helper writes this record as one line. Do not accept an unterminated prefix:
     * a concurrent read could otherwise mistake "ok pid=12" for PID 12 while it is
     * still writing "ok pid=1234\n" and terminate the live helper. */
    if (at < size && text[at] == '\r') ++at;
    if (at >= size || text[at] != '\n') return 0;
    ++at;
    if (at != size || !value) return 0;
    *pid = (DWORD)value;
    return 1;
}

/* Start the Playden launcher in OrbisDesk's existing separate-process mode and wait for its readiness record. The
 * scoped execution key is restored as soon as CreateProcess has consumed it, so no other Launcher.exe is affected. */
static DWORD start_rockstar_helper(const char *image, const char *directory, const char *ready_path, unsigned wait_s,
                                   HANDLE *process_out, DWORD *pid_out)
{
    WCHAR wide_image[MAX_PATH * 2], wide_directory[MAX_PATH * 2], wide_ready[MAX_PATH * 2];
    if (!MultiByteToWideChar(CP_UTF8, 0, image, -1, wide_image, PW_ARRAY_SIZE(wide_image)) ||
        !MultiByteToWideChar(CP_UTF8, 0, directory, -1, wide_directory, PW_ARRAY_SIZE(wide_directory)) ||
        !MultiByteToWideChar(CP_UTF8, 0, ready_path, -1, wide_ready, PW_ARRAY_SIZE(wide_ready)))
        return ERROR_INVALID_DATA;

    struct saved_execution_mode saved = {0};
    if (!pw_execution_key(wide_image, saved.normalized, saved.key)) return ERROR_INVALID_NAME;
    read_string(HKEY_CURRENT_USER, saved.key, L"ExecutablePath", saved.executable_path,
                PW_ARRAY_SIZE(saved.executable_path));
    read_string(HKEY_CURRENT_USER, saved.key, L"Mode", saved.mode, PW_ARRAY_SIZE(saved.mode));
    saved.had_executable_path = saved.executable_path[0] != 0;
    saved.had_mode = saved.mode[0] != 0;

    WCHAR ready_dir[MAX_PATH * 2];
    lstrcpynW(ready_dir, wide_ready, PW_ARRAY_SIZE(ready_dir));
    WCHAR *slash = wcsrchr(ready_dir, L'\\');
    if (!slash) return ERROR_INVALID_NAME;
    *slash = 0;
    CreateDirectoryW(ready_dir, NULL);
    DeleteFileW(wide_ready);

    if (!set_string(HKEY_CURRENT_USER, saved.key, L"ExecutablePath", saved.normalized) ||
        !set_string(HKEY_CURRENT_USER, saved.key, L"Mode", L"separate") || RegFlushKey(HKEY_CURRENT_USER)) {
        restore_execution_mode(&saved);
        return ERROR_WRITE_FAULT;
    }
    STARTUPINFOW si;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof(pi));
    WCHAR command[MAX_PATH * 2];
    swprintf(command, PW_ARRAY_SIZE(command), L"\"%ls\"", wide_image);
    WCHAR helper_dir[MAX_PATH * 2];
    lstrcpynW(helper_dir, wide_image, PW_ARRAY_SIZE(helper_dir));
    slash = wcsrchr(helper_dir, L'\\');
    if (!slash) {
        restore_execution_mode(&saved);
        return ERROR_INVALID_NAME;
    }
    *slash = 0;
    struct saved_wide_env helper_env;
    save_wide_env(L"RGSC_HELPER_DIR", &helper_env);
    if (!SetEnvironmentVariableW(L"RGSC_HELPER_DIR", helper_dir)) {
        const DWORD error = GetLastError();
        restore_execution_mode(&saved);
        return error ? error : ERROR_ENVVAR_NOT_FOUND;
    }
    const BOOL started = CreateProcessW(wide_image, command, NULL, NULL, FALSE, 0, NULL,
                                        wide_directory[0] ? wide_directory : NULL, &si, &pi);
    const DWORD create_error = started ? ERROR_SUCCESS : GetLastError();
    restore_wide_env(L"RGSC_HELPER_DIR", &helper_env);
    restore_execution_mode(&saved);
    if (!started) {
        DeleteFileW(wide_ready);
        return create_error ? create_error : ERROR_GEN_FAILURE;
    }
    CloseHandle(pi.hThread);
    if (!pi.dwProcessId || pi.dwProcessId == GetCurrentProcessId()) {
        stop_rockstar_helper(pi.hProcess);
        DeleteFileW(wide_ready);
        return ERROR_INVALID_STATE;
    }

    const DWORD timeout = (wait_s ? wait_s : 90) * 1000;
    const DWORD start = GetTickCount();
    DWORD launcher_pid = 0;
    for (;;) {
        char ready[128] = {0};
        DWORD got = 0;
        HANDLE file = CreateFileW(wide_ready, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (file != INVALID_HANDLE_VALUE) {
            ReadFile(file, ready, sizeof(ready) - 1, &got, NULL);
            CloseHandle(file);
            ready[got] = 0;
            parse_rockstar_ready_pid(ready, got, &launcher_pid);
            if (launcher_pid) break;
            if (!strncmp(ready, "failed ", 7)) {
                stop_rockstar_helper(pi.hProcess);
                DeleteFileW(wide_ready);
                return ERROR_GEN_FAILURE;
            }
        }
        if (WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0) {
            CloseHandle(pi.hProcess);
            DeleteFileW(wide_ready);
            return ERROR_PROCESS_ABORTED;
        }
        if (GetTickCount() - start >= timeout) {
            stop_rockstar_helper(pi.hProcess);
            DeleteFileW(wide_ready);
            return ERROR_TIMEOUT;
        }
        wait_pumping(NULL, 250);
    }
    if (launcher_pid != pi.dwProcessId) {
        stop_rockstar_helper(pi.hProcess);
        DeleteFileW(wide_ready);
        return ERROR_INVALID_DATA;
    }
    *process_out = pi.hProcess;
    *pid_out = launcher_pid;
    return ERROR_SUCCESS;
}

/* ---- Valve Steam (Online) (docs/STEAM_ONLINE.md) ----
 * The plan says "state=online": the title's Steam client holds the signed-in account, so it starts the game as its
 * Play does (the Valve client, the account handoff, the Valve Steam host, then the game through the title's launch
 * requests) and says on its own screen why when it can't. This program hands it over: a steam://run's arguments in
 * ONLINE_REQUEST_FILE, then "<steam-online> <app> <token>" to the native side (pw_hw_steam_online,
 * native/steam/steam_client.cpp). From the desktop it ends right after: it is a guest, and the next steam-open the
 * client starts would end it anyway (one guest per program; 05.61 run-0194: the waiting one was ended and its game
 * never started). From a tile it is the title's main program: it answers the launch requests (serve_title_launch)
 * and waits for ONLINE_REPLY_FILE, "<token> ended" or "<token> failed". No account data passes through here. The
 * prefix's Steam registration stays as the host wrote it (no register_steam). */
#define ONLINE_REPLY_FILE L"Z:\\orbisdesk\\steam\\online-reply.txt"
#define ONLINE_REQUEST_FILE L"Z:\\orbisdesk\\steam\\online-request.txt"

static unsigned long online_token(void)
{
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    unsigned long value = (unsigned long)(counter.QuadPart ^ (counter.QuadPart >> 29) ^ GetTickCount() ^
                                          (GetCurrentProcessId() << 16));
    value &= 0x7ffffffful;
    return value ? value : 1;
}

/* the client's answer for token into reply ("ended" or "failed ..."), answering launch requests while it waits:
 * 1, or 0 when the client could not be read any more */
static int wait_online_reply(unsigned long token, char *reply, size_t size)
{
    for (;;) {
        serve_title_launch();
        char text[700] = {0};
        DWORD got = 0;
        HANDLE file = CreateFileW(ONLINE_REPLY_FILE, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL, NULL);
        if (file != INVALID_HANDLE_VALUE) {
            ReadFile(file, text, sizeof(text) - 1, &got, NULL);
            CloseHandle(file);
            text[got] = 0;
            char *after = NULL;
            if (strtoul(text, &after, 10) == token && after && *after == ' ') {
                char *end = strchr(after + 1, '\n');
                if (end) *end = 0;
                lstrcpynA(reply, after + 1, (int)size);
                DeleteFileW(ONLINE_REPLY_FILE);
                return 1;
            }
        }
        wait_pumping(NULL, 250);
    }
}

static int start_online(const char *how, unsigned long app, const char *extra)
{
    const int args = extra && extra[0];
    const unsigned long token = online_token();
    char request[64], answer[260], reply[600], text[4200];
    DeleteFileW(ONLINE_REPLY_FILE);
    /* the URL's arguments for the client (a shortcut or tile has none): written before the request names its token */
    {
        const int n = snprintf(text, sizeof(text), "token=%lu\nargs=%s\n", token, args ? extra : "");
        DWORD wrote = 0;
        HANDLE file = CreateFileW(ONLINE_REQUEST_FILE, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (file != INVALID_HANDLE_VALUE) {
            if (n > 0 && n < (int)sizeof(text)) WriteFile(file, text, (DWORD)n, &wrote, NULL);
            CloseHandle(file);
        }
    }
    snprintf(request, sizeof(request), "<steam-online> %lu %lu", app, token);
    const int rc = native_request(request, answer, sizeof(answer));
    if (rc || strcmp(answer, "accepted")) {
        report_run(how, app, args, "online", 0, rc ? (DWORD)rc : ERROR_BUSY);
        show_utf8(rc ? "OrbisDesk's Steam client can't be reached here, so this game can't start."
                  : !strcmp(answer, "busy") ? "Steam is preparing another game. Try again in a moment."
                                            : "Steam could not take this game's start.",
                  MB_ICONWARNING);
        return 1;
    }
    /* the desktop: the client starts the game through Explorer and says itself what goes wrong */
    if (!serve_launches) {
        report_run(how, app, args, "online", 1, 0);
        return 0;
    }
    /* a tile: the title ends with this program, so it stays until the client's word that the game has gone */
    wait_online_reply(token, reply, sizeof(reply));
    const int ended = !strncmp(reply, "ended", 5);
    report_run(how, app, args, "online", ended, 0);
    game_waited = 1;
    return ended ? 0 : 1;
}

/* Starts the plan of `app` with `extra` (UTF-8) after its command line. 0 started; 1 not (shown); 3 no plan. */
static int start_plan(const char *how, unsigned long app, const char *extra, int rockstar_handoff)
{
    WCHAR path[MAX_PATH];
    swprintf(path, MAX_PATH, PLAN_DIR L"%lu.plan", app);
    char plan[8192] = {0};
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD got = 0;
    if (file != INVALID_HANDLE_VALUE) {
        ReadFile(file, plan, sizeof(plan) - 1, &got, NULL);
        CloseHandle(file);
    }
    plan[got] = 0;
    const int args = extra && extra[0];
    if (!got) {
        report_run(how, app, args, "none", 0, 0);
        return 3;
    }
    char state[16], message[512], image[MAX_PATH * 3], command[3072], directory[MAX_PATH * 3], ini[8];
    char seed[MAX_PATH * 3] = {0}, seed_state[MAX_PATH * 3] = {0};
    char redist_plan[MAX_PATH * 3] = {0}, redist_done[MAX_PATH * 3] = {0};
    char helper_image[MAX_PATH * 3] = {0}, helper_directory[MAX_PATH * 3] = {0};
    char helper_ready[MAX_PATH * 3] = {0}, helper_credential[MAX_PATH * 3] = {0}, helper_wait_text[16] = {0};
    plan_value(plan, "state", state, sizeof(state));
    plan_value(plan, "message", message, sizeof(message));
    plan_value(plan, "image", image, sizeof(image));
    plan_value(plan, "command", command, sizeof(command));
    plan_value(plan, "directory", directory, sizeof(directory));
    plan_value(plan, "ini", ini, sizeof(ini));
    plan_value(plan, "registry_seed", seed, sizeof(seed));
    plan_value(plan, "registry_state", seed_state, sizeof(seed_state));
    plan_value(plan, "redist_plan", redist_plan, sizeof(redist_plan));
    plan_value(plan, "redist_done", redist_done, sizeof(redist_done));
    plan_value(plan, "helper_image", helper_image, sizeof(helper_image));
    plan_value(plan, "helper_directory", helper_directory, sizeof(helper_directory));
    plan_value(plan, "helper_ready", helper_ready, sizeof(helper_ready));
    plan_value(plan, "helper_credential", helper_credential, sizeof(helper_credential));
    plan_value(plan, "helper_wait", helper_wait_text, sizeof(helper_wait_text));
    imported_seed_paths(app, directory, seed, sizeof(seed), seed_state, sizeof(seed_state));
    /* Valve Steam (Online), and a Steam Cloud game in the other modes ("state=client"): prepared by the title's
     * Steam client first (start_online), after the one-time title seed below */
    const int online = !strcmp(state, "online") || !strcmp(state, "client");
    if ((strcmp(state, "ok") && !online) || !image[0]) {
        report_run(how, app, args, "blocked", 0, 0);
        show_utf8(message[0] ? message : "This game can't be started from here.", MB_ICONWARNING);
        return 1;
    }
    if (rockstar_handoff && (!online || !helper_image[0] || app != 12210)) {
        report_run(how, app, args, "rockstar-handoff", 0, ERROR_INVALID_DATA);
        show_utf8("The Rockstar handoff is not prepared for this Steam launch.", MB_ICONERROR);
        return 1;
    }
    if (seed[0] || seed_state[0]) {
        WCHAR wide_seed[MAX_PATH * 3], wide_state[MAX_PATH * 3];
        char failure[256] = {0};
        if (!seed[0] || !seed_state[0] ||
            !MultiByteToWideChar(CP_UTF8, 0, seed, -1, wide_seed, MAX_PATH * 3) ||
            !MultiByteToWideChar(CP_UTF8, 0, seed_state, -1, wide_state, MAX_PATH * 3) ||
            !apply_registry_seed(wide_seed, wide_state, failure, sizeof(failure))) {
            report_run(how, app, args, "registry-seed", 0, ERROR_INVALID_DATA);
            report_seed_failure(app, failure);
            show_utf8(failure[0] ? failure : "THE REGISTRY SEED COULD NOT BE APPLIED.", MB_ICONERROR);
            return 1;
        }
    }
    /* A GOG game's redistributables, once: whatever they come to, the game starts. */
    if (redist_plan[0] && redist_done[0]) run_gog_redists(app, redist_plan, redist_done);
    if (online && !rockstar_handoff) return start_online(how, app, extra);
    char app_text[16];
    /* Home, Epic and GOG entries are not Steam app ids; Rockstar already has the signed-in Steam host. */
    snprintf(app_text, sizeof(app_text), " %lu", app >= 0x20000000UL ? 0UL : app);
    if (!rockstar_handoff) register_steam(app_text);
    if (!strcmp(ini, "1")) {
        WCHAR from[MAX_PATH];
        swprintf(from, MAX_PATH, PLAN_DIR L"%lu.ini", app);
        if (!CopyFileW(from, COLDCLIENT_INI, FALSE)) {
            report_run(how, app, args, "ok", 0, GetLastError());
            show_utf8("Full emulation could not be set up for this game: its loader settings could not be written.",
                      MB_ICONERROR);
            return 1;
        }
    }

    HANDLE helper_process = NULL;
    DWORD helper_pid = 0;
    int baseline = 0;
    if (helper_image[0]) {
        WCHAR ready_wide[MAX_PATH * 3], helper_wide[MAX_PATH * 3], credential_wide[MAX_PATH * 3], pid_text[16];
        DWORD timeout = helper_wait_text[0] ? (DWORD)strtoul(helper_wait_text, NULL, 10) : 90;
        if (!timeout || timeout > 180 ||
            !MultiByteToWideChar(CP_UTF8, 0, helper_image, -1, helper_wide, PW_ARRAY_SIZE(helper_wide)) ||
            !MultiByteToWideChar(CP_UTF8, 0, helper_ready, -1, ready_wide, PW_ARRAY_SIZE(ready_wide)) ||
            !helper_credential[0] ||
            !MultiByteToWideChar(CP_UTF8, 0, helper_credential, -1, credential_wide,
                                 PW_ARRAY_SIZE(credential_wide))) {
            if (helper_credential[0] && MultiByteToWideChar(CP_UTF8, 0, helper_credential, -1, credential_wide,
                                                            PW_ARRAY_SIZE(credential_wide)))
                DeleteFileW(credential_wide);
            report_run(how, app, args, "rockstar-helper", 0, ERROR_INVALID_DATA);
            show_utf8("The Rockstar launcher helper settings are invalid.", MB_ICONERROR);
            return 1;
        }
        const DWORD helper_error = start_rockstar_helper(helper_image, helper_directory, helper_ready, timeout,
                                                         &helper_process, &helper_pid);
        if (helper_error) {
            DeleteFileW(credential_wide);
            report_run(how, app, args, "rockstar-helper", 0, helper_error);
            show_utf8("The Rockstar launcher helper could not start or become ready.", MB_ICONERROR);
            return 1;
        }
        /* Exclude the newly-started launcher before taking the baseline. Otherwise the baseline
         * would count the helper, and the game's one process would look like no process increase. */
        launcher_process_id = helper_pid;
        char first[MAX_PATH] = {0};
        baseline = game_processes(first, sizeof(first));
        if (baseline < 0) {
            stop_rockstar_helper(helper_process);
            launcher_process_id = 0;
            DeleteFileW(ready_wide);
            DeleteFileW(credential_wide);
            report_run(how, app, args, "rockstar-helper", 0, ERROR_GEN_FAILURE);
            show_utf8("OrbisDesk could not monitor the Rockstar launcher helper.", MB_ICONERROR);
            return 1;
        }
        struct saved_wide_env saved_pid, saved_image;
        save_wide_env(L"PW_LAUNCHER_PID", &saved_pid);
        save_wide_env(L"PW_LAUNCHER_IMAGE", &saved_image);
        swprintf(pid_text, PW_ARRAY_SIZE(pid_text), L"%lu", helper_pid);
        DWORD error = ERROR_SUCCESS;
        if (!SetEnvironmentVariableW(L"PW_LAUNCHER_PID", pid_text) ||
            !SetEnvironmentVariableW(L"PW_LAUNCHER_IMAGE", helper_wide))
            error = GetLastError() ? GetLastError() : ERROR_ENVVAR_NOT_FOUND;
        else
            error = create_plan_process(image, command, directory, extra);
        restore_wide_env(L"PW_LAUNCHER_PID", &saved_pid);
        restore_wide_env(L"PW_LAUNCHER_IMAGE", &saved_image);
        if (error) {
            stop_rockstar_helper(helper_process);
            launcher_process_id = 0;
            DeleteFileW(ready_wide);
            DeleteFileW(credential_wide);
            report_run(how, app, args, "rockstar-helper", 0, error);
            if (error != ERROR_INVALID_DATA) {
                char text[160];
                snprintf(text, sizeof(text), "Windows could not start the game: error %lu.", error);
                show_utf8(text, MB_ICONERROR);
            }
            return 1;
        }
        report_run(how, app, args, "rockstar-helper", 1, 0);
        wait_for_game(app, baseline);
        game_waited = 1;
        stop_rockstar_helper(helper_process);
        launcher_process_id = 0;
        DeleteFileW(ready_wide);
        DeleteFileW(credential_wide);
        return 0;
    }
    const DWORD error = create_plan_process(image, command, directory, extra);
    report_run(how, app, args, "ok", !error, error);
    if (error) {
        if (error == ERROR_INVALID_DATA) return 1;
        char text[160];
        snprintf(text, sizeof(text), "Windows could not start the game: error %lu.", error);
        show_utf8(text, MB_ICONERROR);
        return 1;
    }
    return 0;
}

/* Wine's own service and device hosts (as native/hw_overlay.c's program_background), the desktop, and this program:
 * none of them is the game */
static int background_process(const WCHAR *name, DWORD pid)
{
    static const WCHAR *const hosts[] = {L"services.exe", L"winedevice.exe", L"plugplay.exe", L"rpcss.exe",
                                         L"svchost.exe", L"wineboot.exe", L"winemenubuilder.exe", L"conhost.exe",
                                         L"explorer.exe", L"start.exe", L"cmd.exe"};
    if (pid == GetCurrentProcessId() || (launcher_process_id && pid == launcher_process_id)) return 1;
    for (unsigned i = 0; i < sizeof(hosts) / sizeof(hosts[0]); i++)
        if (!lstrcmpiW(name, hosts[i])) return 1;
    return 0;
}

/* the processes other than background_process ones, and the first one's name */
static int game_processes(char *first, size_t size)
{
    int count = 0;
    first[0] = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return -1;
    PROCESSENTRY32W entry;
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snap, &entry); more; more = Process32NextW(snap, &entry)) {
        if (background_process(entry.szExeFile, entry.th32ProcessID)) continue;
        if (!count++) WideCharToMultiByte(CP_UTF8, 0, entry.szExeFile, -1, first, (int)size, NULL, NULL);
    }
    CloseHandle(snap);
    return count;
}

/* --wait (a PS4 Home tile, native/home_link.h hl_next_files): steam-open is the title's main program there, and the
 * title ends with it (hardware 2026-12-01: GTA IV's ColdClient loader started, steam-open returned, OrbisDesk went
 * back to Home after 5 s). It waits for the plan's process, then while any other program runs: a loader that starts
 * the game and leaves hands the wait to the game. */
static unsigned long pumped;  /* messages dispatched while waiting */

/* Waits for handle (or only time_ms with none) while dispatching this thread's messages. Without explorer, this
 * thread can own the desktop window, and win32u's desktop proc is what grows it to a display mode a game sets
 * (defwnd.c WM_DISPLAYCHANGE). 05.28 run-0064: NFSMW set 1280x960 from a tile, the desktop stayed 1280x720 under a
 * WaitForSingleObject here, its window was clipped to it, and the screen never went full screen as it does from
 * PLAY. */
static void wait_pumping(HANDLE handle, DWORD time_ms)
{
    const DWORD start = GetTickCount();
    for (;;) {
        DWORD left = INFINITE;
        if (time_ms != INFINITE) {
            const DWORD spent = GetTickCount() - start;  /* unsigned: right across the 49-day wrap */
            if (spent >= time_ms) return;
            left = time_ms - spent;
        }
        const DWORD rc = MsgWaitForMultipleObjects(handle ? 1 : 0, handle ? &handle : NULL, FALSE, left, QS_ALLINPUT);
        if (handle && rc == WAIT_OBJECT_0) return;
        if (rc == WAIT_OBJECT_0 + (handle ? 1 : 0)) {
            MSG msg;
            while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
                ++pumped;
            }
            continue;
        }
        if (rc == WAIT_TIMEOUT) return;
        if (rc == WAIT_FAILED) {  /* never spin */
            if (handle) WaitForSingleObject(handle, left);
            else Sleep(left);
            return;
        }
    }
}

/* baseline: the programs that ran before the game (an Online start from the desktop: the user's other programs) */
static void wait_for_game(unsigned long app, int baseline)
{
    char first[MAX_PATH] = {0}, line[256];
    DWORD wrote = 0, waited = 0;
    HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    const DWORD desktop_thread = GetWindowThreadProcessId(GetDesktopWindow(), NULL);
    if (started_process) {
        /* a tile's Online game: the launch requests are answered here while it runs (serve_title_launch) */
        while (WaitForSingleObject(started_process, 0) == WAIT_TIMEOUT) {
            serve_title_launch();
            wait_pumping(started_process, serve_launches ? 500 : INFINITE);
        }
        CloseHandle(started_process);
        started_process = NULL;
    }
    int count;
    while ((count = game_processes(first, sizeof(first))) > baseline) {
        serve_title_launch();
        wait_pumping(NULL, 1000);
        ++waited;
    }
    const int n = snprintf(line, sizeof(line), "PWSTEAM play wait app=%lu done=%d after_s=%lu last=%s desktop_thread=%04lx "
                           "own=%d pumped=%lu\n", app, count, (unsigned long)waited, first[0] ? first : "-",
                           (unsigned long)desktop_thread, desktop_thread == GetCurrentThreadId(), pumped);
    if (n > 0 && err && err != INVALID_HANDLE_VALUE) WriteFile(err, line, (DWORD)n, &wrote, NULL);
}

static int play_game(const char *args)
{
    const unsigned long app = strtoul(args, NULL, 10);
    if (!app) return 2;
    const int wait = strstr(args, "--wait") != NULL;
    serve_launches = wait;  /* a tile: no Explorer answers launch requests (serve_title_launch) */
    const int rc = start_plan("shortcut", app, "", 0);
    if (!rc && wait && !game_waited) wait_for_game(app, 0);
    if (rc == 3)
        show_utf8("This game's start is not prepared yet. Open the Steam client once, or choose Create shortcuts in its "
                  "Settings.", MB_ICONWARNING);
    return rc == 3 ? 1 : rc;
}

/* "--store <app> [--wait]": an Epic or GOG game's shortcut or tile (native/steam/steam_shortcut.h
 * WriteStoreShortcuts). The title's Steam client starts it as the game's page's PLAY does (Epic's sign-in, GOG's
 * registry seed and redistributables), through the same hand-over as a Valve Steam (Online) game: no launch plan. */
static int store_game(const char *args)
{
    const unsigned long app = strtoul(args, NULL, 10);
    if (!app || app < 0x20000000UL) return 2;  /* Epic's and GOG's ids only (Epic's have the top bit) */
    serve_launches = strstr(args, "--wait") != NULL;  /* a tile: no Explorer answers launch requests */
    return start_online("store", app, "");
}


/* Called only after the native Steam host has prepared an Online launch. It bypasses the second Online request and
 * executes the helper handoff already recorded in the title's launch plan. Remaining command-line text is forwarded
 * to the game, like steam://run's arguments. */
static int play_rockstar(const char *args)
{
    char *end = NULL;
    const unsigned long app = strtoul(args, &end, 10);
    if (!app || app != 12210) return 2;
    while (end && (*end == ' ' || *end == '\t')) ++end;
    return start_plan("rockstar", app, end ? end : "", 1);
}

/* %XX decoded in place */
static void url_decode(char *text)
{
    char *out = text;
    for (const char *in = text; *in; ++in) {
        if (in[0] == '%' && isxdigit((unsigned char)in[1]) && isxdigit((unsigned char)in[2])) {
            const char hex[3] = {in[1], in[2], 0};
            *out++ = (char)strtoul(hex, NULL, 16);
            in += 2;
        } else {
            *out++ = *in;
        }
    }
    *out = 0;
}

/* steam://run/<app>[/<language>][//<args>] and steam://rungameid/<app>: the app and its arguments (UTF-8), true when
 * the command line holds one of them */
static int parse_run_url(const char *command, unsigned long *app, char *args, size_t size)
{
    const char *url = NULL;
    for (const char *at = command; *at; ++at)
        if (!_strnicmp(at, "steam://", 8)) { url = at + 8; break; }
    if (!url) return 0;
    char copy[4096];
    lstrcpynA(copy, url, sizeof(copy));
    /* the URL ends at its closing quote, or at the end */
    char *end = strchr(copy, '"');
    if (end) *end = 0;
    while (copy[0] && (copy[strlen(copy) - 1] == ' ' || copy[strlen(copy) - 1] == '\t')) copy[strlen(copy) - 1] = 0;
    const char *rest;
    if (!_strnicmp(copy, "run/", 4)) rest = copy + 4;
    else if (!_strnicmp(copy, "rungameid/", 10)) rest = copy + 10;
    else return 0;
    char *after = NULL;
    *app = strtoul(rest, &after, 10);
    if (!*app || *app >= 0x80000000ul) return 0;
    args[0] = 0;
    const char *slashes = after ? strstr(after, "//") : NULL;
    if (slashes) {
        lstrcpynA(args, slashes + 2, (int)size);
        url_decode(args);
    }
    return 1;
}

static int run_url(const char *command)
{
    unsigned long app = 0;
    char args[4096];
    if (!parse_run_url(command, &app, args, sizeof(args))) return -1;  /* another steam:// URL: the client opens */
    const int rc = start_plan("url", app, args, 0);
    return rc == 3 ? -1 : rc;  /* no plan yet: the client opens, as for any other URL */
}

/* This program's own arguments (UTF-8), from GetCommandLineW without the program's name (hardware 2026-11-26,
 * 04.89 run-0229): WinMain's lpCmdLine comes from the C runtime's copy of the command line, and OrbisDesk's guests
 * share one process and its msvcrt, so it was another program's. "--register 0" from Explorer's desktop start read
 * as no argument and opened the Steam client at every desktop start; the client's --register before Play and the
 * shortcuts' --play were lost the same way. *how: "quoted", "bare" or "none" for the program's name. */
static void own_arguments(char *out, int size, const char **how)
{
    const WCHAR *line = GetCommandLineW();
    out[0] = 0;
    *how = "none";
    if (!line) return;
    while (*line == ' ' || *line == '\t') ++line;
    if (*line == '"') {
        const WCHAR *end = wcschr(line + 1, '"');
        line = end ? end + 1 : line + wcslen(line);
        *how = "quoted";
    } else if (*line && wcsncmp(line, L"--", 2) && wcsnicmp(line, L"steam://", 8)) {
        while (*line && *line != ' ' && *line != '\t') ++line;
        *how = "bare";
    }
    while (*line == ' ' || *line == '\t') ++line;
    if (!WideCharToMultiByte(CP_UTF8, 0, line, -1, out, size, NULL, NULL)) out[0] = 0;
}

/* the shape of this start, counts and kinds only: Z:\orbisdesk\steam\steam-open.txt and stderr */
static void report_start(const char *what, const char *how, size_t length, int runtime_matches)
{
    char line[160];
    const int n = snprintf(line, sizeof(line), "PWSTEAM open args=%s program_name=%s length=%u crt_cmdline_matches=%d\n",
                           what, how, (unsigned)length, runtime_matches);
    if (n <= 0) return;
    DWORD wrote = 0;
    /* stderr (the title's log) only with OrbisDesk's traces (PW_TRACE=0|1, unset counts as on); the file is its own */
    WCHAR trace[4];
    const BOOL traced = !(GetEnvironmentVariableW(L"PW_TRACE", trace, 4) == 1 && trace[0] == '0');
    HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    if (traced && err && err != INVALID_HANDLE_VALUE) WriteFile(err, line, (DWORD)n, &wrote, NULL);
    HANDLE file = CreateFileW(L"Z:\\orbisdesk\\steam\\steam-open.txt", GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    if (file != INVALID_HANDLE_VALUE) {
        WriteFile(file, line, (DWORD)n, &wrote, NULL);
        CloseHandle(file);
    }
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR runtime_command, int show)
{
    (void)instance;
    (void)previous;
    (void)show;
    const LONG computer_name = steam_active_computer_name(HKEY_LOCAL_MACHINE,
            L"System\\CurrentControlSet\\Control\\ComputerName");
    if (computer_name)
        fprintf(stderr, "PWSTEAM active_computer_name failed=%ld\n", computer_name);
    static char command[4096];
    const char *how;
    own_arguments(command, sizeof(command), &how);
    const int matches = runtime_command && !strcmp(runtime_command, command);
    const char *what = !strncmp(command, "--prepare-steam-host", 20) ? "prepare-steam-host"
                       : !strncmp(command, "--register", 10) ? "register"
                       : !strncmp(command, "--ubisoft", 9) ? "ubisoft"
                       : !strncmp(command, "--play-rockstar", 15) ? "play-rockstar"
                       : !strncmp(command, "--play", 6)    ? "play"
                       : !strncmp(command, "--store", 7)   ? "store"
                       : _strnicmp(command, "steam://", 8) == 0 || strstr(command, "steam://") ? "url"
                       : command[0]                        ? "other"
                                                           : "none";
    report_start(what, how, strlen(command), matches);
    if (!strncmp(command, "--prepare-steam-host", 20)) return prepare_steam_host();
    if (!strncmp(command, "--register", 10)) return register_steam(command + 10);
    if (!strncmp(command, "--ubisoft", 9)) return register_ubisoft_only(command + 9);
    if (!strncmp(command, "--play-rockstar", 15)) return play_rockstar(command + 15);
    if (!strncmp(command, "--play", 6)) return play_game(command + 6);
    if (!strncmp(command, "--store", 7)) return store_game(command + 7);
    if (command[0]) {
        const int rc = run_url(command);
        if (rc >= 0) return rc;
    }
    char answer[260];
    const int rc = native_request("<steam-open>", answer, sizeof(answer));
    if (rc == 1) {
        MessageBoxW(NULL, L"OrbisDesk's native side could not be reached: the Steam client is not available here.",
                    L"Open Steam Client", MB_OK | MB_ICONERROR);
        return 1;
    }
    if (rc) {
        MessageBoxW(NULL, L"The request to open the Steam client failed.", L"Open Steam Client", MB_OK | MB_ICONERROR);
        return 1;
    }
    if (!strcmp(answer, "opened") || !strcmp(answer, "busy")) return 0;
    char text[300];
    lstrcpynA(text, "The Steam client did not open: ", sizeof(text));
    lstrcatA(text, answer);
    MessageBoxA(NULL, text, "Open Steam Client", MB_OK | MB_ICONERROR);
    return 1;
}
