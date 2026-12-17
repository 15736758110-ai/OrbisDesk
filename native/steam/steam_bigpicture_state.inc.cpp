// SPDX-License-Identifier: GPL-3.0-or-later
// Included inside steam_client.cpp's namespace before the install pages: Big Picture's saved settings, the
// native calls it may use, and the download that runs in the background (docs/STEAM_BIG_PICTURE.md).

#if defined(STEAM_HOST)
#define ORBIS_DIR "."
#else
#define ORBIS_DIR "/data/orbisdesk"
#endif
// read by native/wine_hardware.c before Wine starts: "mode=desktop" or "mode=bigpicture"
constexpr char kStartupFile[] = ORBIS_DIR "/startup.ini";
constexpr char kFavoritesFile[] = DATA_DIR "/favorites.txt";
constexpr char kPlayedFile[] = DATA_DIR "/played.txt";
constexpr char kInstallLocationFile[] = DATA_DIR "/install-location.txt";
constexpr char kQueuedInstallsFile[] = DATA_DIR "/queued-installs.txt";
constexpr char kQueuedInstallOptionsFile[] = DATA_DIR "/queued-install-options.txt";
constexpr char kArtDir[] = DATA_DIR "/art";
// platform/ps4/pw_shell_open.h: Explorer's launch bridge (Z:\orbisdesk\process-p014\title-launch)
constexpr char kTitleLaunchDir[] = ORBIS_DIR "/process-p014";

// native/wine_hardware.c and native/hw_overlay.c, inside OrbisDesk's title; weak, so the standalone title and
// the host link without them
extern "C" int pw_hw_bigpicture_boot(void) __attribute__((weak));
extern "C" const char* pw_hw_restart_mode(const char* mode) __attribute__((weak));
extern "C" void pw_hw_close_title(void) __attribute__((weak));
extern "C" int pw_hw_open_programs(void) __attribute__((weak));
extern "C" const char* pw_hw_app_version(void) __attribute__((weak));

// ---- OrbisDesk published-release check ----
// The checker reads published OrbisDesk releases, including the project's beta releases (which the
// publisher marks prerelease=true). Drafts and workflow artifacts are excluded. It never stages an
// install: a verified PKG is saved under /data/pkg for Package Installer.
enum class ReleaseUpdatePhase { kIdle, kChecking, kUpToDate, kNoRelease, kAvailable, kDownloading, kDownloaded, kFailed };
struct ReleaseUpdateSnapshot {
  ReleaseUpdatePhase phase = ReleaseUpdatePhase::kIdle;
  std::string version, tag, url, sha256, path, error;
  std::uint64_t size = 0, done = 0;
};
struct ReleaseUpdateState {
  std::mutex mutex;
  ReleaseUpdateSnapshot value;
  std::atomic<bool> busy{false};
};
ReleaseUpdateState release_update;

ReleaseUpdateSnapshot ReleaseUpdateStatus() {
  std::lock_guard<std::mutex> lock(release_update.mutex);
  return release_update.value;
}

void SetReleaseUpdate(const std::function<void(ReleaseUpdateSnapshot&)>& change) {
  std::lock_guard<std::mutex> lock(release_update.mutex);
  change(release_update.value);
}

bool ValidOrbisVersion(const std::string& version) {
  return version.size() == 5 && version[0] >= '0' && version[0] <= '9' && version[1] >= '0' && version[1] <= '9' &&
         version[2] == '.' && version[3] >= '0' && version[3] <= '9' && version[4] >= '0' && version[4] <= '9';
}

std::string ReleaseHeader(const steam::HttpResponse& response, const char* name) {
  for (const auto& [key, value] : response.headers) {
    if (key.size() != strlen(name)) continue;
    bool equal = true;
    for (std::size_t i = 0; i < key.size(); ++i)
      if (tolower(static_cast<unsigned char>(key[i])) != tolower(static_cast<unsigned char>(name[i]))) equal = false;
    if (equal) return value;
  }
  return {};
}

bool AllowedReleaseHost(const std::string& url) {
  constexpr char prefix[] = "https://";
  if (url.compare(0, sizeof(prefix) - 1, prefix) != 0) return false;
  const auto end = url.find_first_of("/?#", sizeof(prefix) - 1);
  std::string host = url.substr(sizeof(prefix) - 1, end == std::string::npos ? std::string::npos : end - (sizeof(prefix) - 1));
  if (host.empty() || host.find_first_of("@:") != std::string::npos) return false;
  for (char& c : host) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
  constexpr char suffix[] = ".githubusercontent.com";
  return host == "github.com" || host == "release-assets.githubusercontent.com" ||
         (host.size() > sizeof(suffix) - 1 && host.compare(host.size() - (sizeof(suffix) - 1), sizeof(suffix) - 1, suffix) == 0);
}

struct OrbisDeskReleaseAsset {
  std::string version, tag, url, sha256;
  std::uint64_t size = 0;
};

