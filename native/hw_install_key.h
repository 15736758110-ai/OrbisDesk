/* SPDX-License-Identifier: MIT */
/* Issue 386: one name per install for the programs many games share. Settings are kept by the EXE's file name
 * (C:\orbis\padmaps\<exe>.ini, C:\orbis\steam-layouts\<exe>.app), but every GOG DOS game starts as DOSBOX\DOSBox.exe,
 * so one game's key map was every one's. For a shared launcher the key is "<exe>@<install>":
 *   Z:\orbisdesk\gog-games\<product id>\...            @gog-<product id>
 *   Z:\orbisdesk\epic-games\<folder>\..., ?:\Epic Games\<folder>\...   @epic-<folder, lower case>
 *   anything else                                    @<FNV-1a of the game folder, lower case, 8 hex digits>
 * The game folder is the EXE's, or its parent when the EXE sits in the launcher's own subfolder (DOSBOX\). Every
 * other program keeps its EXE name. Readers look for the install's file first, then the EXE's (hw_install_shared_of).
 * C and C++ (native/steam/steam_layouts.inc.cpp). */
#ifndef ORBISDESK_HW_INSTALL_KEY_H
#define ORBISDESK_HW_INSTALL_KEY_H

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

enum {HW_INSTALL_KEY_MAX = 96};

static inline const char *hw_install_base(const char *path)
{
    const char *base = path;
    for (const char *at = path; at && *at; at++)
        if (*at == '\\' || *at == '/') base = at + 1;
    return base ? base : "";
}

/* the launchers that run many games, by their EXE name */
static inline int hw_install_launcher(const char *base)
{
    static const char *const launchers[] = {"dosbox.exe", "dosbox-x.exe", "scummvm.exe"};
    for (size_t i = 0; i < sizeof(launchers) / sizeof(launchers[0]); i++)
        if (!strcasecmp(base, launchers[i])) return 1;
    return 0;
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

/* `path`'s key into `out`: "<exe>@<install>" for a shared launcher (1), else the EXE's name (0) */
static inline int hw_install_key(const char *path, char *out, size_t size)
{
    const char *base = hw_install_base(path);
    char folder[400], id[56], part[44];
    size_t length;
    const char *at;
    if (!size) return 0;
    snprintf(out, size, "%s", base);
    if (base == path || !hw_install_launcher(base)) return 0;
    length = (size_t)(base - path - 1);
    if (length >= sizeof(folder)) return 0;
    for (size_t i = 0; i < length; i++) {
        char c = path[i] == '/' ? '\\' : path[i];
        folder[i] = c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
    }
    folder[length] = 0;
    id[0] = 0;
    if ((at = strstr(folder, "\\orbisdesk\\gog-games\\")) && (at += 21, hw_install_part(at, strcspn(at, "\\"), part, sizeof(part))))
        snprintf(id, sizeof(id), "gog-%s", part);
    else if (((at = strstr(folder, "\\orbisdesk\\epic-games\\")) && (at += 22)) ||
             ((at = strstr(folder, "\\epic games\\")) && (at += 12))) {
        if (hw_install_part(at, strcspn(at, "\\"), part, sizeof(part))) snprintf(id, sizeof(id), "epic-%s", part);
    }
    if (!id[0]) {
        /* the launcher's own subfolder (DOSBOX\DOSBox.exe): the game is its parent */
        char stem[48];
        const char *last = strrchr(folder, '\\'), *dot = strrchr(base, '.');
        size_t stem_length = dot ? (size_t)(dot - base) : strlen(base);
        uint32_t hash = 2166136261u;
        if (stem_length < sizeof(stem)) {
            for (size_t i = 0; i < stem_length; i++) stem[i] = base[i] >= 'A' && base[i] <= 'Z' ? (char)(base[i] - 'A' + 'a') : base[i];
            stem[stem_length] = 0;
            if (last && last > folder && !strcmp(last + 1, stem)) length = (size_t)(last - folder);
        }
        for (size_t i = 0; i < length; i++) hash = (hash ^ (uint8_t)folder[i]) * 16777619u;
        snprintf(id, sizeof(id), "%08x", (unsigned)hash);
    }
    if (snprintf(out, size, "%s@%s", base, id) >= (int)size) {
        snprintf(out, size, "%s", base);
        return 0;
    }
    return 1;
}

/* the EXE name of a key: "DOSBox.exe@gog-1207658730" -> "DOSBox.exe" into `out`; 0 when `key` names no install */
static inline int hw_install_shared_of(const char *key, char *out, size_t size)
{
    const char *at = strchr(key, '@');
    if (!at || at == key || (size_t)(at - key) >= size) return 0;
    snprintf(out, size, "%.*s", (int)(at - key), key);
    return 1;
}

#endif
