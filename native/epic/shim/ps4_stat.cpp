// SPDX-License-Identifier: GPL-3.0-or-later
// The kernel's struct stat (FreeBSD 9's, 32-bit inode numbers) read by hand: dev 0, ino 4, mode 8, nlink 10, uid 12,
// gid 16, rdev 20, atim 24, mtim 40, ctim 56, size 72, blocks 80, blksize 88. See ps4_stat.h.
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdint>

#include <orbis/libkernel.h>

namespace {

// a libkernel error (0x80020000 + errno) as errno; -1 back
int Fail(int rc) {
  const unsigned code = static_cast<unsigned>(rc);
  errno = code >= 0x80020000u && code < 0x80020100u ? static_cast<int>(code - 0x80020000u) : EIO;
  return -1;
}

void Fill(const unsigned char* wire, struct stat* out) {
  std::uint32_t dev = 0, ino = 0, uid = 0, gid = 0, rdev = 0, blksize = 0;
  std::uint16_t mode = 0, nlink = 0;
  std::int64_t size = 0, blocks = 0, sec = 0, nsec = 0, asec = 0, ansec = 0, csec = 0, cnsec = 0;
  memcpy(&dev, wire + 0, 4);
  memcpy(&ino, wire + 4, 4);
  memcpy(&mode, wire + 8, 2);
  memcpy(&nlink, wire + 10, 2);
  memcpy(&uid, wire + 12, 4);
  memcpy(&gid, wire + 16, 4);
  memcpy(&rdev, wire + 20, 4);
  memcpy(&asec, wire + 24, 8);
  memcpy(&ansec, wire + 32, 8);
  memcpy(&sec, wire + 40, 8);
  memcpy(&nsec, wire + 48, 8);
  memcpy(&csec, wire + 56, 8);
  memcpy(&cnsec, wire + 64, 8);
  memcpy(&size, wire + 72, 8);
  memcpy(&blocks, wire + 80, 8);
  memcpy(&blksize, wire + 88, 4);
  memset(out, 0, sizeof(*out));
  out->st_dev = dev;
  out->st_ino = ino;
  out->st_mode = mode;
  out->st_nlink = nlink;
  out->st_uid = uid;
  out->st_gid = gid;
  out->st_rdev = rdev;
  out->st_size = size;
  out->st_blocks = blocks;
  out->st_blksize = blksize;
  out->st_atim.tv_sec = asec;
  out->st_atim.tv_nsec = ansec;
  out->st_mtim.tv_sec = sec;
  out->st_mtim.tv_nsec = nsec;
  out->st_ctim.tv_sec = csec;
  out->st_ctim.tv_nsec = cnsec;
}

}  // namespace

extern "C" int orbisdesk_fstat(int fd, struct stat* out) {
  alignas(8) unsigned char wire[256] = {};
  const int rc = sceKernelFstat(fd, reinterpret_cast<OrbisKernelStat*>(wire));
  if (rc) return Fail(rc);
  Fill(wire, out);
  return 0;
}

extern "C" int orbisdesk_stat(const char* path, struct stat* out) {
  alignas(8) unsigned char wire[256] = {};
  const int rc = sceKernelStat(path, reinterpret_cast<OrbisKernelStat*>(wire));
  if (rc) return Fail(rc);
  Fill(wire, out);
  return 0;
}

// The link itself, never what it points to: opened without following it (as steam_storage.cpp's Directory). A link
// refuses that open (FreeBSD: EMLINK, others ELOOP) and is reported as a link.
extern "C" int orbisdesk_lstat(const char* path, struct stat* out) {
  const int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) {
    if (errno == EMLINK || errno == ELOOP) {
      memset(out, 0, sizeof(*out));
      out->st_mode = S_IFLNK | 0777;
      return 0;
    }
    return -1;
  }
  const int rc = orbisdesk_fstat(fd, out);
  const int saved = errno;
  close(fd);
  errno = saved;
  return rc;
}