std::optional<OrbisDeskReleaseAsset> ParseOrbisDeskReleases(const std::string& body, std::string* error) {
  steam::json::Limits limits;
  limits.max_bytes = 8 << 20;
  limits.max_values = 262144;
  limits.max_string_bytes = 2 << 20;
  const auto json = steam::json::Parse(body, limits);
  if (!json || !json->is_array()) { *error = "GitHub release list could not be read"; return std::nullopt; }
  constexpr char tag_prefix[] = "orbisdesk-";
  // GitHub orders releases by their commit's date, not by version, and one bad entry must not hide
  // the others; every valid published release is considered and the highest version wins.
  std::optional<OrbisDeskReleaseAsset> best;
  for (const auto& entry : json->array()) {
    if (!entry.is_object()) continue;
    const auto* draft = entry.Find("draft");
    const auto* tag = entry.Find("tag_name");
    if (!draft || !draft->is_bool() || draft->boolean() || !tag || !tag->is_string() ||
        tag->text().compare(0, sizeof(tag_prefix) - 1, tag_prefix) != 0)
      continue;

    OrbisDeskReleaseAsset release;
    release.tag = tag->text();
    if (release.tag.size() != sizeof(tag_prefix) - 1 + 5 + 1 + 12 || release.tag[15] != '-') {
      *error = "The newest published OrbisDesk release has an invalid tag";
      continue;
    }
    release.version = release.tag.substr(sizeof(tag_prefix) - 1, 5);
    if (!ValidOrbisVersion(release.version)) { *error = "The published OrbisDesk version is invalid"; continue; }
    bool tag_ok = true;
    for (std::size_t i = 16; i < release.tag.size(); ++i)
      if (!isxdigit(static_cast<unsigned char>(release.tag[i]))) tag_ok = false;
    if (!tag_ok) { *error = "The published OrbisDesk release tag is invalid"; continue; }
    const auto* assets = entry.Find("assets");
    if (!assets || !assets->is_array()) { *error = "The published OrbisDesk release has no package assets"; continue; }
    bool found = false;
    for (const auto& asset : assets->array()) {
      if (!asset.is_object()) continue;
      const auto* name = asset.Find("name");
      if (!name || !name->is_string() || name->text() != "OrbisDesk.pkg") continue;
      const auto* size = asset.Find("size");
      const auto* digest = asset.Find("digest");
      const auto* url = asset.Find("browser_download_url");
      if (size) release.size = size->AsUint64().value_or(0);
      if (digest && digest->is_string() && digest->text().compare(0, 7, "sha256:") == 0)
        release.sha256 = digest->text().substr(7);
      if (url && url->is_string()) release.url = url->text();
      const std::string expected = "https://github.com/jl-casella/OrbisDesk/releases/download/" + release.tag + "/OrbisDesk.pkg";
      if (!release.size || release.size > (8ull << 30) || release.sha256.size() != 64 || release.url != expected ||
          !AllowedReleaseHost(release.url)) {
        *error = "The published OrbisDesk package is missing its size, checksum, or expected download URL";
        break;
      }
      bool sum_ok = true;
      for (char& c : release.sha256) {
        if (!isxdigit(static_cast<unsigned char>(c))) sum_ok = false;
        c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
      }
      if (!sum_ok) { *error = "The published OrbisDesk package checksum is invalid"; break; }
      found = true;
      break;
    }
    if (!found) {
      if (error->empty()) *error = "The newest published OrbisDesk release has no OrbisDesk.pkg asset";
      continue;
    }
    if (!best || release.version > best->version) best = release;
  }
  if (best) { error->clear(); return best; }
  if (error->empty()) *error = "No published OrbisDesk release was found";
  return std::nullopt;
}

steam::HttpResponse ReleaseGet(steam::HttpClient& http, const std::string& url, const std::string& range,
                               std::size_t limit) {
  steam::HttpRequest request;
  request.url = url;
  request.timeout_ms = 120'000;  // a 4 MiB range on slow Wi-Fi
  request.max_response_bytes = limit;
  request.headers = {{"User-Agent", "OrbisDesk"}, {"Accept", "application/octet-stream"}};
  if (!range.empty()) request.headers.emplace_back("Range", "bytes=" + range);
  static const std::atomic<bool> never_cancel{false};
  return http.Perform(request, never_cancel);
}

std::optional<std::string> ResolveReleaseAssetUrl(steam::HttpClient& http, const OrbisDeskReleaseAsset& release,
                                                  std::string* error) {
  std::string url = release.url;
  for (int redirects = 0; redirects <= 5; ++redirects) {
    if (!AllowedReleaseHost(url)) { *error = "GitHub redirected the package to an untrusted host"; return std::nullopt; }
    const auto response = ReleaseGet(http, url, "0-0", 1024);
    if (response.status_code == 301 || response.status_code == 302 || response.status_code == 303 ||
        response.status_code == 307 || response.status_code == 308) {
      url = ReleaseHeader(response, "location");
      if (url.empty()) { *error = "GitHub package redirect had no destination"; return std::nullopt; }
      continue;
    }
    const std::string content_range = ReleaseHeader(response, "content-range");
    if (!response.ok() || response.status_code != 206 || response.body.size() != 1 ||
        content_range != "bytes 0-0/" + std::to_string(release.size)) {
      *error = "GitHub package download does not support verified range requests";
      return std::nullopt;
    }
    return url;
  }
  *error = "GitHub package has too many redirects";
  return std::nullopt;
}

