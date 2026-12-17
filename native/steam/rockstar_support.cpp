// SPDX-License-Identifier: GPL-3.0-or-later

#include "rockstar_support.h"

#include "playden-publisher/homebrew/publisher_refresh_fetch.hpp"
#include "runtime/publisher_pack_install.h"
#include "runtime/publisher_runtime.h"
#include "runtime/publisher_stage.h"
#include "steam/backend/http_client.h"
#include "steam/secret.h"
#include "steam_nonsteam.h"
#include "steam_storage.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

namespace orbisdesk::rockstar {
namespace runtime = playden::runtime;
namespace steam = playden::steam;

namespace {

bool Fail(std::string* reason, std::string text) {
  if (reason) *reason = std::move(text);
  return false;
}

bool EnsureDirectory(const char* path) {
  if (::mkdir(path, 0755) == 0 || errno == EEXIST) {
    struct stat st {};
    return ::lstat(path, &st) == 0 && S_ISDIR(st.st_mode);
  }
  return false;
}

bool WriteFile(const std::string& path, const std::vector<std::uint8_t>& bytes) {
  const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (fd < 0) return false;
  std::size_t at = 0;
  while (at < bytes.size()) {
    const auto count = ::write(fd, bytes.data() + at, bytes.size() - at);
    if (count < 0 && errno == EINTR) continue;
    if (count <= 0) break;
    at += static_cast<std::size_t>(count);
  }
  const bool ok = at == bytes.size() && ::fsync(fd) == 0;
  return ::close(fd) == 0 && ok;
}

std::string DownloadPath() { return std::string(kPackRoot) + "/.rockstar-pack-download.tzst"; }

bool FetchPinnedPack(const std::string& ca_bundle, const runtime::PublisherRelease& release,
                     std::string* reason) {
  steam::HttpClient http(ca_bundle);
  steam::HttpRequest request;
  request.url = runtime::PublisherArchiveUrl(runtime::kPublisherPackVersion, release);
  request.timeout_ms = 60'000;
  request.connect_timeout_ms = 15'000;
  request.max_response_bytes = static_cast<std::size_t>(release.size);
  const std::atomic<bool> cancel{false};
  auto response = http.Perform(request, cancel);
  if (!response.ok() || response.status_code != 200)
    return Fail(reason, "Playden's pinned publisher archive could not be fetched (HTTP " +
                             std::to_string(response.status_code) + ").");
  if (response.body.size() != release.size)
    return Fail(reason, "Playden's pinned publisher archive has the wrong size.");
  const std::string path = DownloadPath();
  if (!WriteFile(path, response.body)) return Fail(reason, "The publisher archive could not be saved on this console.");
  std::fill(response.body.begin(), response.body.end(), 0);
  return true;
}

bool RefreshIfNeeded(const std::string& ca_bundle, const runtime::PublisherStageManifest& manifest,
                     std::string* reason) {
  const auto account = runtime::LoadPublisherAccount(kAccountRoot, runtime::Publisher::kRockstar);
  if (account.state != runtime::PublisherAccountState::kSignedIn)
    return Fail(reason, "Sign in to Rockstar Games from Steam Big Picture settings first.");
  if (!manifest.refresh) return true;
  const auto now = static_cast<std::uint64_t>(::time(nullptr));
  const auto interval = static_cast<std::uint64_t>(manifest.refresh->every_hours) * 3600;
  if (account.renewed_at && now >= account.renewed_at && now - account.renewed_at < interval) return true;
  auto transport = playden::homebrew::PublisherRefreshFetch(ca_bundle);
  const auto outcome = runtime::RefreshPublisherAccount(kAccountRoot, runtime::Publisher::kRockstar,
                                                        manifest.account, *manifest.refresh, transport, now);
  if (outcome.result == runtime::PublisherRefreshResult::kRefreshed) return true;
  if (outcome.result == runtime::PublisherRefreshResult::kExpired)
    return Fail(reason, "The saved Rockstar sign-in expired. Sign in again from Steam Big Picture settings.");
  return Fail(reason, "The Rockstar sign-in could not be refreshed. Check the console's network and try again.");
}

}  // namespace

bool EnsurePack(const std::string& ca_bundle, std::string* pack_dir, std::string* reason) {
  if (!EnsureDirectory(kPackRoot) || !EnsureDirectory(kPackCache))
    return Fail(reason, "OrbisDesk could not create the private Rockstar support folders.");
  const auto* release = runtime::PinnedPublisherRelease(runtime::Publisher::kRockstar);
  if (!release) return Fail(reason, "This OrbisDesk build has no pinned Rockstar pack.");
  auto status = runtime::CheckPublisherPack(kPackRoot);
  if (!runtime::PublisherSupported(status, runtime::Publisher::kRockstar)) {
    if (!FetchPinnedPack(ca_bundle, *release, reason)) return false;
    runtime::PublisherPackInstall install;
    install.pack_root = kPackRoot;
    install.version = runtime::kPublisherPackVersion;
    install.release = *release;
    install.cache_root = kPackCache;
    install.log = [](const std::string& line) { if (line.find("token") == std::string::npos) fprintf(stderr, "PWSTEAM %s\n", line.c_str()); };
    std::string install_reason;
    if (!runtime::InstallPublisherPack(install, DownloadPath(), &install_reason))
      return Fail(reason, "The downloaded Rockstar pack failed its integrity or install check: " + install_reason);
    ::unlink(DownloadPath().c_str());
    status = runtime::CheckPublisherPack(kPackRoot);
  }
  if (!runtime::PublisherSupported(status, runtime::Publisher::kRockstar))
    return Fail(reason, status.message.empty() ? "The pinned Rockstar pack is not ready." : status.message);
  std::string prepared, prepare_reason;
  if (!runtime::PreparePublisherRelease(kPackRoot, kPackCache, *release, &prepared, &prepare_reason))
    return Fail(reason, "The pinned Rockstar pack could not be unpacked and verified: " + prepare_reason);
  if (pack_dir) *pack_dir = std::move(prepared);
  return true;
}

bool LoadManifest(const std::string& pack_dir, runtime::PublisherStageManifest* manifest, std::string* reason) {
  return runtime::LoadPublisherStageManifest(pack_dir, manifest, reason);
}

runtime::PublisherAccount Account() {
  return runtime::LoadPublisherAccount(kAccountRoot, runtime::Publisher::kRockstar);
}

bool RefreshAccount(const std::string& ca_bundle, const std::string& pack_dir, std::string* reason) {
  runtime::PublisherStageManifest manifest;
  if (!LoadManifest(pack_dir, &manifest, reason)) return false;
  if (!manifest.refresh) return Fail(reason, "The pinned Rockstar pack has no sign-in refresh recipe.");
  auto transport = playden::homebrew::PublisherRefreshFetch(ca_bundle);
  const auto outcome = runtime::RefreshPublisherAccount(kAccountRoot, runtime::Publisher::kRockstar,
                                                        manifest.account, *manifest.refresh, transport,
                                                        static_cast<std::uint64_t>(::time(nullptr)));
  if (outcome.result == runtime::PublisherRefreshResult::kRefreshed) return true;
  return Fail(reason, outcome.result == runtime::PublisherRefreshResult::kExpired
                          ? "The Rockstar sign-in expired. Sign in again."
                          : "The Rockstar sign-in could not be refreshed.");
}

bool SignOut(std::string* reason) {
  return runtime::SignOutPublisherAccount(kAccountRoot, runtime::Publisher::kRockstar, reason);
}

bool CredentialPath(const std::string& title_root, std::string* path, std::string* reason) {
  const auto* release = runtime::PinnedPublisherRelease(runtime::Publisher::kRockstar);
  if (!release) return Fail(reason, "This OrbisDesk build has no pinned Rockstar pack.");
  std::string archive = release->archive;
  constexpr char suffix[] = ".tzst";
  constexpr std::size_t suffix_size = sizeof(suffix) - 1;
  if (archive.size() > suffix_size && archive.compare(archive.size() - suffix_size, suffix_size, suffix) == 0)
    archive.resize(archive.size() - suffix_size);
  runtime::PublisherStageManifest manifest;
  if (!LoadManifest(std::string(kPackCache) + "/" + archive, &manifest, reason)) return false;
  if (manifest.credential_file.empty()) return Fail(reason, "The pinned Rockstar pack has no credential file path.");
  *path = orbisdesk::UnixToWindows(title_root + "/" + manifest.credential_file);
  return !path->empty() || Fail(reason, "The Rockstar credential file path cannot be mapped into Wine.");
}

bool AcceptSignIn(const std::string& ca_bundle, const std::string& pack_dir, std::string credential,
                  std::string* display, std::string* reason) {
  runtime::PublisherStageManifest manifest;
  if (!LoadManifest(pack_dir, &manifest, reason)) {
    steam::ZeroizeSecret(credential);
    return false;
  }
  if (runtime::PublisherSignInNeedsExchange(credential, manifest)) {
    auto transport = playden::homebrew::PublisherRefreshFetch(ca_bundle);
    auto exchange = runtime::ExchangePublisherSignIn(credential, *manifest.signin_exchange,
                                                     manifest.account, transport);
    steam::ZeroizeSecret(credential);
    if (!exchange.ok) return Fail(reason, exchange.message);
    credential = std::move(exchange.blob);
  }
  const bool accepted = runtime::AcceptPublisherCredential(kAccountRoot, runtime::Publisher::kRockstar,
                                                            credential, manifest.account,
                                                            static_cast<std::uint64_t>(::time(nullptr)), display,
                                                            reason);
  steam::ZeroizeSecret(credential);
  return accepted;
}

bool PrepareTitle(const std::string& ca_bundle, const std::string& pack_dir,
                  const runtime::PublisherStageManifest& manifest, const std::string& title_root,
                  std::string* reason) {
  if (!RefreshIfNeeded(ca_bundle, manifest, reason)) return false;
  const auto title = runtime::PublisherTitleFor(manifest, "12210", runtime::PublisherChoice::kAuto, std::nullopt);
  if (!title) return Fail(reason, "The pinned publisher pack does not contain a GTA IV launch recipe.");
  std::string credential;
  if (!runtime::PublisherStageValue(kAccountRoot, runtime::Publisher::kRockstar, manifest.account,
                                    &credential, reason)) return false;
  const auto credential_cleanup = [&] { steam::ZeroizeSecret(credential); };

  std::string runtime_path;
  if (manifest.runtime) {
    const std::string runtime_root = title_root + "/.playden-rockstar/runtime";
    const auto ensured = runtime::EnsurePublisherRuntime(*manifest.runtime, title_root, runtime_root);
    if (!ensured.ok) {
      credential_cleanup();
      return Fail(reason, "Social Club could not be extracted from this game's installer: " + ensured.reason);
    }
    runtime_path = orbisdesk::UnixToWindows(ensured.version_dir);
  }
  const auto staged = runtime::ApplyPublisherStage(manifest, pack_dir, title_root, "12210", *title,
                                                   runtime_path, {});
  if (!staged.ok) {
    credential_cleanup();
    return Fail(reason, "The GTA IV publisher files could not be staged: " + staged.message);
  }
  if (!runtime::WritePublisherCredential(manifest, title_root, credential, reason)) {
    credential_cleanup();
    return false;
  }
  return true;
}

}  // namespace orbisdesk::rockstar
