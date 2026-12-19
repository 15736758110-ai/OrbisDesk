// SPDX-License-Identifier: GPL-3.0-or-later
// Small OrbisDesk adapter over Playden's pinned, safety-checked Valve client installer.
#include "steam_valve_client.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>

#include "runtime/artifact_hash.h"
#include "runtime/steam_client_install.h"

namespace orbisdesk::steamclient {
namespace {

// `path` holds exactly `text`, written beside it and renamed over it
bool WriteWhole(const std::string& path, const std::string& text, mode_t mode) {
  const std::string temporary = path + ".orbisdesk-new";
  ::unlink(temporary.c_str());
  const int out = ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, mode);
  if (out < 0) return false;
  std::size_t written = 0;
  while (written < text.size()) {
    const auto got = ::write(out, text.data() + written, text.size() - written);
    if (got <= 0) break;
    written += static_cast<std::size_t>(got);
  }
  const bool ok = written == text.size() && ::fchmod(out, mode) == 0 && ::fsync(out) == 0;
  ::close(out);
  if (!ok || ::rename(temporary.c_str(), path.c_str()) != 0) {
    ::unlink(temporary.c_str());
    return false;
  }
  return true;
}

bool ReadWhole(const std::string& path, std::size_t max, std::string* text) {
  const int in = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW);
  if (in < 0) return false;
  text->clear();
  char buffer[65536];
  ssize_t got = 0;
  while ((got = ::read(in, buffer, sizeof buffer)) > 0 && text->size() <= max) text->append(buffer, static_cast<std::size_t>(got));
  ::close(in);
  return got == 0 && text->size() <= max;
}

// A whole client installed with an earlier OrbisDesk host (a new package changes steam-host.exe, and with it the hash
// Playden's marker and check carry) takes the packaged host in place of its steam.exe, so Online mode doesn't download
// Valve's ~60 MB again. Only a client whose marker names the steam.exe it has (the earlier host, intact) and that has
// its client DLLs; anything else is left to a fresh download. Nothing but OrbisDesk's own host ends up as steam.exe.
bool TakeNewHost(const std::string& client_folder, const std::string& host_exe, const std::string& host_hash) {
  std::string marker, host;
  if (!ReadWhole(client_folder + "/.playden-steam-client", 128, &marker)) return false;
  const auto space = marker.find(' ');
  if (space == std::string::npos || !space || marker.size() != space + 1 + 64 + 1 || marker.back() != '\n') return false;
  const std::string version = marker.substr(0, space), old_hash = marker.substr(space + 1, 64);
  if (!std::all_of(version.begin(), version.end(), [](char c) { return c >= '0' && c <= '9'; }) || old_hash == host_hash)
    return false;
  if (playden::runtime::HashArtifactFile(client_folder + "/steam.exe").value_or("") != old_hash ||
      !playden::runtime::HashArtifactFile(client_folder + "/steamclient64.dll") ||
      !playden::runtime::HashArtifactFile(client_folder + "/steamclient.dll"))
    return false;
  if (!ReadWhole(host_exe, 64u << 20, &host) || !WriteWhole(client_folder + "/steam.exe", host, 0755)) return false;
  if (playden::runtime::HashArtifactFile(client_folder + "/steam.exe").value_or("") != host_hash) return false;
  return WriteWhole(client_folder + "/.playden-steam-client", version + " " + host_hash + "\n", 0644);
}

}  // namespace

ValveClientResult InstalledValveClient(const std::string& client_folder, const std::string& host_exe) {
  ValveClientResult current;
  const auto host_hash = playden::runtime::HashArtifactFile(host_exe);
  if (!host_hash) {
    current.error = "OrbisDesk 的 Steam 宿主缺失或无法读取";
    return current;
  }
  if (!playden::runtime::SteamClientInstalled(client_folder, *host_hash)) TakeNewHost(client_folder, host_exe, *host_hash);
  if (const auto version = playden::runtime::SteamClientInstalled(client_folder, *host_hash)) {
    const auto client_hash = playden::runtime::HashArtifactFile(client_folder + "/steamclient64.dll");
    if (client_hash && playden::runtime::HashArtifactFile(client_folder + "/steamclient.dll")) {
      current.ok = true;
      current.version = *version;
      current.client_sha256 = *client_hash;
      return current;
    }
  }
  current.error = "Valve Steam 客户端尚未下载";
  return current;
}