std::string Sha256Hex(const std::string& path, bool* ok) {
  *ok = false;
  const int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW);
  if (fd < 0) return {};
  mbedtls_sha256_context context;
  mbedtls_sha256_init(&context);
  int rc = mbedtls_sha256_starts(&context, 0);
  std::vector<unsigned char> buffer(1 << 20);
  while (!rc) {
    const ssize_t got = read(fd, buffer.data(), buffer.size());
    if (got < 0 && errno == EINTR) continue;
    if (got < 0) { rc = -1; break; }
    if (!got) break;
    rc = mbedtls_sha256_update(&context, buffer.data(), static_cast<std::size_t>(got));
  }
  unsigned char digest[32]{};
  if (!rc) rc = mbedtls_sha256_finish(&context, digest);
  mbedtls_sha256_free(&context);
  close(fd);
  if (rc) return {};
  static constexpr char hex[] = "0123456789abcdef";
  std::string result;
  result.reserve(64);
  for (const auto byte : digest) result.push_back(hex[byte >> 4]), result.push_back(hex[byte & 15]);
  *ok = true;
  return result;
}

struct ReleaseUpdateJob { std::string ca; bool download = false; OrbisDeskReleaseAsset asset; };

void ReleaseUpdateFailed(const std::string& message) {
  SetReleaseUpdate([&](ReleaseUpdateSnapshot& s) { s.phase = ReleaseUpdatePhase::kFailed; s.error = message; });
  release_update.busy = false;
  note("PWSTEAM release-update failed reason=%s", message.c_str());
  steam_ui_poke();
}

