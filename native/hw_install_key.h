/* SPDX-License-Identifier: MIT */
/* Issue 386: one name per install for the programs many games share. Settings are kept by the EXE's file name
 * (C:\orbis\padmaps\<exe>.ini, C:\orbis\steam-layouts\<exe>.app, overlay.ini's <setting>.<exe>), but every GOG DOS game
 * starts as DOSBOX\DOSBox.exe, so one game's settings were every one's. For a shared launcher the key is
 * "<exe>@<install>":
 *   Z:\orbisdesk\gog-games\<product id>\...            @gog-<product id>
 *   Z:\orbisdesk\epic-games\<folder>\..., ?:\Epic Games\<folder>\...   @epic-<folder, lower case>
 *   anything else                                    @<FNV-1a of the game folder, lower case, 8 hex digits>
 * The game folder is the EXE's, or its parent when the EXE sits in the launcher's own subfolder (DOSBOX\). Every
 * other program keeps its EXE name. Readers look for the install's file first, then the EXE's (hw_install_shared_of).
 *
 * Shared launchers: DOSBox.exe, dosbox-x.exe and scummvm.exe, and any EXE seen started from two game folders
 * (hw_install_note, which keeps C:\orbis\launchers.txt: "<exe> <folder hash>" for the first folder seen, then
 * "<exe> shared"). Once an EXE is shared, the settings kept under its name are its installs' fallback.
 * C and C++ (native/steam/steam_layouts.inc.cpp). */
#ifndef ORBISDESK_HW_INSTALL_KEY_H
#define ORBISDESK_HW_INSTALL_KEY_H

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#ifndef HW_INSTALL_SHARED_FILE  /* a host test points it elsewhere */
#define HW_INSTALL_SHARED_FILE "/data/wine-prefix/drive_c/orbis/launchers.txt"
#endif

enum {HW_INSTALL_KEY_MAX = 96, HW_INSTALL_FILE_MAX = 16384};

static inline const char *hw_install_base(const char *path)
{
    const char *base = path;
    for (const char *at = path; at && *at; at++)
        if (*at == '\\' || *at == '/') base = at + 1;
    return base ? base : "";
}

/* launchers.txt's line for `base` ("shared", or a folder hash) into `value`; 0 when it has none. The last line wins. */
static inline int hw_install_listed(const char *base, char *value, size_t size)
{
    char line[160], name[100], word[24];
    int found = 0;
    FILE *file = fopen(HW_INSTALL_SHARED_FILE, "r");
    if (!file) return 0;
    while (fgets(line, sizeof(line), file))
        if (sscanf(line, "%99s %23s", name, word) == 2 && !strcasecmp(name, base)) {
            snprintf(value, size, "%s", word);
            found = 1;
            if (!strcmp(word, "shared")) break;
        }
    fclose(file);
    return found;
}

/* the launchers that run many games, by their EXE name: the built-in ones and those launchers.txt marks shared */
static inline int hw_install_launcher(const char *base)
{
    static const char *const launchers[] = {"dosbox.exe", "dosbox-x.exe", "scummvm.exe"};
    char value[24];
    for (size_t i = 0; i < sizeof(launchers) / sizeof(launchers[0]); i++)
        if (!strcasecmp(base, launchers[i])) return 1;
    return hw_install_listed(base, value, sizeof(value)) && !strcmp(value, "shared");
}

