/* SPDX-License-Identifier: MIT */
/* C:\orbis\registry-seed.exe: the registry values a program's installer wrote, kept beside the installed game as its
 * registry.seed (docs/STEAM_REGISTRY_SEEDS.md, "Seeds written after an install").
 *
 *   registry-seed.exe /snapshot              before an install (Add/Remove Programs' Install..., Big Picture's
 *                                            INSTALL A PROGRAM): the registry as it is, in
 *                                            Z:\orbisdesk\registry\install-snapshot.txt. An unused snapshot younger
 *                                            than a week is kept, so two installs in a row are both covered.
 *   registry-seed.exe /capture <folder>...   when Big Picture adds the installed games (AddInstalledGames): every
 *                                            value added or changed since the snapshot goes into <folder>\registry.seed
 *                                            (each game's own folder), and the snapshot is used up.
 *
 * Why: a game folder outlives OrbisDesk's Wine prefix (a clean OrbisDesk install deletes the prefix, not a game on
 * another drive), and steam-open.exe applies a game's registry.seed again to a new prefix on its next Play.
 *
 * What is compared: HKCU\Software, HKLM\Software and HKLM's 32-bit view, without Software\Classes (file associations
 * and COM registrations), Software\Wine (OrbisDesk's own settings) and Software\Microsoft
 * except the Uninstall and App Paths entries an installer adds. Only what a seed can hold is written: string values
 * (REG_SZ, and REG_EXPAND_SZ as a string) and DWORDs, named or a key's default value (written "@="), within steam-open.exe's limits (64 values, 2047
 * characters a string, no ']' in a key). A game's seed gets the values that name its folder and the other values of
 * the same vendor's keys; the install's other values too only when it is the capture's one game and a value names its
 * folder (several games join the library at once when old shortcuts are found with the new one). An existing registry.seed keeps every line, and only values it does not set yet are
 * added, under a dated comment. Values are private (CD keys): the log has counts and key names, never values.
 *
 * Lines "PWREGSEED ..." go to stderr (the title's log) with OrbisDesk's traces on, and to
 * Z:\orbisdesk\registry\registry-seed.txt. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define FOLDER L"Z:\\orbisdesk\\registry"
#define SNAPSHOT FOLDER L"\\install-snapshot.txt"
#define SNAPSHOT_DAYS 7
#define SEED_MAX_VALUES 64     /* native/steam/orbis_steam_open.c */
#define SEED_MAX_BYTES (60 * 1024)
#define SEED_TEXT_CHARS 2047
#define SEED_NAME_CHARS 255
#define SEED_KEY_CHARS 511

/* ---- log ------------------------------------------------------------------------------------- */