void DownloadOrbisDeskRelease(steam::HttpClient& http, const OrbisDeskReleaseAsset& release) {
  if (mkdir("/data/pkg", 0777) != 0 && errno != EEXIST) { ReleaseUpdateFailed("Cannot create /data/pkg"); return; }
  // The SDK libc's struct stat is not the PS4 kernel's (steam_nonsteam.cpp): no stat()/fstat() field is read
  // here. A directory is checked by opening it as one, and file sizes come from lseek.
  {
    const int directory = open("/data/pkg", O_RDONLY | O_DIRECTORY);
    if (directory < 0) { ReleaseUpdateFailed("/data/pkg is not a directory"); return; }
    close(directory);
  }
  const std::string path = "/data/pkg/OrbisDesk-" + release.version + "-" + release.tag.substr(release.tag.size() - 12) + ".pkg";
  const std::string part = path + ".part";
  {
    // a package already downloaded and verified is not fetched again
    bool reuse_ok = false;
    const int existing_fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW);
    const off_t existing_size = existing_fd >= 0 ? lseek(existing_fd, 0, SEEK_END) : -1;
    const bool present = existing_size >= 0 && static_cast<std::uint64_t>(existing_size) == release.size;
    if (existing_fd >= 0) close(existing_fd);
    if (present) {  // VERIFYING... while the package already in /data/pkg is checked
      SetReleaseUpdate([&](ReleaseUpdateSnapshot& s) { s.size = release.size; s.done = release.size; });
      steam_ui_poke();
    }
    const std::string existing_sum = present ? Sha256Hex(path, &reuse_ok) : std::string();
    if (existing_fd >= 0)
      note("PWSTEAM release-update existing package size=%lld present=%d verified=%d",
           static_cast<long long>(existing_size), present ? 1 : 0,
           reuse_ok && existing_sum == release.sha256 ? 1 : 0);
    if (present && reuse_ok && existing_sum == release.sha256) {
      SetReleaseUpdate([&](ReleaseUpdateSnapshot& s) {
        s.phase = ReleaseUpdatePhase::kDownloaded; s.path = path; s.size = release.size; s.done = release.size;
      });
      steam_ui_poke();
      return;
    }
  }
  int fd = open(part.c_str(), O_CREAT | O_RDWR | O_NOFOLLOW, 0666);
  if (fd < 0) { ReleaseUpdateFailed("Cannot create the package download in /data/pkg"); return; }
  const off_t part_size = lseek(fd, 0, SEEK_END);
  if (part_size < 0) { close(fd); ReleaseUpdateFailed("Package partial file is invalid"); return; }
  std::uint64_t done = static_cast<std::uint64_t>(part_size);
  if (done > release.size) {
    if (ftruncate(fd, 0) != 0) { close(fd); ReleaseUpdateFailed("Cannot reset the partial package"); return; }
    done = 0;
  }
  // statvfs in this title's sandbox can return 0 without filling the struct
  // (#302), which read as no free space. Measure as the Steam installer does; a reading that can't be made
  // doesn't stop the download, and a drive that really is full fails the write instead.
  const auto space = orbisdesk::MeasureFreeSpace("/data/pkg");
  if (!space.ok) {
    note("PWSTEAM release-update free_space unknown %s", space.detail.c_str());
  } else if (space.bytes < release.size - done + (64ull << 20)) {
    close(fd);
    ReleaseUpdateFailed("Not enough free space in /data/pkg for this package");
    return;
  }
  constexpr std::uint64_t chunk_size = 4ull << 20;
  std::string target;
  SetReleaseUpdate([&](ReleaseUpdateSnapshot& s) {
    s.phase = ReleaseUpdatePhase::kDownloading; s.path = path; s.size = release.size; s.done = done;
  });
  note("PWSTEAM release-update download from=%llu of=%llu", static_cast<unsigned long long>(done),
       static_cast<unsigned long long>(release.size));
  steam_ui_poke();
  while (done < release.size) {
    if (target.empty() || done % (32ull << 20) == 0) {
      std::string error;
      const auto resolved = ResolveReleaseAssetUrl(http, release, &error);
      if (!resolved) { close(fd); ReleaseUpdateFailed(error); return; }
      target = *resolved;
    }
    const std::uint64_t end = std::min(release.size, done + chunk_size) - 1;
    const auto response = ReleaseGet(http, target, std::to_string(done) + "-" + std::to_string(end),
                                     static_cast<std::size_t>(end - done + 1));
    const std::string expected = "bytes " + std::to_string(done) + "-" + std::to_string(end) + "/" +
                                 std::to_string(release.size);
    if (!response.ok() || response.status_code != 206 || response.body.size() != end - done + 1 ||
        ReleaseHeader(response, "content-range") != expected) {
      // A signed GitHub asset URL can expire during a large transfer; resolve it again before giving up.
      target.clear();
      std::string error;
      const auto resolved = ResolveReleaseAssetUrl(http, release, &error);
      if (!resolved) { close(fd); ReleaseUpdateFailed(error); return; }
      target = *resolved;
      const auto retry = ReleaseGet(http, target, std::to_string(done) + "-" + std::to_string(end),
                                    static_cast<std::size_t>(end - done + 1));
      if (!retry.ok() || retry.status_code != 206 || retry.body.size() != end - done + 1 ||
          ReleaseHeader(retry, "content-range") != expected) {
        close(fd); ReleaseUpdateFailed("GitHub package transfer stopped before it could be verified"); return;
      }
      std::size_t written = 0;
      while (written < retry.body.size()) {
        const ssize_t n = pwrite(fd, retry.body.data() + written, retry.body.size() - written,
                                 static_cast<off_t>(done + written));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { close(fd); ReleaseUpdateFailed("Could not write the package to /data/pkg"); return; }
        written += static_cast<std::size_t>(n);
      }
    } else {
      std::size_t written = 0;
      while (written < response.body.size()) {
        const ssize_t n = pwrite(fd, response.body.data() + written, response.body.size() - written,
                                 static_cast<off_t>(done + written));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { close(fd); ReleaseUpdateFailed("Could not write the package to /data/pkg"); return; }
        written += static_cast<std::size_t>(n);
      }
    }
    done = end + 1;
    if (fsync(fd) != 0) { close(fd); ReleaseUpdateFailed("Could not save package download progress"); return; }
    SetReleaseUpdate([&](ReleaseUpdateSnapshot& s) { s.done = done; });
  }
  close(fd);
  steam_ui_poke();  // the row shows VERIFYING... while the whole package is hashed
  bool hash_ok = false;
  const std::string actual = Sha256Hex(part, &hash_ok);
  if (!hash_ok || actual != release.sha256) {
    unlink(part.c_str());
    ReleaseUpdateFailed("Downloaded package SHA-256 does not match the published release");
    return;
  }
  if (rename(part.c_str(), path.c_str()) != 0) { ReleaseUpdateFailed("Could not finish the package in /data/pkg"); return; }
  SetReleaseUpdate([&](ReleaseUpdateSnapshot& s) { s.phase = ReleaseUpdatePhase::kDownloaded; s.path = path; s.done = s.size; });
  release_update.busy = false;
  note("PWSTEAM release-update downloaded version=%s bytes=%llu sha256=verified", release.version.c_str(),
       static_cast<unsigned long long>(release.size));
  steam_ui_poke();
}

void* ReleaseUpdateWorker(void* opaque) {
  std::unique_ptr<ReleaseUpdateJob> job(static_cast<ReleaseUpdateJob*>(opaque));
  steam::HttpClient http(job->ca);
  if (job->download) {
    DownloadOrbisDeskRelease(http, job->asset);
    return nullptr;
  }
  steam::HttpRequest request;
  request.url = "https://api.github.com/repos/jl-casella/OrbisDesk/releases?per_page=100";
  request.timeout_ms = 20'000;
  request.max_response_bytes = 8 << 20;
  request.headers = {{"User-Agent", "OrbisDesk"}, {"Accept", "application/vnd.github+json"}, {"X-GitHub-Api-Version", "2022-11-28"}};
  static const std::atomic<bool> never_cancel{false};
  const auto response = http.Perform(request, never_cancel);
  if (!response.ok() || response.status_code != 200) {
    ReleaseUpdateFailed("Could not check GitHub releases (HTTP " + std::to_string(response.status_code) + ", " +
                        steam::HttpFailureName(response) + ")");
    return nullptr;
  }
  const std::string body(response.body.begin(), response.body.end());
  std::string error;
  const auto release = ParseOrbisDeskReleases(body, &error);
  if (!release) { ReleaseUpdateFailed(error); return nullptr; }
  const char* current = pw_hw_app_version ? pw_hw_app_version() : nullptr;
  if (!current || !ValidOrbisVersion(current)) { ReleaseUpdateFailed("Could not read this OrbisDesk version"); return nullptr; }
  if (release->version <= current) {
    SetReleaseUpdate([&](ReleaseUpdateSnapshot& s) {
      s.phase = ReleaseUpdatePhase::kUpToDate; s.version = release->version; s.tag = release->tag; s.error.clear();
    });
    release_update.busy = false;
    note("PWSTEAM release-update current=%s latest=%s", current, release->version.c_str());
    steam_ui_poke();
    return nullptr;
  }
  SetReleaseUpdate([&](ReleaseUpdateSnapshot& s) {
    s.phase = ReleaseUpdatePhase::kAvailable; s.version = release->version; s.tag = release->tag;
    s.url = release->url; s.sha256 = release->sha256; s.size = release->size; s.done = 0; s.error.clear();
  });
  release_update.busy = false;
  note("PWSTEAM release-update available version=%s bytes=%llu", release->version.c_str(),
       static_cast<unsigned long long>(release->size));
  steam_ui_poke();
  return nullptr;
}

