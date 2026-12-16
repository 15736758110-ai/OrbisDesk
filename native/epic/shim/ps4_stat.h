// SPDX-License-Identifier: GPL-3.0-or-later
// stat, fstat and lstat for Playden's Epic files on the console (tools/build-steam-hosted.py force-includes this into
// them; the host test doesn't). The SDK's struct stat is not the kernel's (native/steam/steam_install.h): its st_mode
// and st_size come back wrong, so 06.14's first Epic install found all 201 files the wrong size and called them
// corrupt. These read the kernel's own layout (native/epic/shim/ps4_stat.cpp), as OrbisDesk's storage code does.
#pragma once

#include <sys/stat.h>

#ifdef __cplusplus
extern "C" {
#endif
int orbisdesk_stat(const char* path, struct stat* out);
int orbisdesk_fstat(int fd, struct stat* out);
int orbisdesk_lstat(const char* path, struct stat* out);
#ifdef __cplusplus
}
#endif

// function-like: `struct stat` (no parenthesis after it) is left alone
#define stat(path, out) orbisdesk_stat(path, out)
#define fstat(fd, out) orbisdesk_fstat(fd, out)
#define lstat(path, out) orbisdesk_lstat(path, out)
