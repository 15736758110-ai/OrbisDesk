// SPDX-License-Identifier: GPL-3.0-or-later
// S4's installer (steam_install.h).
#include "../../platform/ps4/pw_trace.h"  // diagnostic lines only with traces
#include "steam_install.h"
#include "steam_known_games.h"
#include "steam_shortcut.h"
#include "steam_storage.h"
#include <stdlib.h>
#include "orbis/orbis_rmdir.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <thread>

#include <mbedtls/sha1.h>

#include "steam/backend/cdn_client.h"
#include "steam/backend/depot_chunk.h"
#include "steam/backend/depot_manifest.h"
#include "steam/backend/gzip.h"
#include "steam/backend/json.h"

#ifdef STEAM_HOST
#include <sys/statvfs.h>
#else
// The kernel's struct statfs is FreeBSD 9's (native/disc_probe.c, W180, W218): f_bsize at 0x10,
// f_bavail at 0x30. The SDK's own struct (musl) doesn't match it.
extern "C" int kernel_fstatfs(int, void*) __asm__("_fstatfs");
#endif

namespace orbisdesk {
namespace steam = playden::steam;
namespace {

constexpr char kRecord[] = ".orbisdesk-install.json";
constexpr char kSeedFile[] = "registry.seed";
constexpr char kSeedStateFile[] = "registry.seed.state";
constexpr std::uint64_t kSpaceMargin = 512ull << 20;  // left free on the drive after an install

std::uint64_t NowMs() {
  timespec now{};
  clock_gettime(CLOCK_REALTIME, &now);
  return static_cast<std::uint64_t>(now.tv_sec) * 1000 + static_cast<std::uint64_t>(now.tv_nsec) / 1'000'000;
}

std::string Hex(const std::array<std::uint8_t, 20>& bytes) {
  static const char digits[] = "0123456789abcdef";
  std::string text;
  for (const auto b : bytes) {
    text.push_back(digits[b >> 4]);
    text.push_back(digits[b & 15]);
  }
  return text;
}

std::string Lower(std::string text) {
  for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

bool MakeParents(const std::string& path) {
  for (std::size_t slash = path.find('/', 1); slash != std::string::npos; slash = path.find('/', slash + 1)) {
    const std::string dir = path.substr(0, slash);
    if (mkdir(dir.c_str(), 0777) && errno != EEXIST) return false;
  }
  return true;
}

// The size of an open file. lseek, not fstat: the SDK's struct stat is not the kernel's (S1 01.00).
std::uint64_t FileSize(int fd) {
  const off_t end = lseek(fd, 0, SEEK_END);
  return end > 0 ? static_cast<std::uint64_t>(end) : 0;
}

bool ReadAt(int fd, std::uint8_t* data, std::size_t size, std::uint64_t offset) {
  std::size_t done = 0;
  while (done < size) {
    const ssize_t got = pread(fd, data + done, size - done, static_cast<off_t>(offset + done));
    if (got < 0 && errno == EINTR) continue;
    if (got <= 0) return false;
    done += static_cast<std::size_t>(got);
  }
  return true;
}

bool WriteAt(int fd, const std::vector<std::uint8_t>& data, std::uint64_t offset) {
  std::size_t done = 0;
  while (done < data.size()) {
    const ssize_t put = pwrite(fd, data.data() + done, data.size() - done, static_cast<off_t>(offset + done));
    if (put < 0 && errno == EINTR) continue;
    if (put <= 0) return false;
    done += static_cast<std::size_t>(put);
  }
  return true;
}

bool Sha1Of(const std::uint8_t* data, std::size_t size, const std::array<std::uint8_t, 20>& want) {
  std::array<std::uint8_t, 20> got{};
  mbedtls_sha1(data, size, got.data());
  return got == want;
}

bool FileSha1(const std::string& path, std::array<std::uint8_t, 20>* digest) {
  const int fd = open(path.c_str(), O_RDONLY);
  if (fd < 0) return false;
  mbedtls_sha1_context sha;
  mbedtls_sha1_init(&sha);
  mbedtls_sha1_starts(&sha);
  std::vector<std::uint8_t> buffer(1 << 20);
  bool ok = true;
  for (;;) {
    const ssize_t got = read(fd, buffer.data(), buffer.size());
    if (got < 0 && errno == EINTR) continue;
    if (got < 0) {
      ok = false;
      break;
    }
    if (got == 0) break;
    mbedtls_sha1_update(&sha, buffer.data(), static_cast<size_t>(got));
  }
  close(fd);
  if (ok) mbedtls_sha1_finish(&sha, digest->data());
  mbedtls_sha1_free(&sha);
  return ok;
}

std::string JsonText(const std::string& text) {
  std::string out = "\"";
  for (const unsigned char c : text) {
    if (c == '"' || c == '\\') out += '\\', out += static_cast<char>(c);
    else if (c < 0x20) {
      char escaped[8];
      snprintf(escaped, sizeof(escaped), "\\u%04x", c);
      out += escaped;
    } else out += static_cast<char>(c);
  }
  return out + "\"";
}

// One depot's manifest with its key.
struct Depot {
  steam::DepotManifest manifest;
  std::array<std::uint8_t, 32> key{};
};

// A file of the merged install: which depot's entry won.
struct Placement {
  std::size_t depot = 0;
  const steam::ManifestFile* file = nullptr;
};

}  // namespace

bool ParsePe(const std::function<bool(std::uint8_t*, std::size_t, std::uint64_t)>& read, LaunchCheck* check) {
  std::uint8_t dos[64];
  std::uint8_t pe[24];
  bool ok = read(dos, sizeof(dos), 0) && dos[0] == 'M' && dos[1] == 'Z';
  const std::uint32_t at = ok ? dos[0x3c] | dos[0x3d] << 8 | dos[0x3e] << 16 | static_cast<std::uint32_t>(dos[0x3f]) << 24 : 0;
  ok = ok && at < (1u << 20) && read(pe, sizeof(pe), at) && !memcmp(pe, "PE\0\0", 4);
  if (ok) {
    const unsigned machine = pe[4] | pe[5] << 8, sections = pe[6] | pe[7] << 8, optional = pe[20] | pe[21] << 8;
    check->arch = machine == 0x14c ? "x86" : machine == 0x8664 ? "x64" : "other";
    std::vector<std::uint8_t> table(static_cast<std::size_t>(sections) * 40);
    // a section table that can't be read leaves SteamStub unknown: not a PE read, rather than "no .bind"
    ok = sections <= 96 && read(table.data(), table.size(), at + 24 + optional);
    if (ok)
      for (unsigned i = 0; i < sections; ++i)
        if (!memcmp(table.data() + i * 40, ".bind\0", 6)) check->steamstub = true;
  }
  check->pe = ok;
  return ok;
}

namespace {

// The executable's PE machine and whether it carries SteamStub's .bind section.
void ReadExecutable(const std::string& path, LaunchCheck* check, std::size_t entry, NoteFn note) {
  const int fd = open(path.c_str(), O_RDONLY);
  if (fd < 0) {
    note("PWSTEAM install exe entry=%zu open errno=%d", entry, errno);
    return;
  }
  check->present = true;
  const bool ok =
      ParsePe([fd](std::uint8_t* data, std::size_t size, std::uint64_t offset) { return ReadAt(fd, data, size, offset); }, check);
  close(fd);
  note("PWSTEAM install exe entry=%zu pe=%d arch=%s steamstub=%d", entry, ok, check->arch.c_str(), check->steamstub);
}

}  // namespace

// What RunInstall starts from: the depot keys, the content servers and the manifests
struct Prepared {
  std::uint32_t app = 0;
  std::vector<std::uint32_t> depot_ids;  // plan.depots' ids, to tell the plan it was made for
  std::vector<steam::ContentServer> servers;
  std::vector<Depot> depots;
};

namespace {

std::vector<std::uint32_t> DepotIds(const InstallPlan& plan) {
  std::vector<std::uint32_t> ids;
  for (const auto& depot : plan.depots) ids.push_back(depot.id);
  return ids;
}

// The depot keys, the content servers and the manifests of `plan`. `step` names what failed, for the
// log; `failure` says it on screen.
bool PrepareDepots(const std::string& ca, steam::CmClient& cm, const playden::StoredSession& session, const InstallPlan& plan,
                   const std::atomic<bool>& cancel, NoteFn note, Prepared* out, const char** step, std::string* failure) {
  out->app = plan.app;
  out->depot_ids = DepotIds(plan);
  std::vector<steam::DepotRequest> requests;
  for (const auto& depot : plan.depots)
    requests.push_back({depot.id, *depot.manifest_gid, depot.depot_from_app.has_value(), depot.source_app, "public"});
  const auto access = cm.FetchDepotAccess(session, plan.app, requests, cancel);
  note("PWSTEAM install access error=%s grants=%zu skipped=%zu", steam::CmErrorName(access.error), access.grants.size(),
       access.skipped.size());
  if (!access.ok() || access.grants.empty()) {
    *step = "access";
    *failure = "STEAM DID NOT GIVE THE GAME KEYS.";
    return false;
  }
  steam::CdnClient cdn(ca);
  cdn.Servers(session.cell_id.value_or(0), cancel, &out->servers);
  note("PWSTEAM install cdn servers=%zu", out->servers.size());
  if (out->servers.empty()) {
    *step = "servers";
    *failure = "NO CONTENT SERVERS.";
    return false;
  }
  for (const auto& grant : access.grants) {
    Depot depot;
    depot.key = grant.key;
    bool got = false;
    for (std::size_t i = 0; i < out->servers.size() && i < 3 && !got; ++i) {
      std::vector<std::uint8_t> zip, raw;
      if (cdn.Manifest(out->servers[i], grant.depot_id, grant.manifest_gid, grant.manifest_request_code, cancel, &zip) !=
          steam::CdnError::kNone)
        continue;
      std::string reason;
      depot.manifest = {};
      got = steam::UnzipFirstEntry(zip, steam::InflateRaw, &raw, steam::kMaxManifestBytes) &&
            steam::ParseDepotManifest(raw, &depot.manifest) &&
            steam::DecryptManifestFilenames(&depot.manifest, grant.key, steam::SymmetricDecrypt) &&
            steam::ValidateDepotManifest(depot.manifest, &reason);
      if (!got) note("PWSTEAM install manifest decode failed reason=%s", reason.c_str());
    }
    if (!got) {
      *step = "manifest";
      *failure = "COULD NOT READ A DEPOT MANIFEST.";
      return false;
    }
    out->depots.push_back(std::move(depot));
  }
  return true;
}

// The merge: by lowercase path, a later depot's entry replacing an earlier one's. Directories go to
// `folders`, symbolic links are counted.
std::map<std::string, Placement> MergeDepots(const std::vector<Depot>& depots, std::vector<std::string>* folders,
                                             std::uint32_t* links) {
  std::map<std::string, Placement> files;
  for (std::size_t d = 0; d < depots.size(); ++d)
    for (const auto& file : depots[d].manifest.files) {
      if (file.is_directory()) {
        if (folders) folders->push_back(file.path);
        continue;
      }
      if (file.is_symlink()) {
        if (links) ++*links;
        continue;
      }
      files[Lower(file.path)] = {d, &file};
    }
  return files;
}

}  // namespace

#ifndef STEAM_HOST
namespace {

// FreeBSD's struct statfs (STATFS_VERSION 0x20030518): 472 bytes; f_bsize at 0x10, f_blocks 0x20,
// f_bfree 0x28, f_bavail 0x30, f_fstypename 0x118, f_mntfromname 0x128, f_mntonname 0x180.
constexpr std::size_t kStatfsBytes = 0x1d8;

// A raw FreeBSD system call through syscall(0, number, ...), as native/disc_probe.c makes sdk_cmd:
// the SDK has no wrapper for these, and the libkernel exports no other import proves usable here.
long RawSyscall(long number, long a1, long a2, long a3, int* error) {
  long ret;
  unsigned char failed;
  register long r10 __asm__("r10") = a3;
  __asm__ volatile("syscall\n\tsetc %1"
                   : "=a"(ret), "=q"(failed)
                   : "a"(0L), "D"(number), "S"(a1), "d"(a2), "r"(r10)
                   : "rcx", "r8", "r9", "r11", "memory", "cc");
  *error = failed ? static_cast<int>(ret) : 0;
  return failed ? -1 : ret;
}

struct Statfs {
  bool plausible = false;
  std::uint64_t bytes = 0;
  std::uint64_t total_bytes = 0;
  std::string on, text;
};

// Reads one struct statfs; `text` is what the log needs to judge it.
Statfs ReadStatfs(const std::uint8_t* fs) {
  Statfs out;
  std::uint32_t version = 0, type = 0;
  std::uint64_t bsize = 0, blocks = 0, bfree = 0;
  std::int64_t bavail = 0;
  memcpy(&version, fs + 0x00, 4);
  memcpy(&type, fs + 0x04, 4);
  memcpy(&bsize, fs + 0x10, 8);
  memcpy(&blocks, fs + 0x20, 8);
  memcpy(&bfree, fs + 0x28, 8);
  memcpy(&bavail, fs + 0x30, 8);
  char fstype[17] = {}, on[89] = {};
  memcpy(fstype, fs + 0x118, 16);
  memcpy(on, fs + 0x180, 88);
  for (char* c = fstype; *c; ++c)
    if (*c < 0x20 || *c > 0x7e) *c = '?';
  for (char* c = on; *c; ++c)
    if (*c < 0x20 || *c > 0x7e) *c = '?';
  out.on = on;
  out.plausible = version == 0x20030518 && bsize >= 512 && bsize <= (1u << 20) && !(bsize & (bsize - 1)) && blocks > 0 &&
                  bfree <= blocks;
  if (out.plausible && blocks <= UINT64_MAX/bsize) {
    out.total_bytes=blocks*bsize;
    out.bytes=bavail>0&&static_cast<std::uint64_t>(bavail)<=blocks?static_cast<std::uint64_t>(bavail)*bsize:0;
  } else out.plausible=false;
  char text[256];
  snprintf(text, sizeof(text), "version=%08x type=%u bsize=%llu blocks=%llu bfree=%llu bavail=%lld fstype=%s on=%s", version,
           type, static_cast<unsigned long long>(bsize), static_cast<unsigned long long>(blocks),
           static_cast<unsigned long long>(bfree), static_cast<long long>(bavail), fstype, on);
  out.text = text;
  return out;
}

}  // namespace
#endif

FreeSpace MeasureFreeSpace(const std::string& path) {
  FreeSpace space;
  // the nearest folder that exists: a game's own folder may not yet
  std::string at = path;
  while (at.size() > 1 && !PathExists(at)) {
    const auto slash = at.rfind('/');
    at = slash == std::string::npos || slash == 0 ? "/" : at.substr(0, slash);
  }
#ifdef STEAM_HOST
  char text[512];
  struct statvfs fs;
  errno = 0;
  const int rc = statvfs(at.c_str(), &fs);
  snprintf(text, sizeof(text), "path=%s statvfs=%d errno=%d frsize=%lu blocks=%llu bavail=%llu", at.c_str(), rc, rc ? errno : 0,
           rc ? 0ul : fs.f_frsize, rc ? 0ull : static_cast<unsigned long long>(fs.f_blocks),
           rc ? 0ull : static_cast<unsigned long long>(fs.f_bavail));
  space.detail = text;
  if (rc || !fs.f_frsize || !fs.f_blocks) return space;
  space.ok = true;
  space.bytes = static_cast<std::uint64_t>(fs.f_bavail) * fs.f_frsize;
  space.total_bytes=static_cast<std::uint64_t>(fs.f_blocks)*fs.f_frsize;
#else
  // In order, each tried only when the one before gave nothing (S4 01.10: this title's sandbox
  // answers fstatfs with EPERM, on "/" and on /data/orbisdesk/steam-games alike):
  //   1. fstatfs on the folder (libkernel's _fstatfs);
  //   2. statfs by path (FreeBSD 9 syscall 396) on the folder, /data/orbisdesk and /data;
  //   3. getfsstat (syscall 395, MNT_NOWAIT): the mount whose f_mntonname is the longest prefix of
  //      the folder (/data, or /user, which /data lives on).
  // Every attempt goes to `detail`; the first plausible reading is the answer.
  alignas(8) std::uint8_t fs[kStatfsBytes + 64] = {};
  auto attempt = [&](const char* how, const std::string& where, long rc, int error) -> bool {
    char line[160];
    snprintf(line, sizeof(line), "%s%s path=%s rc=%ld errno=%d", space.detail.empty() ? "" : " | ", how, where.c_str(), rc,
             error);
    space.detail += line;
    if (rc != 0) return false;
    const auto read = ReadStatfs(fs);
    space.detail += " " + read.text;
    if (!read.plausible) return false;
    space.ok = true;
    space.bytes = read.bytes;
    space.total_bytes = read.total_bytes;
    space.detail += " used=" + std::string(how);
    return true;
  };
  {
    errno = 0;
    const int fd = open(at.c_str(), O_RDONLY);
    if (fd < 0) {
      attempt("open", at, -1, errno);
    } else {
      errno = 0;
      const int rc = kernel_fstatfs(fd, fs);
      const int error = rc ? errno : 0;
      close(fd);
      if (attempt("fstatfs", at, rc, error)) return space;
    }
  }
  std::vector<std::string> candidates{at};
  const bool external=path.compare(0,8,"/mnt/usb")==0;
  if(!external){candidates.push_back("/data/orbisdesk");candidates.push_back("/data");}
  for (const std::string& where : candidates) {
    memset(fs, 0, sizeof(fs));
    int error = 0;
    const long rc = RawSyscall(396, reinterpret_cast<long>(where.c_str()), reinterpret_cast<long>(fs), 0, &error);
    if (attempt("statfs", where, rc, error)) return space;
  }
  {
    constexpr int kMounts = 64;
    std::vector<std::uint8_t> list(kMounts * kStatfsBytes);
    int error = 0;
    const long count = RawSyscall(395, reinterpret_cast<long>(list.data()), static_cast<long>(list.size()), 2, &error);
    char line[96];
    snprintf(line, sizeof(line), " | getfsstat rc=%ld errno=%d", count, error);
    space.detail += line;
    std::size_t best = 0;
    Statfs chosen;
    for (long i = 0; i < count && i < kMounts; ++i) {
      const auto read = ReadStatfs(list.data() + i * kStatfsBytes);
      space.detail += " [" + read.on + (read.plausible ? "" : " implausible") + "]";
      const bool prefix = !read.on.empty() && at.compare(0, read.on.size(), read.on) == 0 &&
                          (at.size() == read.on.size() || at[read.on.size()] == '/' || read.on == "/");
      const bool correct_volume=!external || (read.on.compare(0,8,"/mnt/usb")==0 && read.on.size()>=9);
      if (read.plausible && prefix && correct_volume && read.on.size() > best) {
        best = read.on.size();
        chosen = read;
      }
    }
    if (best) {
      space.ok = true;
      space.bytes = chosen.bytes;
      space.total_bytes = chosen.total_bytes;
      space.detail += " chosen " + chosen.text + " used=getfsstat";
    }
  }
#endif
  return space;
}

bool PathExists(const std::string& path) {
  const int fd = open(path.c_str(), O_RDONLY);
  if (fd < 0) return false;
  close(fd);
  return true;
}

bool Installed(const std::string& root) {
  return PathExists(root + "/" + kRecord);
}

bool ReadInstallRecord(const std::string& root, InstalledRecord* record) {
  const int fd = open((root + "/" + kRecord).c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
  if (fd < 0) return false;
  std::string text;
  char buffer[16384];
  ssize_t got;
  while ((got = read(fd, buffer, sizeof(buffer))) > 0 && text.size() < (1u << 20)) text.append(buffer, static_cast<std::size_t>(got));
  close(fd);
  if(got < 0 || text.size() >= (1u << 20)) return false;
  const auto parsed = steam::json::Parse(text);
  if (!parsed || !parsed->is_object()) return false;
  *record=InstalledRecord{};
  if(const auto* app=parsed->Find("app");app&&app->AsUint64()&&*app->AsUint64()<=UINT32_MAX)record->app=static_cast<std::uint32_t>(*app->AsUint64());
  auto string = [&](const char* key) -> std::string {
    const auto* value = parsed->Find(key);
    return value && value->is_string() ? value->text() : std::string();
  };
  auto boolean = [&](const char* key) {
    const auto* value = parsed->Find(key);
    return value && value->is_bool() && value->boolean();
  };
  const auto* format = parsed->Find("format");
  record->format = format && format->AsUint64() ? static_cast<int>(*format->AsUint64()) : 0;
  record->name = string("name");
  record->install_dir = string("installdir");
  record->language = string("language");
  record->branch = string("branch");
  if (record->branch.empty()) record->branch = "public";
  if (const auto* installed_at = parsed->Find("installed_at"); installed_at && installed_at->AsUint64())
    record->installed_at = *installed_at->AsUint64();
  record->executable = string("executable");
  record->arch = string("arch");
  record->steamstub = boolean("steamstub");
  record->steam_api = boolean("steam_api");
  if (const auto* bytes = parsed->Find("bytes"); bytes && bytes->AsUint64()) record->bytes = *bytes->AsUint64();
  if (const auto* depots = parsed->Find("depots"); depots && depots->is_array()) {
    for (const auto& item : depots->array()) {
      if (!item.is_object()) continue;
      const auto* id_value = item.Find("id");
      if (!id_value || !id_value->AsUint64() || !*id_value->AsUint64() || *id_value->AsUint64() > UINT32_MAX) continue;
      InstalledRecord::Depot depot;
      depot.id = static_cast<std::uint32_t>(*id_value->AsUint64());
      const auto* manifest = item.Find("manifest");
      if (manifest && manifest->AsUint64()) depot.manifest = *manifest->AsUint64();
      else if (manifest && manifest->is_string() && !manifest->text().empty()) {
        char* end = nullptr;
        const auto parsed_manifest = std::strtoull(manifest->text().c_str(), &end, 10);
        if (end && *end == '\0') depot.manifest = parsed_manifest;
      }
      const auto* owner = item.Find("owner");
      if (!owner) owner = item.Find("owner_app");
      if (owner && owner->AsUint64() && *owner->AsUint64() <= UINT32_MAX)
        depot.owner_app = static_cast<std::uint32_t>(*owner->AsUint64());
      record->depots.push_back(depot);
    }
  }
  record->steam_api_paths.clear();
  if(const auto* entries=parsed->Find("launches");entries&&entries->is_array())for(const auto& entry:entries->array()) {
    if(!entry.is_object())continue;
    auto text_value=[&](const char* key){const auto* v=entry.Find(key);return v&&v->is_string()?v->text():std::string();};
    auto flag=[&](const char* key){const auto* v=entry.Find(key);return v&&v->is_bool()&&v->boolean();};
    Launch launch;launch.executable=text_value("executable");launch.arguments=text_value("arguments");launch.working_dir=text_value("working_dir");launch.description=text_value("description");launch.type=text_value("type");
    if(launch.executable.empty()||steam::RelativeGamePath(launch.executable)!=launch.executable)continue;
    if(!launch.working_dir.empty()&&steam::RelativeGamePath(launch.working_dir)!=launch.working_dir)continue;
    LaunchCheck check;check.present=flag("present");check.pe=flag("pe");check.steamstub=flag("steamstub");check.arch=text_value("arch");
    record->launches.push_back(launch);record->checks.push_back(check);
  }
  if (const auto* paths = parsed->Find("steam_api_paths"); paths && paths->is_array())
    for (const auto& path : paths->array())
      if (path.is_string() && steam::RelativeGamePath(path.text()) == path.text()) record->steam_api_paths.push_back(path.text());
  return true;
}

std::string RegistrySeedPath(const std::string& root) {
  return root + "/" + kSeedFile;
}

std::string RegistrySeedStatePath(const std::string& root) {
  return root + "/" + kSeedStateFile;
}

std::string RegistrySeedState(const std::string& root) {
  const int fd = open(RegistrySeedStatePath(root).c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
  if (fd < 0) return {};
  char state[64] = {};
  const ssize_t got = read(fd, state, sizeof(state) - 1);
  close(fd);
  if (got <= 0) return {};
  std::string result(state, static_cast<std::size_t>(got));
  while (!result.empty() && (result.back() == '\n' || result.back() == '\r')) result.pop_back();
  return result;
}

std::string RegistrySeedPrefixId() {
  // written by steam-open (native/steam/orbis_steam_open.c seed_prefix_id) inside the Wine prefix: a new prefix has none
  const int fd = open("/data/wine-prefix/orbisdesk-registry-seed.id", O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
  if (fd < 0) return {};
  char id[17] = {};
  const ssize_t got = read(fd, id, 16);
  close(fd);
  if (got != 16 || strspn(id, "0123456789abcdef") != 16) return {};
  return std::string(id, 16);
}

bool SetRegistrySeedState(const std::string& root, const std::string& state) {
  if (state != "pending" && state != "none" && state != "legacy" && state != "applied" && state != "failed") return false;
  const std::string path = RegistrySeedStatePath(root);
  if (!MakeParents(path)) return false;
  const std::string temporary = path + ".tmp";
  const std::string value = state + "\n";
  const int fd = open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
  const bool written = fd >= 0 && write(fd, value.data(), value.size()) == static_cast<ssize_t>(value.size()) && fsync(fd) == 0;
  if (fd >= 0) close(fd);
  if (!written || rename(temporary.c_str(), path.c_str())) {
    unlink(temporary.c_str());
    return false;
  }
  return true;
}

bool InitializeRegistrySeedState(const std::string& root, bool had_completed_install) {
  if (!RegistrySeedState(root).empty()) return true;  // resume or update; preserve the first install's choice
  if (had_completed_install) return SetRegistrySeedState(root, "legacy");
  return SetRegistrySeedState(root, PathExists(RegistrySeedPath(root)) ? "pending" : "none");
}

namespace {
// A depot whose content another app lists: sharedinstall "1" (a redistributable), or a depotfromapp depot the
// game lists with no public manifest of its own (Counter-Strike's Half-Life engine and content, sharedinstall
// "2", which Steam installs into the game's own folder). Low-violence content is left out, as Steam does
// outside low-violence regions.
bool Borrowed(const steam::DepotInfo& depot, std::uint32_t app) {
  if (!depot.depot_from_app || *depot.depot_from_app == app || depot.low_violence) return false;
  return depot.shared_install || !depot.manifest_gid || *depot.manifest_gid == 0;
}
}  // namespace

std::vector<std::uint32_t> SharedDepotSources(const steam::AppInfo& app) {
  std::vector<std::uint32_t> sources;
  for (const auto& depot : app.depots)
    if (Borrowed(depot, app.app_id) &&
        std::find(sources.begin(), sources.end(), *depot.depot_from_app) == sources.end())
      sources.push_back(*depot.depot_from_app);
  return sources;
}

std::set<std::uint32_t> AdoptSharedDepots(steam::AppInfo* app, const std::map<std::uint32_t, steam::AppInfo>& sources,
                                          NoteFn note) {
  std::set<std::uint32_t> adopted;
  std::size_t shared = 0, unlisted = 0;
  for (auto& depot : app->depots) {
    if (!Borrowed(depot, app->app_id)) continue;
    ++shared;
    const auto source = sources.find(*depot.depot_from_app);
    const steam::DepotInfo* listed = nullptr;
    if (source != sources.end())
      for (const auto& candidate : source->second.depots)
        if (candidate.id == depot.id) listed = &candidate;
    // the source app must list the depot with a public manifest: SelectDepots installs the public branch only,
    // and a depot adopted with other branches alone was rejected there as "branch" (Counter-Strike on 04.68)
    if (!listed || !listed->manifest_gid || *listed->manifest_gid == 0) {
      if (listed && pw_trace_on()) note("PWSTEAM plan shared depot=%u public_manifest=0 branches=%zu", depot.id, listed->branches.size());
      ++unlisted;
      continue;
    }
    depot.manifest_gid = listed->manifest_gid;
    depot.size = listed->size;
    depot.download_size = listed->download_size;
    depot.branches = listed->branches;
    if (depot.os_list.empty()) depot.os_list = listed->os_list;
    if (depot.os_arch.empty()) depot.os_arch = listed->os_arch;
    // a shared redistributable is installed whatever the content language, as Steam does: a language the source
    // gives it would drop it from a game installed in another language ("language"). A depotfromapp depot keeps
    // the language the game itself lists for it (Counter-Strike lists Half-Life's French, German... content).
    if (depot.shared_install) depot.language.clear();
    depot.shared_install = false;
    adopted.insert(depot.id);
  }
  if (shared && pw_trace_on())
    note("PWSTEAM plan shared_depots=%zu adopted=%zu unlisted=%zu sources=%zu", shared, adopted.size(), unlisted,
         sources.size());
  return adopted;
}

bool PlanInstall(const steam::AppInfo& app, const std::vector<steam::AppInfo>& dlc_apps,
                 const steam::AcquisitionResult& licenses, const std::string& language, NoteFn note,
                 InstallPlan* plan, const std::set<std::uint32_t>& adopted) {
  plan->app = app.app_id;
  plan->name = app.name;
  plan->install_dir = app.install_dir;
  std::set<std::uint32_t> owned = licenses.owned_apps;
  owned.insert(app.app_id);
  steam::DepotSelection selection;
  selection.language = language.empty() ? "english" : language;
  steam::SelectionResult selected;
  // licenses the CM didn't read are unknown (every depot passes that check), not an empty grant
  const std::optional<std::set<std::uint32_t>> owned_depots =
      licenses.ok() ? std::optional<std::set<std::uint32_t>>(licenses.owned_depots) : std::nullopt;
  const bool any = steam::SelectDepots(app, dlc_apps, owned, owned_depots, selection, &selected);
  std::map<std::string, int> reasons;
  for (const auto& rejected : selected.rejected) ++reasons[rejected.reason];
  std::string reason_text;
  for (const auto& [reason, count] : reasons) reason_text += " " + reason + "=" + std::to_string(count);
  note("PWSTEAM plan depots=%zu dlc_apps=%zu rejected=%zu%s language=%s asked=%s carried=%zu", selected.depots.size(),
       dlc_apps.size(), selected.rejected.size(), reason_text.c_str(), selected.effective_language.c_str(),
       selection.language.c_str(), selected.languages.size());
  plan->languages = selected.languages;
  // each adopted shared depot: kept, or the gate that dropped it (depot ids only)
  for (const auto id : adopted) {
    const char* result = "kept";
    for (const auto& rejected : selected.rejected)
      if (rejected.id == id) result = rejected.reason.c_str();
    const steam::DepotInfo* depot = nullptr;
    for (const auto& candidate : app.depots)
      if (candidate.id == id) depot = &candidate;
    if (pw_trace_on()) note("PWSTEAM plan adopted depot=%u result=%s public_manifest=%d os=%s language=%s", id, result,
         depot && depot->manifest_gid && *depot->manifest_gid != 0, depot ? depot->os_list.c_str() : "-",
         depot && !depot->language.empty() ? depot->language.c_str() : "-");
  }
  const auto missing = steam::MissingBaseDepots(app, owned_depots, selected.depots);
  if (!any || !missing.empty()) {
    note("PWSTEAM plan none missing_base=%zu", missing.size());
    plan->failure = !missing.empty()          ? "STEAM DOES NOT GRANT ACCESS TO PART OF THIS GAME."
                    : selected.depots.empty() ? "THERE IS NO WINDOWS CONTENT TO INSTALL."
                                              : "THIS VERSION HAS NO CONTENT OF THE GAME ITSELF.";
    return false;
  }
  plan->depots = std::move(selected.depots);
  // an adopted shared depot's key and manifest request code come from the app whose appinfo lists its manifest
  for (auto& depot : plan->depots)
    if (adopted.count(depot.id) && depot.depot_from_app) depot.source_app = *depot.depot_from_app;
  plan->language = selected.effective_language;
  steam::DepotBytes(plan->depots, &plan->install_bytes, &plan->download_bytes);
  std::vector<steam::AppLaunch> launches;
  std::string reason;
  std::size_t unusable = 0;
  if (steam::EligibleLaunches(app, owned, "", &launches, &reason)) {
    for (const auto& entry : launches) {
      const auto executable = steam::RelativeGamePath(entry.executable);
      if (!executable) {
        ++unusable;
        continue;
      }
      Launch launch;
      launch.executable = *executable;
      launch.arguments = entry.arguments;
      if (!entry.working_directory.empty()) {
        const auto folder = steam::RelativeGamePath(entry.working_directory, true);
        if (!folder) {
          ++unusable;
          continue;
        }
        launch.working_dir = *folder;
      }
      launch.description = entry.description.value_or("");
      launch.type = entry.type;
      plan->launches.push_back(std::move(launch));
    }
  }
  if (!plan->launches.empty()) plan->executable = plan->launches.front().executable;
  note("PWSTEAM plan install_bytes=%llu download_bytes=%llu launches=%zu usable=%zu unusable=%zu",
       static_cast<unsigned long long>(plan->install_bytes), static_cast<unsigned long long>(plan->download_bytes),
       launches.size(), plan->launches.size(), unusable);
  return true;
}

namespace {

// One token of a text KeyValues file (Steam's .vdf): a quoted or bare string, '{' or '}'
struct VdfNode {
  std::string key, value;
  bool block = false;
  std::vector<VdfNode> children;
};
bool VdfToken(const std::string& text, std::size_t* at, std::string* token, bool* quoted) {
  for (;;) {
    while (*at < text.size() && isspace(static_cast<unsigned char>(text[*at]))) ++*at;
    if (*at + 1 < text.size() && text[*at] == '/' && text[*at + 1] == '/') {
      while (*at < text.size() && text[*at] != '\n') ++*at;
      continue;
    }
    break;
  }
  if (*at >= text.size()) return false;
  token->clear();
  *quoted = text[*at] == '"';
  if (text[*at] == '{' || text[*at] == '}') {
    *token = text[(*at)++];
    return true;
  }
  if (*quoted) {
    for (++*at; *at < text.size() && text[*at] != '"'; ++*at) {
      if (text[*at] == '\\' && *at + 1 < text.size()) {
        const char next = text[++*at];
        *token += next == 'n' ? '\n' : next == 't' ? '\t' : next;  // \\ and \" as themselves
      } else {
        *token += text[*at];
      }
    }
    if (*at >= text.size()) return false;
    ++*at;
    return true;
  }
  while (*at < text.size() && !isspace(static_cast<unsigned char>(text[*at])) && text[*at] != '{' && text[*at] != '}' &&
         text[*at] != '"')
    *token += text[(*at)++];
  return true;
}
// a block's children up to its '}' (or the end at depth 0); false on malformed text
bool VdfBlock(const std::string& text, std::size_t* at, std::vector<VdfNode>* children, int depth) {
  std::string token;
  bool quoted = false;
  while (VdfToken(text, at, &token, &quoted)) {
    if (!quoted && token == "}") return depth > 0;
    if (!quoted && token == "{") return false;
    VdfNode node;
    node.key = token;
    std::string next;
    if (!VdfToken(text, at, &next, &quoted)) return false;
    if (!quoted && next == "{") {
      node.block = true;
      if (depth > 16 || !VdfBlock(text, at, &node.children, depth + 1)) return false;
    } else if (!quoted && next == "}") {
      return false;
    } else {
      node.value = next;
    }
    children->push_back(std::move(node));
  }
  return depth == 0;
}
const VdfNode* VdfChild(const std::vector<VdfNode>& children, const char* key) {
  for (const auto& child : children)
    if (child.block && Lower(child.key) == Lower(key)) return &child;
  return nullptr;
}
std::string SeedQuoted(const std::string& text) {
  std::string out;
  for (const char c : text) {
    if (c == '\\' || c == '"') out += '\\';
    out += c == '\n' ? ' ' : c;
  }
  return out;
}

}  // namespace

// installscript.vdf's "Registry" section as a registry seed (docs/STEAM_REGISTRY_SEEDS.md): what Steam writes when
// it installs the game. Steam is a 32-bit program, so HKEY_LOCAL_MACHINE keys go to the 32-bit view (HKLM32,
// WOW6432Node); %INSTALLDIR% is the game's folder as Windows sees it. A value with any other %...% token is left
// out. Empty when there is nothing to write. *values: how many values the seed has.
std::string InstallScriptRegistrySeed(const std::string& script, const std::string& install_dir, unsigned* values) {
  *values = 0;
  std::vector<VdfNode> top;
  std::size_t at = 0;
  if (!VdfBlock(script, &at, &top, 0)) return {};
  const VdfNode* install = VdfChild(top, "InstallScript");
  const VdfNode* registry = install ? VdfChild(install->children, "Registry") : nullptr;
  if (!registry) return {};
  std::string seed;
  for (const auto& key : registry->children) {
    if (!key.block) continue;
    std::string path = key.key, hive;
    for (auto& c : path)
      if (c == '/') c = '\\';
    while (!path.empty() && path.back() == '\\') path.pop_back();
    const std::string lower = Lower(path);
    for (const auto& [prefix, name] : {std::pair<const char*, const char*>{"hkey_local_machine\\", "HKLM32"},
                                       {"hklm\\", "HKLM32"},
                                       {"hkey_current_user\\", "HKCU"},
                                       {"hkcu\\", "HKCU"}})
      if (lower.rfind(prefix, 0) == 0) {
        hive = name;
        path.erase(0, strlen(prefix));
        break;
      }
    if (hive.empty() || path.empty() || path.find_first_of("[]\"\r\n") != std::string::npos) continue;
    std::string lines;
    for (const auto& type : key.children) {
      const std::string kind = Lower(type.key);
      if (!type.block || (kind != "string" && kind != "dword")) continue;
      for (const auto& value : type.children) {
        if (value.block || value.key.empty() || value.key.find_first_of("\"\r\n") != std::string::npos) continue;
        std::string data = value.value;
        const auto token = Lower(data).find("%installdir%");
        if (token != std::string::npos) data.replace(token, 12, install_dir);
        if (data.find('%') != std::string::npos) continue;
        if (kind == "dword") {
          char* end = nullptr;
          const unsigned long number = strtoul(data.c_str(), &end, 0);
          if (data.empty() || *end || number > 0xffffffffUL) continue;
          lines += "\"" + SeedQuoted(value.key) + "\"=dword:" + std::to_string(number) + "\n";
        } else {
          lines += "\"" + SeedQuoted(value.key) + "\"=string:\"" + SeedQuoted(data) + "\"\n";
        }
        ++*values;
      }
    }
    if (!lines.empty()) seed += "\n[" + hive + "\\" + path + "]\n" + lines;
  }
  if (seed.empty()) return {};
  return "; Written by OrbisDesk from the game's installscript.vdf (\"Registry\"), as Steam does at install.\n" + seed;
}

namespace {

#ifdef STEAM_HOST
constexpr char kInstallPrefix[] = "wine-prefix";  // a host run: a folder of its own, laid out as the prefix
#else
constexpr char kInstallPrefix[] = "/data/wine-prefix";
#endif

bool ReadSmall(const std::string& path, std::string* text) {
  const int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW);
  if (fd < 0) return false;
  text->clear();
  char buffer[4096];
  ssize_t got = 0;
  while (text->size() < 262144 && (got = read(fd, buffer, sizeof(buffer))) > 0) text->append(buffer, static_cast<std::size_t>(got));
  close(fd);
  return got == 0;
}

bool WriteSmall(const std::string& path, const std::string& text) {
  const std::string temporary = path + ".tmp";
  const int fd = open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0666);
  bool written = fd >= 0 && write(fd, text.data(), text.size()) == static_cast<ssize_t>(text.size()) && fsync(fd) == 0;
  if (fd >= 0) close(fd);
  written = written && !rename(temporary.c_str(), path.c_str());
  if (!written) unlink(temporary.c_str());
  return written;
}

// a folder's files into another, below it too (four levels), never over a file that is there
void CopyMissing(const std::string& from, const std::string& to, int depth, unsigned* copied, unsigned* kept,
                 unsigned* failed) {
  DIR* listing = opendir(from.c_str());
  if (!listing) return;
  std::vector<std::pair<std::string, bool>> names;
  while (dirent* entry = readdir(listing)) {
    const std::string name = entry->d_name;
    if (name == "." || name == "..") continue;
    struct stat info;
    if (lstat((from + "/" + name).c_str(), &info) || S_ISLNK(info.st_mode)) continue;
    if (S_ISDIR(info.st_mode) || S_ISREG(info.st_mode)) names.emplace_back(name, S_ISDIR(info.st_mode));
  }
  closedir(listing);
  for (const auto& [name, folder] : names) {
    if (folder) {
      if (depth < 4) CopyMissing(from + "/" + name, to + "/" + name, depth + 1, copied, kept, failed);
      continue;
    }
    const std::string target = to + "/" + name;
    std::string bytes;
    if (PathExists(target)) ++*kept;
    else if (ReadSmall(from + "/" + name, &bytes) && MakeParents(target) && WriteSmall(target, bytes)) ++*copied;
    else ++*failed;
  }
}

// installscript.vdf's "Copy Folders": SrcFolder N below the game's folder (%INSTALLDIR%) into DstFolder N below the
// Wine user's Documents (%USER_MYDOCS%), as Steam does at install; anything else is left out
void CopyInstallScriptFolders(const std::string& script, const std::string& root, const std::string& documents,
                              unsigned* folders, unsigned* copied, unsigned* kept, unsigned* failed) {
  std::vector<VdfNode> top;
  std::size_t at = 0;
  if (!VdfBlock(script, &at, &top, 0)) return;
  const VdfNode* install = VdfChild(top, "InstallScript");
  const VdfNode* copy = install ? VdfChild(install->children, "Copy Folders") : nullptr;
  if (!copy) return;
  const auto relative = [](std::string path, const char* token, std::string* out) {
    for (auto& c : path)
      if (c == '\\') c = '/';
    const std::string lower = Lower(path), prefix = Lower(token);
    if (lower.rfind(prefix, 0) != 0) return false;
    path.erase(0, prefix.size());
    while (!path.empty() && path.front() == '/') path.erase(path.begin());
    while (!path.empty() && path.back() == '/') path.pop_back();
    if (path.find('%') != std::string::npos || path == ".." || path.rfind("../", 0) == 0 ||
        path.find("/../") != std::string::npos || (path.size() >= 3 && !path.compare(path.size() - 3, 3, "/..")))
      return false;
    *out = path;
    return true;
  };
  for (const auto& group : copy->children) {
    if (!group.block) continue;
    for (const auto& source : group.children) {
      if (source.block || Lower(source.key).rfind("srcfolder", 0) != 0) continue;
      const std::string number = source.key.substr(9);
      std::string from, to;
      for (const auto& destination : group.children)
        if (!destination.block && Lower(destination.key) == "dstfolder" + Lower(number))
          to = destination.value;
      std::string from_relative, to_relative;
      if (to.empty() || !relative(source.value, "%INSTALLDIR%", &from_relative) ||
          !relative(to, "%USER_MYDOCS%", &to_relative) || to_relative.empty())
        continue;
      ++*folders;
      CopyMissing(from_relative.empty() ? root : root + "/" + from_relative, documents + "/" + to_relative, 0, copied,
                  kept, failed);
    }
  }
}

// a file in the game's folder by its game-relative path, any letter case (depot paths keep the publisher's)
std::string GameFile(const std::string& root, const std::string& relative) {
  std::string path = root;
  std::size_t at = 0;
  while (at <= relative.size()) {
    const auto slash = relative.find('/', at);
    const std::string part = relative.substr(at, slash == std::string::npos ? std::string::npos : slash - at);
    at = slash == std::string::npos ? relative.size() + 1 : slash + 1;
    if (part.empty() || part == "." || part == "..") return {};
    if (PathExists(path + "/" + part)) {
      path += "/" + part;
      continue;
    }
    DIR* listing = opendir(path.c_str());
    if (!listing) return {};
    std::string found;
    while (dirent* entry = readdir(listing))
      if (Lower(entry->d_name) == Lower(part)) found = entry->d_name;
    closedir(listing);
    if (found.empty()) return {};
    path += "/" + found;
  }
  return path;
}

}  // namespace

std::string MergeIni(const std::string& base, const std::string& over) {
  struct Line {
    std::string text, section, key;  // key: lower case, "" for a header, comment or blank line
    bool header = false;
  };
  const auto split = [](const std::string& text) {
    std::vector<Line> lines;
    std::string section;
    std::size_t at = 0;
    while (at < text.size()) {
      auto end = text.find('\n', at);
      std::string line = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
      at = end == std::string::npos ? text.size() : end + 1;
      if (!line.empty() && line.back() == '\r') line.pop_back();
      std::size_t first = line.find_first_not_of(" \t");
      Line parsed{line, {}, {}, false};
      if (first != std::string::npos && line[first] == '[') {
        const auto close = line.find(']', first);
        section = Lower(line.substr(first + 1, close == std::string::npos ? std::string::npos : close - first - 1));
        parsed.section = section;
        parsed.header = true;
      } else if (first != std::string::npos && line[first] != ';' && line[first] != '#' &&
                 line.find('=') != std::string::npos) {
        std::string key = line.substr(first, line.find('=') - first);
        while (!key.empty() && (key.back() == ' ' || key.back() == '\t')) key.pop_back();
        parsed.section = section;
        parsed.key = Lower(key);
      } else {
        parsed.section = section;
      }
      lines.push_back(std::move(parsed));
    }
    return lines;
  };
  std::vector<Line> result = split(base);
  std::string header_text;
  for (const auto& line : split(over)) {
    if (line.key.empty()) {
      if (line.header) header_text = line.text;
      continue;
    }
    bool replaced = false;
    std::size_t last_in_section = std::string::npos, header = std::string::npos;
    for (std::size_t i = 0; i < result.size(); ++i) {
      if (result[i].section != line.section) continue;
      if (result[i].header && header == std::string::npos) header = i;
      if (!result[i].key.empty()) last_in_section = i;
      if (result[i].key == line.key) {
        result[i].text = line.text;
        replaced = true;
      }
    }
    if (replaced) continue;
    if (last_in_section != std::string::npos) {
      result.insert(result.begin() + static_cast<std::ptrdiff_t>(last_in_section) + 1, line);
    } else if (header != std::string::npos) {
      result.insert(result.begin() + static_cast<std::ptrdiff_t>(header) + 1, line);
    } else {
      result.push_back(Line{header_text, line.section, {}, true});
      result.push_back(line);
    }
  }
  std::string text;
  for (const auto& line : result) text += line.text + "\r\n";
  return text;
}

bool WriteKnownSettings(const std::string& root, std::uint32_t app, NoteFn note) {
  const KnownSettings* known = KnownSettingsFor(app);
  if (!known) return false;
  const std::string target = std::string(kInstallPrefix) + "/drive_c/users/orbis/Documents/" + known->target;
  if (PathExists(target)) return false;
  std::string base, preset;
  const std::string base_path = GameFile(root, known->base), preset_path = GameFile(root, known->preset);
  const bool read_base = !base_path.empty() && ReadSmall(base_path, &base),
             read_preset = !preset_path.empty() && ReadSmall(preset_path, &preset);
  // without the game's own default file the preset alone is not the launcher's whole file: leave it to the game
  const bool written = read_base && read_preset && MakeParents(target) &&
                       WriteSmall(target, MergeIni(MergeIni(base, preset), known->lines));
  note("PWSTEAM known_settings app=%u base=%d preset=%d written=%d", app, read_base, read_preset, written);
  return written;
}

namespace {

// A new install's defaults the game's Steam data gives or OrbisDesk knows (steam_known_games.h). Never over a
// choice already there: a seed the user put in the folder, an executable chosen with EXECUTABLE.
void NewInstallDefaults(const std::string& root, std::uint32_t app, const std::map<std::string, Placement>& files,
                        NoteFn note) {
  // installscript.vdf's registry values, through the title's registry seed (armed: pending)
  std::string script;
  if (files.count("installscript.vdf") && !PathExists(RegistrySeedPath(root)) && RegistrySeedState(root) == "none") {
    const int fd = open((root + "/" + files.at("installscript.vdf").file->path).c_str(), O_RDONLY);
    char buffer[4096];
    ssize_t got = 0;
    while (fd >= 0 && script.size() < 262144 && (got = read(fd, buffer, sizeof(buffer))) > 0)
      script.append(buffer, static_cast<std::size_t>(got));
    if (fd >= 0) close(fd);
    unsigned values = 0;
    const std::string windows = StorageWindowsPath(root, "");
    const std::string seed = windows.empty() ? std::string() : InstallScriptRegistrySeed(script, windows, &values);
    bool written = false, armed = false;
    if (!seed.empty()) {
      const std::string path = RegistrySeedPath(root), temporary = path + ".tmp";
      const int out = open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
      written = out >= 0 && write(out, seed.data(), seed.size()) == static_cast<ssize_t>(seed.size()) && fsync(out) == 0;
      if (out >= 0) close(out);
      written = written && !rename(temporary.c_str(), path.c_str());
      if (!written) unlink(temporary.c_str());
      armed = written && SetRegistrySeedState(root, "pending");
    }
    note("PWSTEAM install installscript registry values=%u seed=%d armed=%d", values, written, armed);
  }
  // the settings file OrbisDesk knows works (its launcher's preset), then installscript.vdf's Copy Folders
  const std::string documents = std::string(kInstallPrefix) + "/drive_c/users/orbis/Documents";
  WriteKnownSettings(root, app, note);
  if (!script.empty() || (files.count("installscript.vdf") &&
                          ReadSmall(root + "/" + files.at("installscript.vdf").file->path, &script))) {
    unsigned folders = 0, copied = 0, kept = 0, failed = 0;
    CopyInstallScriptFolders(script, root, documents, &folders, &copied, &kept, &failed);
    if (folders) note("PWSTEAM install installscript copy_folders=%u copied=%u kept=%u failed=%u", folders, copied, kept, failed);
  }
  // the program Play starts, when OrbisDesk knows a better one than Steam's entry
  if (const char* program = KnownExecutableProgram(app); program && !ReadLaunchOverride(root).set) {
    const bool present = files.count(Lower(program)) != 0;
    LaunchOverride chosen;
    chosen.set = true;
    chosen.program = present ? files.at(Lower(program)).file->path : program;
    const bool written = present && WriteLaunchOverride(root, chosen);
    note("PWSTEAM install known_executable app=%u present=%d written=%d", app, present, written);
  }
}

// SteamStub on an executable in the game's folder that is not one of Steam's entries (Skyrim SE: the entry is the
// launcher, SkyrimSE.exe has the stub, run-0247): the record says so, and so does Online's environment.
unsigned FolderSteamStub(const std::string& root, const std::map<std::string, Placement>& files,
                         const std::vector<Launch>& launches, NoteFn note) {
  unsigned found = 0, read = 0;
  for (const auto& [key, placed] : files) {
    if (key.find('/') != std::string::npos || key.size() < 5 || key.compare(key.size() - 4, 4, ".exe")) continue;
    bool entry = false;
    for (const auto& launch : launches) entry = entry || Lower(launch.executable) == key;
    if (entry || read >= 32) continue;
    LaunchCheck check;
    ReadExecutable(root + "/" + placed.file->path, &check, 100 + read++, note);
    if (check.present && check.pe && check.steamstub) ++found;
  }
  return found;
}

}  // namespace

InstallResult RunInstall(const std::string& ca, steam::CmClient& cm, const playden::StoredSession& session,
                         const InstallPlan& plan, const std::string& root, const std::atomic<bool>& cancel,
                         bool unmeasured_ok, InstallProgress* progress, NoteFn note,
                         const std::function<bool()>& storage_available, int workers_wanted) {
  InstallResult result;
  const auto started = NowMs();
  auto fail = [&](const char* step, std::string text) {
    result.canceled = cancel.load();
    result.failure = result.canceled ? "INSTALL PAUSED. WHAT WAS DOWNLOADED STAYS AND THE NEXT INSTALL RESUMES IT."
                                     : std::move(text);
    note("PWSTEAM install stop step=%s canceled=%d", step, result.canceled);
    return result;
  };

  // depot keys, servers and manifests. SteamStub is not checked before the download any more (PR 295): the install
  // reads the executables once they are in place (FolderSteamStub)
  auto prepared = std::make_shared<Prepared>();
  {
    const char* step = "";
    std::string failure;
    if (!PrepareDepots(ca, cm, session, plan, cancel, note, prepared.get(), &step, &failure)) return fail(step, failure);
  }
  const std::vector<steam::ContentServer>& servers = prepared->servers;
  const std::vector<Depot>& depots = prepared->depots;

  std::vector<std::string> folders;
  const std::map<std::string, Placement> files = MergeDepots(depots, &folders, &result.links);
  for (const auto& [key, placed] : files) {
    const std::string path = Lower(placed.file->path);
    if (path == "registry.seed" || path == "registry.seed.state" || path.rfind("registry.seed.", 0) == 0 ||
        path == ".orbisdesk/registry.seed" || path == ".orbisdesk/registry.seed.state" ||
        path.rfind(".orbisdesk/registry.seed.", 0) == 0)
      return fail("reserved_path", "THE GAME DEPOT USES ORBISDESK'S RESERVED TITLE SETUP PATH.");
  }
  std::uint64_t total = 0, chunks = 0;
  for (const auto& [key, placed] : files) {
    total += placed.file->size;
    chunks += placed.file->chunks.size();
  }
  result.files = static_cast<std::uint32_t>(files.size());
  progress->total_bytes = total;
  progress->files_total = result.files;
  for (const auto& [key, placed] : files) {
    const auto name = Lower(placed.file->path);
    const auto slash = name.rfind('/');
    const auto base = slash == std::string::npos ? name : name.substr(slash + 1);
    if (base == "steam_api.dll" || base == "steam_api64.dll") {
      result.steam_api = true;
      result.steam_api_paths.push_back(placed.file->path);
    }
  }
  note("PWSTEAM install merged depots=%zu files=%u folders=%zu links=%u chunks=%llu bytes=%llu steam_api=%d", depots.size(),
       result.files, folders.size(), result.links, static_cast<unsigned long long>(chunks),
       static_cast<unsigned long long>(total), result.steam_api);

  // the folder, its space and every file at its final size (what is there already counts). A record
  // from an earlier install goes first: until this one passes, the folder is not a finished install.
  if(storage_available&&!storage_available())return fail("storage","STORAGE DRIVE DISCONNECTED OR CHANGED.");
  if (!MakeParents(root + "/")) return fail("mkdir", "COULD NOT CREATE THE GAME FOLDER.");
  // RunInstall removes the completion record before downloading. Capture the old state first so
  // an update cannot become a "clean install" and overwrite values a user changed after seeding.
  InstalledRecord previous_record;
  const bool had_completed_install = ReadInstallRecord(root, &previous_record);
  const bool had_previous_record_file = PathExists(root + "/" + kRecord);
  if (!InitializeRegistrySeedState(root, had_completed_install || had_previous_record_file))
    return fail("registry_seed_state", "COULD NOT SAVE TITLE SETUP STATE.");
  unlink((root + "/" + kRecord).c_str());
  std::uint64_t present = 0;
  for (const auto& [key, placed] : files) {
    const int fd = open((root + "/" + placed.file->path).c_str(), O_RDONLY);
    if (fd < 0) continue;
    present += std::min(FileSize(fd), placed.file->size);
    close(fd);
  }
  const auto space = MeasureFreeSpace(root);
  const std::uint64_t need = total - present;
  // the measurement's attempts are on the "plan space" lines; here only its outcome and method
  const auto used = space.detail.rfind("used=");
  note("PWSTEAM install space ok=%d free=%llu present=%llu need=%llu unmeasured_ok=%d %s", space.ok,
       static_cast<unsigned long long>(space.bytes), static_cast<unsigned long long>(present),
       static_cast<unsigned long long>(need), unmeasured_ok,
       used == std::string::npos ? "used=none" : space.detail.substr(used).c_str());
  if (!space.ok && !unmeasured_ok) return fail("space_unmeasured", "COULD NOT MEASURE THE FREE SPACE.");
  if (space.ok && space.bytes < need + kSpaceMargin)
    return fail("space", "NOT ENOUGH FREE SPACE: NEEDS " + std::to_string((need + kSpaceMargin) >> 20) +
                             " MB AND THERE ARE " + std::to_string(space.bytes >> 20) + " MB.");
  for (const auto& folder : folders) {
    if(storage_available&&!storage_available())return fail("storage","STORAGE DRIVE DISCONNECTED OR CHANGED.");
    if (!MakeParents(root + "/" + folder + "/")) return fail("mkdir", "COULD NOT CREATE A GAME FOLDER.");
  }
  for (const auto& [key, placed] : files) {
    if(storage_available&&!storage_available())return fail("storage","STORAGE DRIVE DISCONNECTED OR CHANGED.");
    const std::string path = root + "/" + placed.file->path;
    int fd = -1;
    if (!MakeParents(path) || (fd = open(path.c_str(), O_RDWR | O_CREAT, 0644)) < 0)
      return fail("create", "COULD NOT CREATE A GAME FILE.");
    const bool sized = FileSize(fd) == placed.file->size || ftruncate(fd, static_cast<off_t>(placed.file->size)) == 0;
    close(fd);
    if (!sized) return fail("size", "COULD NOT SIZE A GAME FILE.");
  }

  // the chunks, by four workers; a file is checked by whoever places its last chunk
  struct Task {
    const steam::ManifestFile* file;
    std::size_t depot;
    std::size_t chunk;
    std::size_t index;  // the file's index in `state`
  };
  struct FileState {
    std::atomic<std::size_t> left{0};
    std::atomic<bool> bad{false};
    std::atomic<bool> wrote{false};  // a chunk of it was fetched and written in this run
  };
  std::vector<Task> tasks;
  std::vector<std::unique_ptr<FileState>> state;
  std::vector<const steam::ManifestFile*> zero_chunk_files;
  for (const auto& [key, placed] : files) {
    state.push_back(std::make_unique<FileState>());
    state.back()->left = placed.file->chunks.size();
    if (placed.file->chunks.empty()) zero_chunk_files.push_back(placed.file);
    for (std::size_t c = 0; c < placed.file->chunks.size(); ++c)
      tasks.push_back({placed.file, placed.depot, c, state.size() - 1});
  }
  progress->phase = 1;
  std::atomic<std::size_t> next{0};
  std::atomic<std::uint32_t> verified{0}, failed{0};
  std::atomic<std::uint64_t> fetched{0}, reused{0};
  std::atomic<std::uint32_t> chunk_failures{0};
  std::atomic<bool> full{false};  // a write met ENOSPC: every worker stops
  std::atomic<bool> storage_lost{false};
  // A file all of whose chunks were found in place, matching their SHA-1, needs no second read: the
  // chunks cover it end to end (ValidateDepotManifest), so its bytes are already checked. A file with a
  // chunk written in this run is hashed whole against the manifest.
  auto covered = [](const steam::ManifestFile& file) {
    std::uint64_t end = 0;
    for (const auto& chunk : file.chunks) {
      if (chunk.offset != end) return false;
      end += chunk.original_size;
    }
    return end == file.size;
  };
  std::atomic<std::uint32_t> files_rehashed{0};
  auto check_file = [&](const steam::ManifestFile& file, bool bad, bool wrote) {
    std::array<std::uint8_t, 20> digest{};
    const bool zero_sha = std::all_of(file.sha_content.begin(), file.sha_content.end(), [](std::uint8_t b) { return !b; });
    bool ok = false;
    if (!bad) {
      if (file.size == 0 && zero_sha) ok = true;
      else if (!wrote && covered(file)) ok = true;
      else {
        ++files_rehashed;
        ok = FileSha1(root + "/" + file.path, &digest) && digest == file.sha_content;
      }
    }
    if (ok) ++verified;
    else ++failed;
    const auto done = ++progress->files_done;
    // a line now and then, so a long run shows in the log whether it fetches or only checks
    if (done % 250 == 0)
      note("PWSTEAM install progress files=%u/%u reused=%llu fetched=%llu failed=%u", done, progress->files_total.load(),
           static_cast<unsigned long long>(progress->reused_bytes.load()),
           static_cast<unsigned long long>(progress->fetched_bytes.load()), failed.load());
  };
  auto worker = [&](int id) {
    steam::CdnClient client(ca);
    std::vector<std::uint8_t> present_bytes, encrypted, plain;
    for (;;) {
      if (cancel.load() || full.load()) return;
      if(storage_available&&!storage_available()){storage_lost=true;full=true;return;}
      const std::size_t at = next++;
      if (at >= tasks.size()) return;
      const auto& task = tasks[at];
      const auto& chunk = task.file->chunks[task.chunk];
      const std::string path = root + "/" + task.file->path;
      bool ok = false;
      const int fd = open(path.c_str(), O_RDWR);
      if (fd >= 0) {
        present_bytes.resize(chunk.original_size);
        if (ReadAt(fd, present_bytes.data(), present_bytes.size(), chunk.offset) &&
            Sha1Of(present_bytes.data(), present_bytes.size(), chunk.sha)) {
          ok = true;
          reused += chunk.original_size;
          progress->reused_bytes += chunk.original_size;
        }
        const std::uint32_t depot_id = depots[task.depot].manifest.depot_id;
        for (int attempt = 0; !ok && attempt < 3 && !cancel.load(); ++attempt) {
          const auto& server = servers[(static_cast<std::size_t>(id) + static_cast<std::size_t>(attempt)) % servers.size()];
          encrypted.clear();
          plain.clear();
          if (client.Chunk(server, depot_id, Hex(chunk.sha), chunk.compressed_size + 4096, cancel, &encrypted) !=
              steam::CdnError::kNone)
            continue;
          if (steam::ProcessDepotChunk(encrypted, depots[task.depot].key, chunk.original_size, chunk.crc, chunk.sha,
                                       &plain) != steam::ChunkError::kNone)
            continue;
          if (!WriteAt(fd, plain, chunk.offset)) {
            const int error = errno;
            if (error == ENOSPC && !full.exchange(true)) note("PWSTEAM install write errno=%d drive_full=1", error);
            else if (error != ENOSPC && chunk_failures < 8) note("PWSTEAM install write errno=%d", error);
            break;
          }
          ok = true;
          state[task.index]->wrote = true;
          fetched += encrypted.size();
          progress->fetched_bytes += encrypted.size();
        }
        close(fd);
      }
      if (!ok) {
        if (cancel.load() || full.load()) return;
        state[task.index]->bad = true;
        if (chunk_failures++ < 8) note("PWSTEAM install chunk failed worker=%d %s", id, client.last_failure().c_str());
      }
      progress->done_bytes += chunk.original_size;
      if (--state[task.index]->left == 0)
        check_file(*task.file, state[task.index]->bad.load(), state[task.index]->wrote.load());
    }
  };
  for (const auto* file : zero_chunk_files) check_file(*file, false, false);
  std::vector<std::thread> workers;
  // Each worker waits a whole round trip for a chunk before its bytes come, and the CDNs are 50-250 ms away from some
  // consoles: more requests in flight keep the line busy meanwhile.
  const int worker_count = std::clamp(workers_wanted, 1, kMaxDownloadWorkers);
  note("PWSTEAM install workers=%d", worker_count);
  for (int i = 0; i < worker_count; ++i) workers.emplace_back(worker, i);
  for (auto& thread : workers) thread.join();
  result.verified = verified;
  result.failed = failed;
  result.fetched = fetched;
  result.reused = reused;
  result.bytes = total;
  result.ms = NowMs() - started;
  note("PWSTEAM install files=%u verified=%u failed=%u fetched=%llu reused=%llu rehashed=%u ms=%llu kib_s=%llu canceled=%d",
       result.files, result.verified, result.failed, static_cast<unsigned long long>(result.fetched),
       static_cast<unsigned long long>(result.reused), files_rehashed.load(), static_cast<unsigned long long>(result.ms),
       static_cast<unsigned long long>(result.ms ? result.fetched * 1000 / 1024 / result.ms : 0), cancel.load());
  if(storage_lost.load()||(storage_available&&!storage_available()))return fail("storage","STORAGE DRIVE DISCONNECTED OR CHANGED. DOWNLOAD CAN BE RESUMED.");
  if (cancel.load()) return fail("download", "");
  if (full.load())
    return fail("drive_full", "THE CONSOLE RAN OUT OF SPACE. WHAT WAS DOWNLOADED STAYS: FREE SOME SPACE AND INSTALL AGAIN.");
  if (result.failed || result.verified != result.files)
    return fail("verify", "SOME FILES DID NOT DOWNLOAD CORRECTLY. INSTALL AGAIN TO RETRY.");

  // the executable, then the record
  // Paths in the record are as installed on disk: appinfo's case can differ from the depots' (Windows
  // doesn't care, the console's file system does).
  progress->phase = 2;
  std::map<std::string, std::string> folder_case;
  for (const auto& folder : folders) folder_case[Lower(folder)] = folder;
  std::vector<Launch> launches = plan.launches;
  for (std::size_t i = 0; i < launches.size(); ++i) {
    LaunchCheck check;
    const auto found = files.find(Lower(launches[i].executable));
    if (found != files.end()) {
      launches[i].executable = found->second.file->path;
      ReadExecutable(root + "/" + launches[i].executable, &check, i, note);
    } else {
      note("PWSTEAM install exe entry=%zu missing_from_depots=1", i);
    }
    if (const auto folder = folder_case.find(Lower(launches[i].working_dir)); folder != folder_case.end())
      launches[i].working_dir = folder->second;
    result.checks.push_back(check);
  }
  result.launches = launches;
  if (!result.checks.empty()) {
    result.arch = result.checks.front().arch;
    result.steamstub = result.checks.front().steamstub;
  }
  if (const unsigned stub = FolderSteamStub(root, files, launches, note)) {
    result.steamstub = true;
    note("PWSTEAM install steamstub folder_exes=%u", stub);
  }
  std::string record = "{\n \"format\": 2,\n \"app\": " + std::to_string(plan.app) + ",\n \"name\": " + JsonText(plan.name) +
                       ",\n \"installdir\": " + JsonText(plan.install_dir) + ",\n \"language\": " + JsonText(plan.language) +
                       ",\n \"branch\": \"public\",\n \"depots\": [";
  for (std::size_t d = 0; d < depots.size(); ++d) {
    std::uint32_t owner_app = plan.app;
    const auto selected = std::find_if(plan.depots.begin(), plan.depots.end(), [&](const auto& item) {
      return item.id == depots[d].manifest.depot_id;
    });
    if (selected != plan.depots.end() && selected->owner_app) owner_app = selected->owner_app;
    record += std::string(d ? ", " : "") + "{\"id\": " + std::to_string(depots[d].manifest.depot_id) +
              ", \"manifest\": \"" + std::to_string(depots[d].manifest.gid) + "\", \"owner\": " +
              std::to_string(owner_app) + "}";
  }
  record += "],\n \"files\": " + std::to_string(result.files) + ",\n \"bytes\": " + std::to_string(total) +
            ",\n \"executable\": " + JsonText(launches.empty() ? std::string() : launches.front().executable) +
            ",\n \"arch\": " + JsonText(result.arch) + ",\n \"steamstub\": " + (result.steamstub ? "true" : "false") +
            ",\n \"launches\": [";
  for (std::size_t i = 0; i < launches.size(); ++i) {
    const auto& launch = launches[i];
    const auto& check = result.checks[i];
    record += std::string(i ? "," : "") + "\n  {\"executable\": " + JsonText(launch.executable) +
              ", \"arguments\": " + JsonText(launch.arguments) + ", \"working_dir\": " + JsonText(launch.working_dir) +
              ", \"description\": " + JsonText(launch.description) + ", \"type\": " + JsonText(launch.type) +
              ", \"present\": " + (check.present ? "true" : "false") + ", \"pe\": " + (check.pe ? "true" : "false") +
              ", \"arch\": " + JsonText(check.arch) + ", \"steamstub\": " + (check.steamstub ? "true" : "false") + "}";
  }
  record += std::string(launches.empty() ? "]" : "\n ]") + ",\n \"steam_api\": " + (result.steam_api ? "true" : "false") +
            ",\n \"steam_api_paths\": [";
  for (std::size_t i = 0; i < result.steam_api_paths.size(); ++i)
    record += std::string(i ? ", " : "") + JsonText(result.steam_api_paths[i]);
  record += "],\n \"installed_at\": " + std::to_string(time(nullptr)) + "\n}\n";
  const std::string record_path = root + "/" + kRecord;
  if(storage_available&&!storage_available())return fail("storage","STORAGE DRIVE DISCONNECTED OR CHANGED.");
  const int fd = open((record_path + ".tmp").c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  const bool written = fd >= 0 && write(fd, record.data(), record.size()) == static_cast<ssize_t>(record.size()) &&
                       fsync(fd) == 0;
  if (fd >= 0) close(fd);
  if (!written || rename((record_path + ".tmp").c_str(), record_path.c_str()))
    return fail("record", "COULD NOT WRITE THE INSTALL RECORD.");
  result.ok = true;
  if (!had_completed_install && !had_previous_record_file) NewInstallDefaults(root, plan.app, files, note);
  note("PWSTEAM install done");
  return result;
}


namespace {

// One folder's entries, depth first. `relative`: the folder's path below the game's root ("" for the
// root). The root's install record is left for the caller.
void RemoveEntries(const std::string& root, const std::string& relative, UninstallResult* result,
                   void (*progress)(std::uint64_t)) {
  const std::string folder = relative.empty() ? root : root + "/" + relative;
  const auto fail = [&](const std::string& path, int error) {
    ++result->failures;
    if (!result->first_errno) {
      result->first_errno = error;
      result->first_failure = path.empty() ? "." : path;
    }
  };
  const int fd = open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
  if (fd < 0) {
    fail(relative, errno);
    return;
  }
  DIR* listing = fdopendir(fd);
  if (!listing) {
    fail(relative, errno);
    close(fd);
    return;
  }
  std::vector<std::string> names;
  for (errno = 0; dirent* entry = readdir(listing); errno = 0) {
    const std::string name = entry->d_name;
    if (name == "." || name == "..") continue;
    if (relative.empty() && name == kRecord) continue;
    names.push_back(name);
  }
  if (errno) fail(relative, errno);
  closedir(listing);
  for (const auto& name : names) {
    const std::string inner = relative.empty() ? name : relative + "/" + name;
    const std::string path = root + "/" + inner;
    // a folder opens with O_DIRECTORY | O_NOFOLLOW; a file or a link doesn't, and is unlinked
    const int probe = open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (probe >= 0) {
      close(probe);
      RemoveEntries(root, inner, result, progress);
      if (pw_steam_rmdir(path.c_str())) fail(inner, errno);
      else ++result->folders;
    } else if (unlink(path.c_str())) {
      fail(inner, errno);
    } else if (++result->files % 500 == 0 && progress) {
      progress(result->files);
    }
  }
}

}  // namespace

UninstallResult RemoveGameFolder(const std::string& root, NoteFn note, void (*progress)(std::uint64_t files)) {
  UninstallResult result;
  note("PWSTEAM uninstall remove start record=%d", Installed(root));
  RemoveEntries(root, "", &result, progress);
  if (!result.failures) {
    const std::string record = root + "/" + kRecord;
    if (unlink(record.c_str()) && errno != ENOENT) {
      result.failures = 1;
      result.first_errno = errno;
      result.first_failure = kRecord;
    } else if (pw_steam_rmdir(root.c_str())) {
      result.failures = 1;
      result.first_errno = errno;
      result.first_failure = ".";
    }
  }
  result.ok = !result.failures && !PathExists(root);
  // the failing path goes on the screen only: a game's file names can name the game
  note("PWSTEAM uninstall remove ok=%d files=%llu folders=%llu failures=%llu errno=%d", result.ok,
       static_cast<unsigned long long>(result.files), static_cast<unsigned long long>(result.folders),
       static_cast<unsigned long long>(result.failures), result.first_errno);
  return result;
}

}  // namespace orbisdesk