bool StartReleaseUpdateJob(const std::string& ca, bool download) {
  bool expected = false;
  if (!release_update.busy.compare_exchange_strong(expected, true)) return false;
  auto* job = new ReleaseUpdateJob;
  job->ca = ca;
  job->download = download;
  if (download) {
    const auto state = ReleaseUpdateStatus();
    if (state.phase != ReleaseUpdatePhase::kAvailable) { delete job; release_update.busy = false; return false; }
    job->asset = {state.version, state.tag, state.url, state.sha256, state.size};
    SetReleaseUpdate([](ReleaseUpdateSnapshot& s) { s.phase = ReleaseUpdatePhase::kDownloading; s.size = 0; s.done = 0; });  // "DOWNLOADING..." until the worker reads the partial file
  } else {
    SetReleaseUpdate([](ReleaseUpdateSnapshot& s) { s.phase = ReleaseUpdatePhase::kChecking; s.error.clear(); });
  }
  pthread_t thread{};
  pthread_attr_t attributes;
  pthread_attr_init(&attributes);
  pthread_attr_setstacksize(&attributes, 2 << 20);
  pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
  const int rc = pthread_create(&thread, &attributes, ReleaseUpdateWorker, job);
  pthread_attr_destroy(&attributes);
  if (rc) {
    delete job;
    release_update.busy = false;
    ReleaseUpdateFailed("Could not start the release check worker");
    return false;
  }
  note("PWSTEAM release-update job=%s started=1", download ? "download" : "check");
  return true;
}

bool InOrbisDesk() {
#ifdef STEAM_UI_HOSTED
  return true;
#else
  return false;
#endif
}
bool BigPictureBoot() { return pw_hw_bigpicture_boot && pw_hw_bigpicture_boot(); }
// Big Picture because startup.ini says so, not because Start's "Steam Big Picture" asked for it
bool BigPictureStartup() { return pw_hw_bigpicture_boot && pw_hw_bigpicture_boot() == 2; }

std::string FirstLine(const std::string& path) {
  std::string text;
  int error = 0;
  if (!ReadAll(path, &text, &error)) return "";
  const auto end = text.find_first_of("\r\n");
  return end == std::string::npos ? text : text.substr(0, end);
}

bool StartupBigPicture() {
  std::string text;
  int error = 0;
  if (!ReadAll(kStartupFile, &text, &error)) return false;
  return text.find("mode=bigpicture") != std::string::npos;
}
bool SaveStartupMode(bool bigpicture) {
  const bool ok = WriteText(kStartupFile, bigpicture ? "mode=bigpicture\n" : "mode=desktop\n", 0644);
  note("PWSTEAM bigpicture startup_mode=%s saved=%d", bigpicture ? "bigpicture" : "desktop", ok);
  return ok;
}

std::set<std::uint32_t> LoadFavorites() {
  std::set<std::uint32_t> out;
  std::string text;
  int error = 0;
  if (!ReadAll(kFavoritesFile, &text, &error)) return out;
  for (std::size_t at = 0; at < text.size();) {
    const auto end = text.find('\n', at);
    const auto line = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
    if (!line.empty()) out.insert(static_cast<std::uint32_t>(strtoul(line.c_str(), nullptr, 10)));
    if (end == std::string::npos) break;
    at = end + 1;
  }
  out.erase(0);
  return out;
}
void SaveFavorites(const std::set<std::uint32_t>& favorites) {
  std::string text;
  for (auto app : favorites) text += std::to_string(app) + "\n";
  if (!WriteText(kFavoritesFile, text, 0600)) note("PWSTEAM bigpicture favorites saved=0 errno=%d", errno);
}

