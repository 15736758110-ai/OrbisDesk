/* SPDX-License-Identifier: MIT */
/* A Windows path as the console's Unix one, the rules of native/wine_hardware.c windows_unix_path: C: is the prefix's
 * drive_c, D:..K: the USB disks at /mnt/usb0..7, L: the optical disc at /mnt/disc and Z: /data (where Steam games and
 * imports live: Z:\orbisdesk\...). 0 for any other drive or a path too long. */
#ifndef ORBISDESK_HW_WINPATH_H
#define ORBISDESK_HW_WINPATH_H

#include <stdio.h>
#include <string.h>

static inline int hw_windows_unix_path(const char *windows_path, char *out, size_t size)
{
    char drive;
    size_t n;
    int written;
    if (!windows_path || !windows_path[0] || windows_path[1] != ':' || !size) return 0;
    drive = (char)(windows_path[0] | 0x20);
    if (drive == 'c') written = snprintf(out, size, "/data/wine-prefix/drive_c");
    else if (drive >= 'd' && drive <= 'k') written = snprintf(out, size, "/mnt/usb%d", drive - 'd');
    else if (drive == 'l') written = snprintf(out, size, "/mnt/disc");
    else if (drive == 'z') written = snprintf(out, size, "/data");
    else return 0;
    if (written < 0 || (size_t)written >= size) return 0;
    n = (size_t)written;
    for (const char *at = windows_path + 2; *at; ++at) {
        if (n >= size - 1) return 0;
        out[n++] = *at == '\\' ? '/' : *at;
    }
    out[n] = 0;
    return 1;
}

/* the Unix folder of a Windows program path, and the program's name without its extension; 0 when it has none */
static inline int hw_windows_program_folder(const char *windows_exe, char *folder, size_t folder_size, char *stem,
                                            size_t stem_size)
{
    char unix_path[512];
    const char *slash, *base, *dot;
    if (!hw_windows_unix_path(windows_exe, unix_path, sizeof(unix_path))) return 0;
    slash = NULL;
    for (const char *at = unix_path; *at; at++)
        if (*at == '/') slash = at;
    if (!slash || !slash[1]) return 0;
    base = slash + 1;
    dot = NULL;
    for (const char *at = base; *at; at++)
        if (*at == '.') dot = at;
    if (snprintf(folder, folder_size, "%.*s", (int)(slash - unix_path), unix_path) >= (int)folder_size) return 0;
    const int stem_length = dot && dot > base ? (int)(dot - base) : (int)strlen(base);
    if (snprintf(stem, stem_size, "%.*s", stem_length, base) >= (int)stem_size) return 0;
    return 1;
}

#endif