static void say(const char *format, ...)
{
    char line[1024];
    va_list args;
    va_start(args, format);
    int n = vsnprintf(line, sizeof(line) - 1, format, args);
    va_end(args);
    if (n < 0) return;
    if (n > (int)sizeof(line) - 2) n = (int)sizeof(line) - 2;
    line[n++] = '\n';
    DWORD wrote;
    WCHAR trace[4];
    if (!(GetEnvironmentVariableW(L"PW_TRACE", trace, 4) == 1 && trace[0] == '0')) {
        HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
        if (err && err != INVALID_HANDLE_VALUE) WriteFile(err, line, (DWORD)n, &wrote, NULL);
    }
    HANDLE file = CreateFileW(FOLDER L"\\registry-seed.txt", FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    if (file != INVALID_HANDLE_VALUE) { WriteFile(file, line, (DWORD)n, &wrote, NULL); CloseHandle(file); }
}

static void utf8(const WCHAR *in, char *out, int size)
{
    if (!WideCharToMultiByte(CP_UTF8, 0, in, -1, out, size, NULL, NULL)) out[0] = 0;
}

/* ---- the registry, as entries ------------------------------------------------------------------ */

/* one value: its root (U = HKCU, M = HKLM 64-bit view, W = HKLM 32-bit view), key below the root, name, type and a
 * hash of its data; the data itself only while capturing */
struct entry {
    char root;
    WCHAR *key, *name;
    DWORD type;
    uint64_t hash;
    BYTE *data;
    DWORD size;
};
struct entries { struct entry *items; size_t count, capacity; int keep_data; };

static uint64_t fnv(uint64_t h, const void *data, size_t size)
{
    const unsigned char *p = data;
    while (size--) { h ^= *p++; h *= 0x100000001b3ULL; }
    return h;
}

static WCHAR *copy_wide(const WCHAR *text)
{
    size_t n = wcslen(text) + 1;
    WCHAR *out = malloc(n * sizeof(WCHAR));
    if (out) memcpy(out, text, n * sizeof(WCHAR));
    return out;
}

static int add_entry(struct entries *list, char root, const WCHAR *key, const WCHAR *name, DWORD type, const BYTE *data,
                     DWORD size)
{
    if (list->count == list->capacity) {
        size_t capacity = list->capacity ? list->capacity * 2 : 4096;
        struct entry *more = realloc(list->items, capacity * sizeof(*more));
        if (!more) return -1;
        list->items = more;
        list->capacity = capacity;
    }
    struct entry *e = &list->items[list->count];
    memset(e, 0, sizeof(*e));
    e->root = root;
    e->key = copy_wide(key);
    e->name = copy_wide(name);
    e->type = type;
    e->hash = fnv(fnv(0xcbf29ce484222325ULL, &type, sizeof(type)), data, size);
    if (list->keep_data && size) {
        e->data = malloc(size);
        if (e->data) memcpy(e->data, data, size);
        e->size = size;
    }
    if (!e->key || !e->name) return -1;
    ++list->count;
    return 0;
}

static void free_entries(struct entries *list)
{
    for (size_t i = 0; i < list->count; ++i) {
        free(list->items[i].key); free(list->items[i].name); free(list->items[i].data);
    }
    free(list->items);
    memset(list, 0, sizeof(*list));
}

/* keys below Software that are compared (path relative to the root, "Software\..."), see the top of the file:
 * 1 their values count, 2 only the way down to a key whose values count, 0 neither */
static int compared(const WCHAR *key)
{
    static const WCHAR *const skipped[] = {L"Software\\Classes", L"Software\\Wine", L"Software\\Wow6432Node",
                                           L"Software\\Policies"};
    static const WCHAR *const kept[] = {L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall",
                                        L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths"};
    for (unsigned i = 0; i < ARRAYSIZE(skipped); ++i) {
        size_t n = wcslen(skipped[i]);
        if (!_wcsnicmp(key, skipped[i], n) && (!key[n] || key[n] == '\\')) return 0;
    }
    if (!_wcsnicmp(key, L"Software\\Microsoft", 18) && (!key[18] || key[18] == '\\')) {
        size_t length = wcslen(key);
        for (unsigned i = 0; i < ARRAYSIZE(kept); ++i) {
            size_t n = wcslen(kept[i]);
            if (length >= n && !_wcsnicmp(key, kept[i], n) && (!key[n] || key[n] == '\\')) return 1;  /* in it */
            if (length < n && !_wcsnicmp(key, kept[i], length) && kept[i][length] == '\\') return 2;   /* above it */
        }
        return 0;
    }
    return 1;
}

enum { MAX_DEPTH = 24 };
static int walk(struct entries *list, char root, HKEY hive, REGSAM view, WCHAR *path, size_t length, unsigned depth)
{
    HKEY key;
    const int values_count = compared(path) == 1;
    if (depth > MAX_DEPTH || RegOpenKeyExW(hive, path, 0, KEY_READ | view, &key)) return 0;
    DWORD subkeys = 0, values = 0, max_name = 0, max_value_name = 0, max_data = 0;
    if (RegQueryInfoKeyW(key, NULL, NULL, NULL, &subkeys, &max_name, NULL, &values, &max_value_name, &max_data, NULL,
                         NULL)) { RegCloseKey(key); return 0; }
    WCHAR *name = malloc((max_value_name + 2) * sizeof(WCHAR));
    BYTE *data = malloc(max_data + 2);
    int rc = 0;
    for (DWORD i = 0; values_count && name && data && i < values && !rc; ++i) {
        DWORD name_chars = max_value_name + 1, size = max_data, type = 0;
        if (RegEnumValueW(key, i, name, &name_chars, NULL, &type, data, &size)) continue;
        name[name_chars] = 0;
        rc = add_entry(list, root, path, name, type, data, size);
    }
    free(name); free(data);
    WCHAR *child = malloc((max_name + 2) * sizeof(WCHAR));
    for (DWORD i = 0; child && i < subkeys && !rc; ++i) {
        DWORD chars = max_name + 1;
        if (RegEnumKeyExW(key, i, child, &chars, NULL, NULL, NULL, NULL)) continue;
        if (length + 1 + chars + 1 >= 32768) continue;
        path[length] = '\\';
        memcpy(path + length + 1, child, (chars + 1) * sizeof(WCHAR));
        if (compared(path)) rc = walk(list, root, hive, view, path, length + 1 + chars, depth + 1);
        path[length] = 0;
    }
    free(child);
    RegCloseKey(key);
    return rc;
}

static int read_registry(struct entries *list)
{
    static WCHAR path[32768];
    static const struct { char root; HKEY hive; REGSAM view; } roots[] = {
        {'U', HKEY_CURRENT_USER, KEY_WOW64_64KEY},
        {'M', HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY},
        {'W', HKEY_LOCAL_MACHINE, KEY_WOW64_32KEY},
    };
    for (unsigned i = 0; i < ARRAYSIZE(roots); ++i) {
        wcscpy(path, L"Software");
        if (walk(list, roots[i].root, roots[i].hive, roots[i].view, path, 8, 0)) return -1;
    }
    return 0;
}

/* ---- the snapshot file: "<root>\t<key>\t<name>\t<type>\t<hash>" in UTF-8, one value per line ------------------ */

static int has_control(const WCHAR *text)
{
    for (; *text; ++text) if (*text < 32) return 1;
    return 0;
}

static int write_snapshot(const struct entries *list)
{
    CreateDirectoryW(L"Z:\\orbisdesk", NULL);
    CreateDirectoryW(FOLDER, NULL);
    HANDLE file = CreateFileW(SNAPSHOT L".new", GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return -1;
    static char line[3 * 32768 + 512];
    static char key[3 * 32768], name[3 * 32768];
    int ok = 1;
    DWORD wrote;
    ok = WriteFile(file, "OrbisRegistrySnapshot 1\n", 24, &wrote, NULL);
    for (size_t i = 0; ok && i < list->count; ++i) {
        const struct entry *e = &list->items[i];
        if (has_control(e->key) || has_control(e->name)) continue;   /* not in a seed anyway */
        utf8(e->key, key, sizeof(key));
        utf8(e->name, name, sizeof(name));
        int n = snprintf(line, sizeof(line), "%c\t%s\t%s\t%lu\t%016llx\n", e->root, key, name, (unsigned long)e->type,
                         (unsigned long long)e->hash);
        if (n < 0 || n >= (int)sizeof(line)) continue;
        ok = WriteFile(file, line, (DWORD)n, &wrote, NULL) && wrote == (DWORD)n;
    }
    CloseHandle(file);
    if (!ok) { DeleteFileW(SNAPSHOT L".new"); return -1; }
    return MoveFileExW(SNAPSHOT L".new", SNAPSHOT, MOVEFILE_REPLACE_EXISTING) ? 0 : -1;
}

/* the snapshot's lines as a sorted list of "<root>\t<key>\t<name>" (lower case) with their "<type>\t<hash>" */
struct seen { char *id; char *state; };
static int seen_order(const void *a, const void *b) { return strcmp(((const struct seen *)a)->id, ((const struct seen *)b)->id); }

static void lower_ascii(char *text) { for (; *text; ++text) if (*text >= 'A' && *text <= 'Z') *text += 32; }

static char *read_file(const WCHAR *path, DWORD *size)
{
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE) return NULL;
    LARGE_INTEGER length;
    char *text = NULL;
    if (GetFileSizeEx(file, &length) && length.QuadPart < (256 << 20) && (text = malloc((size_t)length.QuadPart + 1))) {
        DWORD got = 0;
        if (!ReadFile(file, text, (DWORD)length.QuadPart, &got, NULL) || got != (DWORD)length.QuadPart) {
            free(text); text = NULL;
        } else {
            text[got] = 0;
            *size = got;
        }
    }
    CloseHandle(file);
    return text;
}

static struct seen *read_snapshot(size_t *count, char **text_out)
{
    DWORD size = 0;
    char *text = read_file(SNAPSHOT, &size);
    if (!text || strncmp(text, "OrbisRegistrySnapshot 1\n", 24)) { free(text); return NULL; }
    size_t lines = 0;
    for (DWORD i = 0; i < size; ++i) if (text[i] == '\n') ++lines;
    struct seen *list = malloc((lines + 1) * sizeof(*list));
    size_t n = 0;
    for (char *line = text + 24, *next; list && line && *line; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        /* the id is the first three fields; the state the last two */
        char *tab = line;
        for (int fields = 0; tab && fields < 3; ++fields) tab = strchr(tab + (fields ? 1 : 0), '\t');
        if (!tab) continue;
        *tab = 0;
        lower_ascii(line);
        list[n].id = line;
        list[n].state = tab + 1;
        ++n;
    }
    if (list) qsort(list, n, sizeof(*list), seen_order);
    *count = n;
    *text_out = text;
    return list;
}

/* ---- capture ----------------------------------------------------------------------------------- */

static const char *root_name(char root) { return root == 'U' ? "HKCU" : root == 'M' ? "HKLM" : "HKLM32"; }

/* a value a seed can hold, as its seed line ("name"=string:"..." or "name"=dword:N, @ for the key's default value);
 * 0 when it cannot */
static int seed_line(const struct entry *e, char *out, size_t size)
{
    char name[SEED_NAME_CHARS * 4 + 8], quoted_name[SEED_NAME_CHARS * 8 + 8];
    if (wcslen(e->name) > SEED_NAME_CHARS || wcslen(e->key) > SEED_KEY_CHARS || wcschr(e->key, ']') ||
        has_control(e->key) || has_control(e->name))
        return 0;
    utf8(e->name, name, sizeof(name));
    size_t n = 0;
    for (const char *p = name; *p && n + 3 < sizeof(quoted_name); ++p) {
        if (*p == '\\' || *p == '"') quoted_name[n++] = '\\';
        quoted_name[n++] = *p;
    }
    quoted_name[n] = 0;
    /* the default value (no name): American McGee's Alice keeps its CD key in ergc's */
    char shown[sizeof(quoted_name) + 2];
    if (e->name[0]) snprintf(shown, sizeof(shown), "\"%s\"", quoted_name);
    else snprintf(shown, sizeof(shown), "@");
    if (e->type == REG_DWORD && e->size == 4) {
        DWORD v;
        memcpy(&v, e->data, 4);
        return snprintf(out, size, "%s=dword:0x%lx", shown, (unsigned long)v) < (int)size;
    }
    if ((e->type == REG_SZ || e->type == REG_EXPAND_SZ) && e->data && e->size % 2 == 0) {
        size_t chars = e->size / 2;
        WCHAR *text = calloc(chars + 1, sizeof(WCHAR));
        if (!text) return 0;
        memcpy(text, e->data, e->size);
        text[chars] = 0;   /* a value may end without its terminator */
        int fits = wcslen(text) <= SEED_TEXT_CHARS;
        static char value[SEED_TEXT_CHARS * 4 + 8], escaped[SEED_TEXT_CHARS * 8 + 8];
        if (fits) utf8(text, value, sizeof(value));
        free(text);
        if (!fits) return 0;
        size_t m = 0;
        for (const char *p = value; *p && m + 3 < sizeof(escaped); ++p) {
            char c = *p;
            if (c == '\\' || c == '"') { escaped[m++] = '\\'; escaped[m++] = c; }
            else if (c == '\n') { escaped[m++] = '\\'; escaped[m++] = 'n'; }
            else if (c == '\r') { escaped[m++] = '\\'; escaped[m++] = 'r'; }
            else if (c == '\t') { escaped[m++] = '\\'; escaped[m++] = 't'; }
            else if ((unsigned char)c < 32) return 0;
            else escaped[m++] = c;
        }
        escaped[m] = 0;
        return snprintf(out, size, "%s=string:\"%s\"", shown, escaped) < (int)size;
    }
    return 0;
}

/* the vendor of a key: "Software\<vendor>", or the Uninstall/App Paths entry itself */
static size_t vendor_length(const WCHAR *key)
{
    const WCHAR *p = wcschr(key, '\\');
    if (!p) return wcslen(key);
    const WCHAR *q = wcschr(p + 1, '\\');
    if (!_wcsnicmp(key, L"Software\\Microsoft\\", 19)) {
        /* Software\Microsoft\Windows\CurrentVersion\Uninstall\<entry> */
        const WCHAR *r = q;
        for (int i = 0; r && i < 3; ++i) r = wcschr(r + 1, '\\');
        if (r) { const WCHAR *s = wcschr(r + 1, '\\'); return s ? (size_t)(s - key) : wcslen(key); }
        return wcslen(key);
    }
    return q ? (size_t)(q - key) : wcslen(key);
}

static int mentions(const struct entry *e, const WCHAR *folder)
{
    if ((e->type != REG_SZ && e->type != REG_EXPAND_SZ) || !e->data || e->size < 2) return 0;
    size_t chars = e->size / 2, n = wcslen(folder);
    while (n > 3 && folder[n - 1] == '\\') --n;   /* C:\Games\X\ and C:\Games\X alike */
    const WCHAR *text = (const WCHAR *)e->data;
    for (size_t i = 0; i + n <= chars; ++i) if (!_wcsnicmp(text + i, folder, n)) return 1;
    return 0;
}

struct candidate { const struct entry *e; int rank; char *line; };
static int key_order(const struct candidate *x, const struct candidate *y)
{
    if (x->e->root != y->e->root) return x->e->root - y->e->root;
    int c = _wcsicmp(x->e->key, y->e->key);
    return c ? c : _wcsicmp(x->e->name, y->e->name);
}
/* by rank, to choose; then the chosen ones by key, to write each section once */
static int candidate_order(const void *a, const void *b)
{
    const struct candidate *x = *(const struct candidate *const *)a, *y = *(const struct candidate *const *)b;
    if (x->rank != y->rank) return x->rank - y->rank;
    return key_order(x, y);
}
static int chosen_order(const void *a, const void *b)
{
    const struct candidate *x = *(const struct candidate *const *)a, *y = *(const struct candidate *const *)b;
    if (x->rank < 0 && y->rank >= 0) return -1;   /* chosen first */
    if (y->rank < 0 && x->rank >= 0) return 1;
    if (x->rank >= 0) return 0;
    if (x->e->root != y->e->root) return x->e->root - y->e->root;
    int c = _wcsicmp(x->e->key, y->e->key);
    return c ? c : _wcsicmp(x->e->name, y->e->name);
}

/* "[section]" and "name" pairs an existing seed sets, lower case, for "add missing" */
struct existing { char **items; size_t count; size_t values; };
static void read_existing(const WCHAR *path, struct existing *out, char **text_out)
{
    memset(out, 0, sizeof(*out));
    DWORD size = 0;
    char *text = read_file(path, &size);
    *text_out = text;
    if (!text) return;
    char *copy = _strdup(text);
    if (!copy) return;
    char section[2048] = "";
    size_t capacity = 0;
    for (char *line = copy, *next; line && *line; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        while (*line == ' ' || *line == '\t') ++line;
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\r' || line[n - 1] == ' ' || line[n - 1] == '\t')) line[--n] = 0;
        if (!*line || *line == ';' || *line == '#') continue;
        if (*line == '[') { snprintf(section, sizeof(section), "%s", line); lower_ascii(section); continue; }
        if (*line == '@') line[1] = 0;   /* the key's default value */
        else {
            if (*line != '"') continue;
            char *end = line + 1;
            while (*end && *end != '"') end += *end == '\\' && end[1] ? 2 : 1;
            if (!*end) continue;
            end[1] = 0;
        }
        char id[4096];
        snprintf(id, sizeof(id), "%s%s", section, line);
        lower_ascii(id);
        if (out->count == capacity) {
            capacity = capacity ? capacity * 2 : 64;
            char **more = realloc(out->items, capacity * sizeof(*more));
            if (!more) break;
            out->items = more;
        }
        out->items[out->count++] = _strdup(id);
        ++out->values;
    }
    free(copy);
}
static int existing_has(const struct existing *ex, const char *section, const char *line)
{
    char id[4096];
    if (*line == '@') snprintf(id, sizeof(id), "%s@", section);   /* the key's default value */
    else {
        const char *end = line + 1;
        while (*end && *end != '"') end += *end == '\\' && end[1] ? 2 : 1;
        snprintf(id, sizeof(id), "%s%.*s", section, (int)(end - line + 1), line);
    }
    lower_ascii(id);
    for (size_t i = 0; i < ex->count; ++i) if (ex->items[i] && !strcmp(ex->items[i], id)) return 1;
    return 0;
}

static int write_seed(const WCHAR *folder, int alone, struct candidate **all, size_t count, unsigned *written,
                      unsigned *left_out)
{
    WCHAR path[MAX_PATH * 2];
    size_t length = wcslen(folder);
    swprintf(path, ARRAYSIZE(path), L"%ls%lsregistry.seed", folder, length && folder[length - 1] == '\\' ? L"" : L"\\");
    struct existing ex;
    char *old = NULL;
    read_existing(path, &ex, &old);
    /* rank for this folder: 0 a value naming it, 1 the same vendor's other values, 2 other values, 3 another
     * program's Uninstall or App Paths entry */
    for (size_t i = 0; i < count; ++i) all[i]->rank = 2;
    for (size_t i = 0; i < count; ++i)
        if (mentions(all[i]->e, folder)) all[i]->rank = 0;
    for (size_t i = 0; i < count; ++i) {
        if (all[i]->rank != 0) continue;
        size_t v = vendor_length(all[i]->e->key);
        for (size_t j = 0; j < count; ++j)
            if (all[j]->rank > 1 && all[j]->e->root == all[i]->e->root && vendor_length(all[j]->e->key) == v &&
                !_wcsnicmp(all[j]->e->key, all[i]->e->key, v))
                all[j]->rank = 1;
    }
    for (size_t i = 0; i < count; ++i)
        if (all[i]->rank == 2 && !_wcsnicmp(all[i]->e->key, L"Software\\Microsoft\\", 19)) all[i]->rank = 3;
    qsort(all, count, sizeof(*all), candidate_order);
    /* only this game's values: those naming its folder and the rest of their vendor's keys (ranks 0 and 1). The others
     * too only for the one game of the capture, when a value names its folder: 05.25 run-0035 gave Soul Reaver's keys
     * to SeaMonkey and VLC, whose old shortcuts joined the library with it */
    int mine_only = !alone || !count || all[0]->rank != 0;

    size_t budget = ex.values < SEED_MAX_VALUES ? SEED_MAX_VALUES - ex.values : 0, bytes = old ? strlen(old) : 0;
    char *out = malloc(SEED_MAX_BYTES + 1);
    size_t n = 0;
    *written = *left_out = 0;
    if (!out) { free(old); return -1; }
    SYSTEMTIME now;
    GetLocalTime(&now);
    n += (size_t)snprintf(out + n, SEED_MAX_BYTES - n,
                          "%s; Added by OrbisDesk after an install on %04u-%02u-%02u %02u:%02u: the registry values the "
                          "installer wrote\n; (registry-seed.exe; docs/STEAM_REGISTRY_SEEDS.md). Private: may hold a CD key.\n",
                          bytes ? "\n" : "", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute);
    char section[SEED_KEY_CHARS * 4 + 16] = "", current[SEED_KEY_CHARS * 4 + 16] = "";
    /* choose, by rank, within the value and size budget (a section line counted for each value: the most it takes) */
    size_t planned = bytes + n;
    for (size_t i = 0; i < count; ++i) {
        struct candidate *c = all[i];
        char key[SEED_KEY_CHARS * 4 + 4];
        utf8(c->e->key, key, sizeof(key));
        snprintf(section, sizeof(section), "[%s\\%s]", root_name(c->e->root), key);
        lower_ascii(section);
        if (existing_has(&ex, section, c->line) || (mine_only && c->rank > 1)) continue;
        size_t need = strlen(c->line) + strlen(section) + 4;
        if (!budget || planned + need >= SEED_MAX_BYTES) { ++*left_out; continue; }
        planned += need;
        c->rank = -1 - c->rank;   /* chosen */
        --budget;
    }
    qsort(all, count, sizeof(*all), chosen_order);
    for (size_t i = 0; i < count && all[i]->rank < 0; ++i) {
        struct candidate *c = all[i];
        char key[SEED_KEY_CHARS * 4 + 4];
        utf8(c->e->key, key, sizeof(key));
        snprintf(section, sizeof(section), "[%s\\%s]", root_name(c->e->root), key);
        if (_stricmp(section, current)) {
            n += (size_t)snprintf(out + n, SEED_MAX_BYTES - n, "%s%s\n", *written ? "\n" : "", section);
            strcpy(current, section);
        }
        n += (size_t)snprintf(out + n, SEED_MAX_BYTES - n, "%s\n", c->line);
        ++*written;
        c->rank = -1 - c->rank;   /* back to its rank, for the next folder */
    }
    int rc = 0;
    if (*written) {
        HANDLE file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        DWORD wrote = 0;
        rc = file == INVALID_HANDLE_VALUE || !WriteFile(file, out, (DWORD)n, &wrote, NULL) || wrote != n ? -1 : 0;
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    }
    for (size_t i = 0; i < ex.count; ++i) free(ex.items[i]);
    free(ex.items);
    free(out);
    free(old);
    return rc;
}

static int capture(int count, WCHAR **folders)
{
    size_t seen_count = 0;
    char *snapshot_text = NULL;
    struct seen *seen = read_snapshot(&seen_count, &snapshot_text);
    if (!seen) { say("PWREGSEED capture snapshot=none"); return 0; }
    struct entries now = {0};
    now.keep_data = 1;
    if (read_registry(&now)) { say("PWREGSEED capture failed=registry"); free(seen); free(snapshot_text); return 1; }
    /* the values added or changed since the snapshot, that a seed can hold */
    struct candidate *pool = calloc(now.count ? now.count : 1, sizeof(*pool));
    struct candidate **all = calloc(now.count ? now.count : 1, sizeof(*all));
    static char line[SEED_TEXT_CHARS * 8 + SEED_NAME_CHARS * 8 + 64];
    size_t changed = 0, usable = 0;
    static char id[3 * 32768 * 2 + 8], key8[3 * 32768], name8[3 * 32768], state[64];
    for (size_t i = 0; pool && all && i < now.count; ++i) {
        const struct entry *e = &now.items[i];
        if (has_control(e->key) || has_control(e->name)) continue;
        utf8(e->key, key8, sizeof(key8));
        utf8(e->name, name8, sizeof(name8));
        snprintf(id, sizeof(id), "%c\t%s\t%s", e->root, key8, name8);
        lower_ascii(id);
        snprintf(state, sizeof(state), "%lu\t%016llx", (unsigned long)e->type, (unsigned long long)e->hash);
        struct seen probe = {id, NULL};
        const struct seen *was = bsearch(&probe, seen, seen_count, sizeof(*seen), seen_order);
        if (was && !strcmp(was->state, state)) continue;
        ++changed;
        if (!seed_line(e, line, sizeof(line)) || !(pool[usable].line = _strdup(line))) continue;
        pool[usable].e = e;
        all[usable] = &pool[usable];
        ++usable;
    }
    say("PWREGSEED capture values=%llu changed=%llu usable=%llu folders=%d", (unsigned long long)now.count,
        (unsigned long long)changed, (unsigned long long)usable, count);
    int failures = 0;
    for (int f = 0; f < count && usable; ++f) {
        unsigned written = 0, left_out = 0;
        DWORD attributes = GetFileAttributesW(folders[f]);
        char folder8[MAX_PATH * 3];
        utf8(folders[f], folder8, sizeof(folder8));
        if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
            say("PWREGSEED seed folder=%s missing=1", folder8);
            continue;
        }
        int rc = write_seed(folders[f], count == 1, all, usable, &written, &left_out);
        say("PWREGSEED seed folder=%s written=%u left_out=%u ok=%d", folder8, written, left_out, rc == 0);
        if (rc) ++failures;
    }
    /* the snapshot is used up: the next install takes a new one */
    DeleteFileW(SNAPSHOT);
    for (size_t i = 0; pool && i < usable; ++i) free(pool[i].line);
    free(pool); free(all); free(seen); free(snapshot_text);
    free_entries(&now);
    return failures ? 1 : 0;
}

static int snapshot(void)
{
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (GetFileAttributesExW(SNAPSHOT, GetFileExInfoStandard, &data)) {
        FILETIME now;
        GetSystemTimeAsFileTime(&now);
        ULARGE_INTEGER a, b;
        a.LowPart = data.ftLastWriteTime.dwLowDateTime; a.HighPart = data.ftLastWriteTime.dwHighDateTime;
        b.LowPart = now.dwLowDateTime; b.HighPart = now.dwHighDateTime;
        if (b.QuadPart > a.QuadPart && b.QuadPart - a.QuadPart < (ULONGLONG)SNAPSHOT_DAYS * 864000000000ULL) {
            say("PWREGSEED snapshot kept=1");   /* an earlier install's changes are not captured yet */
            return 0;
        }
    }
    struct entries list = {0};
    DWORD started = GetTickCount();
    int rc = read_registry(&list) || write_snapshot(&list) ? 1 : 0;
    say("PWREGSEED snapshot values=%llu ms=%lu ok=%d", (unsigned long long)list.count,
        (unsigned long)(GetTickCount() - started), !rc);
    free_entries(&list);
    return rc;
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR runtime_command, int show)
{
    (void)instance; (void)previous; (void)runtime_command; (void)show;
    int argc = 0;
    WCHAR **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv || argc < 2) return 2;
    CreateDirectoryW(L"Z:\\orbisdesk", NULL);
    CreateDirectoryW(FOLDER, NULL);
    int rc = 2;
    if (!_wcsicmp(argv[1], L"/snapshot")) rc = snapshot();
    else if (!_wcsicmp(argv[1], L"/capture")) rc = capture(argc - 2, argv + 2);
    LocalFree(argv);
    return rc;
}