// app -> the last time Play started it
std::map<std::uint32_t, std::uint64_t> LoadPlayed() {
  std::map<std::uint32_t, std::uint64_t> out;
  std::string text;
  int error = 0;
  if (!ReadAll(kPlayedFile, &text, &error)) return out;
  for (std::size_t at = 0; at < text.size();) {
    const auto end = text.find('\n', at);
    unsigned long app = 0;
    unsigned long long when = 0;
    if (sscanf(text.c_str() + at, "%lu %llu", &app, &when) == 2 && app) out[static_cast<std::uint32_t>(app)] = when;
    if (end == std::string::npos) break;
    at = end + 1;
  }
  return out;
}
void SavePlayed(const std::map<std::uint32_t, std::uint64_t>& played) {
  std::string text;
  for (const auto& [app, when] : played) text += std::to_string(app) + " " + std::to_string(when) + "\n";
  if (!WriteText(kPlayedFile, text, 0600)) note("PWSTEAM bigpicture played saved=0 errno=%d", errno);
}

// the drive new installs go to without asking: a GameStorage id ("internal" or a USB library's), empty: ask
std::string DefaultStorageId() { return FirstLine(kInstallLocationFile); }
bool SaveDefaultStorageId(const std::string& id) {
  const bool ok = WriteText(kInstallLocationFile, id.empty() ? "" : id + "\n", 0600);
  note("PWSTEAM bigpicture install_location=%s saved=%d", id.empty() ? "ask" : id == "internal" ? "internal" : "usb", ok);
  return ok;
}
// the default drive, prepared, when one is set and present
bool DefaultInstallStorage(orbisdesk::GameStorage* storage) {
  const std::string id = DefaultStorageId();
  if (id.empty()) return false;
  for (auto& volume : orbisdesk::GameStorages()) {
    if (volume.id != id) continue;
    std::string error;
    *storage = volume;
    if (orbisdesk::PrepareGameStorage(storage, &error)) return true;
    note("PWSTEAM bigpicture default_location prepare=0");
    return false;
  }
  note("PWSTEAM bigpicture default_location present=0");
  return false;
}

// ---- the download in the background ----
// One install at a time, as the client always did: after its plan and the user's go-ahead it runs on a thread
// of its own while the screens stay usable (Big Picture only; the text client kept its progress page). Its
// result is shown once it ends.
struct Download {
  // Valve's Steam client for games in Online mode (docs/STEAM_ONLINE.md), not a game: app stays 0, and plan
  // and storage are unused
  bool steam_client = false;
  // an Epic game (native/epic/epic_ui.inc.cpp, StartEpicInstall): plan, precheck and storage's library are unused
  bool epic = false;
  bool epic_update = false;  // an Epic game's update (StartEpicUpdate), not its install
  // a GOG game (native/gog/gog_ui.inc.cpp, StartGogInstall): as an Epic game's
  bool gog = false;
  bool gog_update = false;  // a GOG game's update (StartGogUpdate), not its install
  std::uint32_t app = 0;
  std::string name, root, drive;
  orbisdesk::GameStorage storage;
  orbisdesk::InstallPlan plan;
  bool again = false, unmeasured_ok = false, emulator = false;
  std::atomic<bool> cancel{false}, done{false};
  orbisdesk::InstallProgress progress;
  orbisdesk::InstallResult result;
  std::string page;  // the result page's text, once done
  // a pthread with a 2 MB stack, as the client's own thread and the library refresh have (StartDownload): a
  // std::thread gets the default stack, likely too small for the install's end (FinishInstall)
  pthread_t runner{};
  bool threaded = false;  // runner exists and is joined when the download is collected
  std::function<void()> work;
  // the speed over the last few seconds
  std::uint64_t window_fetched = 0;
  std::chrono::steady_clock::time_point window_start = std::chrono::steady_clock::now();
  double rate = 0;
  bool fetching = false;
  void Sample() {
    const auto now = std::chrono::steady_clock::now();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - window_start).count();
    if (ms < 3000) return;
    const auto fetched = progress.fetched_bytes.load();
    rate = static_cast<double>(fetched - window_fetched) * 1000.0 / static_cast<double>(ms);
    fetching = fetched != window_fetched;
    window_fetched = fetched;
    window_start = now;
  }
  int Permille() const {
    const auto total = progress.total_bytes.load(), placed = progress.done_bytes.load();
    return total ? static_cast<int>(std::min<std::uint64_t>(1000, placed * 1000 / total)) : 0;
  }
};
std::unique_ptr<Download> download;
bool background_installs = false;  // set while Big Picture's screens run

struct FinishedDownload {
  std::uint32_t app = 0;
  std::string name, detail;
  bool ok = false;
};
std::vector<FinishedDownload> finished_downloads;

struct QueuedInstallOptions {
  std::string storage_id, language;
  bool unmeasured_ok = false;
};

// Game installs queued from Big Picture. Choices are collected before an entry is queued, then the install runs
// automatically when the active download ends.
std::vector<std::uint32_t> queued_installs;
std::map<std::uint32_t, QueuedInstallOptions> queued_install_options;
bool queued_install_auto_start = false;
bool DownloadingApp(std::uint32_t app);