/* a folder name as part of a file name: lower case, [a-z0-9._-] kept, the rest '_'; 0 when empty or too long */
static inline int hw_install_part(const char *from, size_t length, char *out, size_t size)
{
    size_t n = 0;
    if (!length || length >= size || length > 40) return 0;
    for (size_t i = 0; i < length; i++) {
        char c = from[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        out[n++] = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_' ? c : '_';
    }
    out[n] = 0;
    return 1;
}

/* `path`'s folder, lower case with backslashes, into `folder`; 0 for a bare name or one too long */
static inline int hw_install_folder(const char *path, const char *base, char *folder, size_t size)
{
    size_t length;
    if (base == path) return 0;
    length = (size_t)(base - path - 1);
    if (length >= size) return 0;
    for (size_t i = 0; i < length; i++) {
        char c = path[i] == '/' ? '\\' : path[i];
        folder[i] = c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
    }
    folder[length] = 0;
    return 1;
}

/* the game folder's hash: the EXE's folder, or its parent when the EXE sits in its own subfolder (DOSBOX\DOSBox.exe) */
static inline uint32_t hw_install_hash(const char *folder, const char *base)
{
    char stem[48];
    const char *last = strrchr(folder, '\\'), *dot = strrchr(base, '.');
    size_t length = strlen(folder), stem_length = dot ? (size_t)(dot - base) : strlen(base);
    uint32_t hash = 2166136261u;
    if (stem_length < sizeof(stem)) {
        for (size_t i = 0; i < stem_length; i++) stem[i] = base[i] >= 'A' && base[i] <= 'Z' ? (char)(base[i] - 'A' + 'a') : base[i];
        stem[stem_length] = 0;
        if (last && last > folder && !strcmp(last + 1, stem)) length = (size_t)(last - folder);
    }
    for (size_t i = 0; i < length; i++) hash = (hash ^ (uint8_t)folder[i]) * 16777619u;
    return hash;
}

/* `path`'s key into `out`: "<exe>@<install>" for a shared launcher (1), else the EXE's name (0) */
static inline int hw_install_key(const char *path, char *out, size_t size)
{
    const char *base = hw_install_base(path);
    char folder[400], id[56], part[44];
    const char *at;
    if (!size) return 0;
    snprintf(out, size, "%s", base);
    if (base == path || !hw_install_folder(path, base, folder, sizeof(folder)) || !hw_install_launcher(base)) return 0;
    id[0] = 0;
    if ((at = strstr(folder, "\\orbisdesk\\gog-games\\")) && (at += 21, hw_install_part(at, strcspn(at, "\\"), part, sizeof(part))))
        snprintf(id, sizeof(id), "gog-%s", part);
    else if (((at = strstr(folder, "\\orbisdesk\\epic-games\\")) && (at += 22)) ||
             ((at = strstr(folder, "\\epic games\\")) && (at += 12))) {
        if (hw_install_part(at, strcspn(at, "\\"), part, sizeof(part))) snprintf(id, sizeof(id), "epic-%s", part);
    }
    if (!id[0]) snprintf(id, sizeof(id), "%08x", (unsigned)hw_install_hash(folder, base));
    if (snprintf(out, size, "%s@%s", base, id) >= (int)size) {
        snprintf(out, size, "%s", base);
        return 0;
    }
    return 1;
}

/* A program started from `path`: the first game folder an EXE runs from is noted in launchers.txt, and a second one
 * marks it shared. Windows' own folder (C:\windows\) is not a game's. 1 when this start made it shared. */
static inline int hw_install_note(const char *path)
{
    const char *base = hw_install_base(path);
    char folder[400], value[24], seen[12];
    FILE *file;
    long size;
    int shared;
    if (!path || base == path || !base[0] || strlen(base) > 63 || strpbrk(base, " \t\r\n") ||
        !hw_install_folder(path, base, folder, sizeof(folder)) || strstr(folder, ":\\windows\\") || hw_install_launcher(base))
        return 0;
    snprintf(seen, sizeof(seen), "%08x", (unsigned)hw_install_hash(folder, base));
    if (hw_install_listed(base, value, sizeof(value)) && !strcmp(value, seen)) return 0;
    shared = hw_install_listed(base, value, sizeof(value));
    if (!(file = fopen(HW_INSTALL_SHARED_FILE, "a"))) return 0;
    size = fseek(file, 0, SEEK_END) ? -1 : ftell(file);
    if (size >= 0 && size < HW_INSTALL_FILE_MAX) fprintf(file, "%s %s\n", base, shared ? "shared" : seen);
    else shared = 0;
    fclose(file);
    return shared;
}

/* the EXE name of a key: "DOSBox.exe@gog-1207658730" -> "DOSBox.exe" into `out`; 0 when `key` names no install */
static inline int hw_install_shared_of(const char *key, char *out, size_t size)
{
    const char *at = strchr(key, '@');
    if (!at || at == key || (size_t)(at - key) >= size) return 0;
    snprintf(out, size, "%.*s", (int)(at - key), key);
    return 1;
}

/* the EXE a name is for: a key's launcher, else the name itself */
static inline void hw_install_exe(const char *name, char *out, size_t size)
{
    if (!hw_install_shared_of(name, out, size)) snprintf(out, size, "%s", name);
}

#endif
