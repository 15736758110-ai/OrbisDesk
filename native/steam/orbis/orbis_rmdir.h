/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <errno.h>
#ifdef STEAM_HOST
#include <unistd.h>
static inline int pw_steam_rmdir(const char* path) { return ::rmdir(path); }
#else
#include <cstdint>
#include <orbis/libkernel.h>
static inline int pw_steam_rmdir(const char* path) {
  if (!path) { errno = EINVAL; return -1; }
  const auto result = sceKernelRmdir(path);
  if (result == 0) return 0;
  const auto code = static_cast<std::uint32_t>(result);
  errno = (code >> 16) == 0x8002 ? static_cast<int>(code & 0xffff) : EIO;
  return -1;
}
#endif