bool IsInstallQueued(std::uint32_t app) {
  return std::find(queued_installs.begin(), queued_installs.end(), app) != queued_installs.end();
}
bool SaveQueuedInstalls() {
  std::string text;
  for (const auto app : queued_installs) text += std::to_string(app) + "\n";
  const bool ids_saved = WriteText(kQueuedInstallsFile, text, 0600);
  text.clear();
  for (const auto app : queued_installs) {
    const auto found = queued_install_options.find(app);
    if (found == queued_install_options.end()) continue;
    const auto& options = found->second;
    text += std::to_string(app) + "\t" + options.storage_id + "\t" + options.language + "\t" +
            (options.unmeasured_ok ? "1" : "0") + "\n";
  }
  const bool options_saved = WriteText(kQueuedInstallOptionsFile, text, 0600);
  if (!ids_saved || !options_saved)
    note("PWSTEAM install_queue saved=%d options_saved=%d errno=%d", ids_saved, options_saved, errno);
  return ids_saved && options_saved;
}
void LoadQueuedInstalls() {
  queued_installs.clear();
  queued_install_options.clear();
  std::string text;
  int error = 0;
  if (!ReadAll(kQueuedInstallsFile, &text, &error)) return;
  for (std::size_t at = 0; at < text.size();) {
    const auto end = text.find('\n', at);
    const auto line = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
    char* tail = nullptr;
    const unsigned long app = strtoul(line.c_str(), &tail, 10);
    if (!line.empty() && tail && *tail == '\0' && app > 0 && app <= UINT32_MAX &&
        std::find(queued_installs.begin(), queued_installs.end(), static_cast<std::uint32_t>(app)) == queued_installs.end())
      queued_installs.push_back(static_cast<std::uint32_t>(app));
    if (end == std::string::npos) break;
    at = end + 1;
  }
  if (!ReadAll(kQueuedInstallOptionsFile, &text, &error)) return;
  for (std::size_t at = 0; at < text.size();) {
    const auto end = text.find('\n', at);
    const auto line = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
    std::vector<std::string> fields;
    for (std::size_t start = 0; start <= line.size();) {
      const auto tab = line.find('\t', start);
      fields.push_back(line.substr(start, tab == std::string::npos ? std::string::npos : tab - start));
      if (tab == std::string::npos) break;
      start = tab + 1;
    }
    char* tail = nullptr;
    const unsigned long app = fields.empty() ? 0 : strtoul(fields[0].c_str(), &tail, 10);
    if (fields.size() == 4 && tail && *tail == '\0' && app > 0 && app <= UINT32_MAX &&
        std::find(queued_installs.begin(), queued_installs.end(), static_cast<std::uint32_t>(app)) != queued_installs.end()) {
      queued_install_options[static_cast<std::uint32_t>(app)] =
          {fields[1], fields[2], fields[3] == "1"};
    }
    if (end == std::string::npos) break;
    at = end + 1;
  }
}
bool QueueInstall(std::uint32_t app, const QueuedInstallOptions& options) {
  if (!app || IsInstallQueued(app) || DownloadingApp(app) || queued_installs.size() >= 100) return false;
  queued_installs.push_back(app);
  queued_install_options[app] = options;
  if (!SaveQueuedInstalls()) {
    queued_installs.pop_back();
    queued_install_options.erase(app);
    SaveQueuedInstalls();
    return false;
  }
  note("PWSTEAM install_queue added app=%u count=%zu", app, queued_installs.size());
  return true;
}
bool RemoveQueuedInstall(std::uint32_t app) {
  const auto old_size = queued_installs.size();
  queued_installs.erase(std::remove(queued_installs.begin(), queued_installs.end(), app), queued_installs.end());
  if (old_size == queued_installs.size()) return false;
  queued_install_options.erase(app);
  SaveQueuedInstalls();
  note("PWSTEAM install_queue removed app=%u count=%zu", app, queued_installs.size());
  return true;
}

// The Steam client's download, asked for while a game was downloading: it starts when that one ends
// (CollectDownload), with this client context
Context* steam_client_queued = nullptr;

bool DownloadRunning() { return download && !download->done.load(); }
bool DownloadingApp(std::uint32_t app) { return download && download->app == app && !download->done.load(); }

void StartDownload(Context& context, const playden::StoredSession& session, const Game& game,
                   orbisdesk::InstallPlan plan, const std::string& root, const orbisdesk::GameStorage& storage,
                   bool unmeasured_ok, bool again, bool emulator);

// ---- the Valve Steam host, which stays between Online games (docs/STEAM_ONLINE.md) ----
// Signed in once, it takes the next game (steam-host.next) instead of signing in again. One game at a time: in_use
// from its start until that game has ended. It stops after kHostIdleStopS without an Online game (HostWatchdog), at
// sign-out, from Settings, and with the title. The state outlives a client run: a client opened for a shortcut and
// closed after its game leaves the host for the next one.
constexpr int kHostIdleStopS = 15 * 60;
constexpr int kHostAliveWaitMs = 2'500;  // its alive file gets a new tick every second (HostAlive)
constexpr int kHostNextGameMs = 20'000;  // the next game's answer: its 10 s ownership wait and some
struct SteamHostState {
  bool active = false;   // started and signed in, not stopped since
  bool in_use = false;   // a game started through it has not ended yet
  std::uint64_t steam_id = 0;  // the account it signed in (never reused for another)
  std::chrono::steady_clock::time_point idle_since{};
};
std::mutex steam_host_lock;  // held while the host starts, takes a game or stops; HostWatchdog only tries it
SteamHostState steam_host;