ValveClientResult EnsureValveClient(playden::steam::HttpClient& http, const std::atomic<bool>& cancel,
                                    const std::string& client_folder, const std::string& host_exe,
                                    const ValveClientProgress& progress) {
  ValveClientResult result;
  const auto host_hash = playden::runtime::HashArtifactFile(host_exe);
  if (!host_hash) {
    result.error = "OrbisDesk 的 Steam 宿主缺失或无法读取";
    return result;
  }
  if (progress.phase) progress.phase->store(0);
  ValveClientResult current = InstalledValveClient(client_folder, host_exe);

  playden::steam::HttpRequest manifest_request;
  manifest_request.url = std::string(playden::runtime::kSteamClientCdn) + playden::runtime::kSteamClientManifest;
  manifest_request.timeout_ms = 20'000;
  manifest_request.max_response_bytes = 64 * 1024;
  manifest_request.headers.emplace_back("User-Agent", "OrbisDesk");
  const auto manifest_response = http.Perform(manifest_request, cancel);
  if (!manifest_response.ok() || manifest_response.status_code != 200) {
    if (current.ok) return current;
    result.error = "无法下载 Valve Steam 客户端清单";
    return result;
  }
  const std::string manifest_text(manifest_response.body.begin(), manifest_response.body.end());
  const auto manifest = playden::runtime::ParseSteamClientManifest(manifest_text);
  if (!manifest) {
    if (current.ok) return current;
    result.error = "无法读取 Valve Steam 客户端清单";
    return result;
  }
  if (current.ok && current.version == manifest->version) return current;
  if (progress.total) progress.total->store(manifest->package.bytes);
  if (progress.phase) progress.phase->store(1);

  playden::runtime::RangeFetch fetch = [&](const std::string& url, std::uint64_t offset, std::uint64_t length,
                                           std::string* error) -> std::optional<std::string> {
    if (cancel.load(std::memory_order_relaxed)) {
      *error = "下载已取消";
      return std::nullopt;
    }
    if (!length || length > 8 * 1024 * 1024) {
      *error = "Valve 客户端下载范围无效";
      return std::nullopt;
    }
    playden::steam::HttpRequest request;
    request.url = url;
    request.timeout_ms = 60'000;
    request.max_response_bytes = static_cast<std::size_t>(length);
    request.headers.emplace_back("User-Agent", "OrbisDesk");
    request.headers.emplace_back("Range", "bytes=" + std::to_string(offset) + "-" +
                                              std::to_string(offset + length - 1));
    const auto response = http.Perform(request, cancel);
    if (!response.ok() || response.status_code != 206 || response.body.size() != length) {
      *error = response.ok() ? "Valve 客户端 CDN 返回的分片不完整" : playden::steam::HttpFailureName(response);
      return std::nullopt;
    }
    // ranges come in order from where the kept part ends: what is in place is the end of this one
    const std::uint64_t placed = offset + length;
    if (progress.done) progress.done->store(placed);
    if (progress.fetched) progress.fetched->fetch_add(length);
    if (progress.phase && placed >= manifest->package.bytes) progress.phase->store(3);
    return std::string(reinterpret_cast<const char*>(response.body.data()), response.body.size());
  };

  const auto installed = playden::runtime::InstallSteamClient(client_folder, host_exe, fetch, *manifest,
                                                               /*replace=*/false, *host_hash);
  if (installed.result != "installed" && installed.result != "already") {
    result.error = installed.detail.empty() ? "Valve Steam 客户端无法安装" : installed.detail;
    return result;
  }
  result.ok = true;
  result.installed_now = installed.result == "installed";
  result.version = installed.version;
  result.client_sha256 = installed.client_dll_sha256;
  if (result.client_sha256.empty()) {
    const auto digest = playden::runtime::HashArtifactFile(client_folder + "/steamclient64.dll");
    if (digest) result.client_sha256 = *digest;
  }
  if (result.client_sha256.empty()) {
    result.ok = false;
    result.error = "Valve Steam 客户端缺少可读的 64 位客户端 DLL";
  }
  return result;
}

bool ClearValveClientSignIn(const std::string& client_folder) {
  return playden::runtime::RemoveSteamClientSignIn(client_folder);
}

}  // namespace orbisdesk::steamclient