// ---- an Online game started from its shortcut, tile or steam://run (docs/STEAM_ONLINE.md) ----
// C:\orbis\steam-open.exe starts those (the launch plan, RefreshLaunchPlan). For a game in Valve Steam (Online) mode
// it hands the start to this client, which holds the signed-in session: "<steam-online> <app> <token>" through
// native/hw_pad.c (pw_hw_steam_online, steam_client.cpp), with a steam://run's arguments in kOnlineRequest. The
// client starts the game as Play does (ServeOnlineRequest: the Valve client, the host, the splash, then the game
// through the title's launch requests) and says why on its own screen when it can't. A desktop shortcut's steam-open
// ends at once: it is a guest, and the next steam-open the client starts (--register, --prepare-steam-host) would end
// it anyway (one guest per program, 05.61 run-0194). A tile's steam-open is the title's main program: it answers the
// launch requests and waits for kOnlineReply, "<token> ended" or "<token> failed". No account data in any of them.
constexpr char kOnlineReply[] = DATA_DIR "/online-reply.txt";
constexpr char kOnlineRequest[] = DATA_DIR "/online-request.txt";
std::atomic<unsigned> online_inflight{0};  // taken, not answered yet: the client's end answers it
struct OnlineRequest {
  std::uint32_t app = 0;
  unsigned token = 0;
};
std::mutex online_lock;
OnlineRequest online_pending;               // asked, not taken yet (TakeOnlineRequest)
std::atomic<unsigned> online_ended{0};      // "<steam-online-end>" from an older steam-open: no longer needed
std::atomic<bool> online_opened_client{false};  // the client was opened for a request: it closes after the game

// ---- Steam Cloud games started from a shortcut, tile or steam://run ----
// A game whose Steam metadata declares Cloud saves goes through this client from anywhere, as an Online game does
// (launch plan "state=client", ServeOnlineRequest): the Cloud check before it starts and the sync after it ends.
// The apps are kept in kCloudApps, so a plan written before the library is read (RefreshLaunchPlan) still knows.
constexpr char kCloudApps[] = DATA_DIR "/cloud-apps.txt";
std::set<std::uint32_t> cloud_apps;
bool cloud_apps_loaded = false;

bool CloudRouted(std::uint32_t app) {
  if (!cloud_apps_loaded) {
    cloud_apps_loaded = true;
    std::string text;
    int error = 0;
    if (ReadAll(kCloudApps, &text, &error))
      for (std::size_t at = 0; at < text.size();) {
        auto end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        const unsigned long value = strtoul(text.substr(at, end - at).c_str(), nullptr, 10);
        if (value && value < 0x80000000ul) cloud_apps.insert(static_cast<std::uint32_t>(value));
        at = end + 1;
      }
  }
  return cloud_apps.count(app) != 0;
}

// the library's Cloud games, saved when they changed
void RememberCloudApps(const std::set<std::uint32_t>& apps) {
  CloudRouted(0);  // loads the saved set first
  if (apps == cloud_apps) return;
  cloud_apps = apps;
  std::string text;
  for (const auto app : apps) text += std::to_string(app) + "\n";
  const bool saved = WriteText(kCloudApps, text, 0644);
  note("PWSTEAM cloud apps=%zu saved=%d", apps.size(), saved);
}

void OnlineReply(unsigned token, const std::string& what) {
  const std::string text = std::to_string(token) + " " + what + "\n", temp = std::string(kOnlineReply) + ".tmp";
  const bool written = WriteText(temp, text, 0644) && rename(temp.c_str(), kOnlineReply) == 0;
  unsigned expected = token;
  online_inflight.compare_exchange_strong(expected, 0);
  note("PWSTEAM online reply=%s written=%d", what.substr(0, what.find(' ')).c_str(), written);
}

bool TakeOnlineRequest(OnlineRequest* request) {
  std::lock_guard<std::mutex> hold(online_lock);
  if (!online_pending.token) return false;
  *request = online_pending;
  online_pending = {};
  online_inflight = request->token;
  return true;
}

// the steam://run arguments steam-open wrote for this token ("" for a shortcut or tile); the file goes either way
std::string TakeOnlineArguments(unsigned token) {
  std::string text;
  int error = 0;
  const bool read = ReadAll(kOnlineRequest, &text, &error);
  unlink(kOnlineRequest);
  if (!read) return "";
  unsigned long written_token = 0;
  if (sscanf(text.c_str(), "token=%lu", &written_token) != 1 || written_token != token) return "";
  const auto at = text.find("\nargs=");
  if (at == std::string::npos) return "";
  std::string args = text.substr(at + 6);
  while (!args.empty() && (args.back() == '\n' || args.back() == '\r')) args.pop_back();
  return args.find('\n') == std::string::npos ? args : "";
}

// a request nobody will take any more (the client closes, or can't sign in): its answer with why
void FailOnlineRequest(const std::string& why) {
  OnlineRequest request;
  if (TakeOnlineRequest(&request)) {
    note("PWSTEAM online request app=%u dropped=1", request.app);
    OnlineReply(request.token, "failed " + why);
  }
}
