// SPDX-License-Identifier: GPL-3.0-or-later
// Installing a GOG game (gog_install.h).
#include "gog_install.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <limits>
#include <thread>
#include <utility>

#include "gog/dependencies.h"
#include "gog/info_file.h"
#include "gog/install_script.h"
#include "gog/installer.h"
#include "gog/languages.h"
#include "gog/session.h"
#include "platform/secret.h"

namespace orbisdesk::gog {
namespace {

namespace pg = playden::gog;
using Error = InstallOutcome::Error;

constexpr char kRecordHeader[] = "odgog-install 1";
constexpr char kSeedFile[] = "registry.seed";  // native/steam/steam_install.cpp's, read by steam-open

std::string Clean(std::string value) {
  for (auto& c : value)
    if (c == '\n' || c == '\r') c = ' ';
  return value;
}

bool ParseUnsigned(const std::string& text, std::uint64_t* out) {
  if (text.empty() || text.size() > 20) return false;
  std::uint64_t value = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') return false;
    const std::uint64_t digit = static_cast<std::uint64_t>(c - '0');
    if (value > (std::numeric_limits<std::uint64_t>::max() - digit) / 10) return false;
    value = value * 10 + digit;
  }
  *out = value;
  return true;
}

Error MapError(pg::GogInstaller::Outcome::Error error) {
  using E = pg::GogInstaller::Outcome::Error;
  switch (error) {
    case E::kNone: return Error::kNone;
    case E::kCanceled: return Error::kCanceled;
    case E::kSignedOut: return Error::kSignedOut;
    case E::kNetwork: return Error::kNetwork;
    case E::kCorrupt: return Error::kCorrupt;
    case E::kNoSpace: return Error::kNoSpace;
    case E::kStorage: return Error::kStorage;
    case E::kProtocol: return Error::kProtocol;
    case E::kNoBuild: return Error::kNoBuild;
    case E::kNotOwned: return Error::kNotOwned;
  }
  return Error::kProtocol;
}

// mkdir -p for an absolute path
bool MakeDirs(const std::string& path) {
  for (std::size_t at = 1; at <= path.size(); ++at) {
    if (at != path.size() && path[at] != '/') continue;
    const std::string part = path.substr(0, at);
    if (mkdir(part.c_str(), 0755) != 0 && errno != EEXIST) return false;
  }
  return true;
}

bool IsFolder(const std::string& path) {
  struct stat st;
  return lstat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool WriteFileSynced(const std::string& path, const std::string& text) {
  const std::string temp = path + ".new";
  const int fd = open(temp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
  if (fd < 0) return false;
  std::size_t written = 0;
  while (written < text.size()) {
    const ssize_t n = write(fd, text.data() + written, text.size() - written);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) {
      close(fd);
      unlink(temp.c_str());
      return false;
    }
    written += static_cast<std::size_t>(n);
  }
  const bool synced = fsync(fd) == 0;
  close(fd);
  if (!synced || rename(temp.c_str(), path.c_str()) != 0) {
    unlink(temp.c_str());
    return false;
  }
  return true;
}

std::string Slashes(std::string path) {
  for (auto& c : path)
    if (c == '\\') c = '/';
  while (!path.empty() && path.back() == '/') path.pop_back();
  return path;
}

std::string SeedQuoted(const std::string& text) {
  std::string out;
  for (const char c : text) {
    if (c == '\\' || c == '"') out += '\\';
    out += c == '\n' ? ' ' : c;
  }
  return out;
}

// The scripts' registry values as a registry seed (docs/STEAM_REGISTRY_SEEDS.md). GOG's installer is a 32-bit program,
// so a HKEY_LOCAL_MACHINE value goes to the 32-bit view (HKLM32) as Steam's do, and to the 64-bit one too, for a 64-bit
// game. Empty when there is nothing to write.
std::string RegistrySeed(const std::vector<pg::RegistrySetting>& settings, std::size_t* values) {
  *values = 0;
  std::string seed;
  for (const auto& setting : settings) {
    if (setting.key.find_first_of("[]\"\r\n") != std::string::npos) continue;
    const std::string name = setting.default_value || setting.name.empty() ? "@" : "\"" + SeedQuoted(setting.name) + "\"";
    if (name == "@") continue;  // the seed format names every value
    std::string line = name + "=";
    if (setting.type == pg::RegistrySetting::Type::kDword) line += "dword:" + setting.data;
    else line += "string:\"" + SeedQuoted(setting.data) + "\"";
    const std::vector<const char*> hives =
        setting.machine ? std::vector<const char*>{"HKLM32", "HKLM"} : std::vector<const char*>{"HKCU"};
    for (const char* hive : hives) seed += "\n[" + std::string(hive) + "\\" + setting.key + "]\n" + line + "\n";
    ++*values;
  }
  if (seed.empty()) return {};
  return "; Written by OrbisDesk from the game's GOG install scripts (setRegistry), as GOG Galaxy does at install.\n" +
         seed;
}

// .playden-download holds only the installer's journal files: each goes, then the folder.
bool RemoveDownloadFolder(const std::string& root) {
  const std::string folder = root + "/" + pg::kDownloadDirName;
  DIR* dir = opendir(folder.c_str());
  if (!dir) return errno == ENOENT;
  std::vector<std::string> names;
  while (const dirent* entry = readdir(dir)) {
    const std::string name = entry->d_name;
    if (name != "." && name != "..") names.push_back(name);
  }
  closedir(dir);
  for (const auto& name : names)
    if (unlink((folder + "/" + name).c_str()) != 0 && errno != ENOENT) return false;
  return rmdir(folder.c_str()) == 0 || errno == ENOENT;
}

}  // namespace

std::string GogGamesDir(const std::string& usb_mount) {
  if (usb_mount.empty()) return kInternalGogGames;
  return usb_mount + "/" + kExternalGogGames;
}

std::string GogGameRoot(const std::string& usb_mount, std::uint64_t product_id) {
  return GogGamesDir(usb_mount) + "/" + std::to_string(product_id);
}

std::string EncodeInstallRecord(const InstallRecord& r) {
  std::string out = std::string(kRecordHeader) + "\n";
  const auto line = [&](const char* key, const std::string& value) { out += std::string(key) + "=" + Clean(value) + "\n"; };
  line("product_id", std::to_string(r.product_id));
  line("title", r.title);
  line("generation", std::to_string(r.generation));
  line("build_id", r.build_id);
  line("meta_id", r.meta_id);
  line("language", r.language);
  line("launch_exe", r.launch_exe);
  line("launch_working_dir", r.launch_working_dir);
  line("launch_arguments", r.launch_arguments);
  line("install_bytes", std::to_string(r.install_bytes));
  line("files", std::to_string(r.files));
  line("installed_at", std::to_string(r.installed_at));
  line("registry_values", std::to_string(r.registry_values));
  for (const auto product : r.products) line("product", std::to_string(product));
  // redist=<id>\t<program>\t<arguments>
  for (const auto& redist : r.redist) line("redist", redist.id + "\t" + redist.program + "\t" + redist.arguments);
  return out;
}

std::optional<InstallRecord> DecodeInstallRecord(const std::string& text) {
  const auto first = text.find('\n');
  if (first == std::string::npos || text.compare(0, first, kRecordHeader) != 0) return std::nullopt;
  InstallRecord r;
  std::size_t at = first + 1;
  while (at < text.size()) {
    auto end = text.find('\n', at);
    if (end == std::string::npos) end = text.size();
    const std::string line = text.substr(at, end - at);
    at = end + 1;
    const auto eq = line.find('=');
    if (eq == std::string::npos) continue;
    const std::string key = line.substr(0, eq), value = line.substr(eq + 1);
    std::uint64_t number = 0;
    if (key == "product_id" && ParseUnsigned(value, &number)) r.product_id = number;
    else if (key == "title") r.title = value;
    else if (key == "generation" && ParseUnsigned(value, &number) && (number == 1 || number == 2))
      r.generation = static_cast<int>(number);
    else if (key == "build_id") r.build_id = value;
    else if (key == "meta_id") r.meta_id = value;
    else if (key == "language") r.language = value;
    else if (key == "launch_exe") r.launch_exe = value;
    else if (key == "launch_working_dir") r.launch_working_dir = value;
    else if (key == "launch_arguments") r.launch_arguments = value;
    else if (key == "install_bytes" && ParseUnsigned(value, &number)) r.install_bytes = number;
    else if (key == "files" && ParseUnsigned(value, &number)) r.files = static_cast<std::size_t>(number);
    else if (key == "installed_at" && ParseUnsigned(value, &number)) r.installed_at = static_cast<std::int64_t>(number);
    else if (key == "registry_values" && ParseUnsigned(value, &number)) r.registry_values = static_cast<std::size_t>(number);
    else if (key == "product" && ParseUnsigned(value, &number)) r.products.push_back(number);
    else if (key == "redist") {
      const auto tab = value.find('\t');
      const auto tab2 = tab == std::string::npos ? tab : value.find('\t', tab + 1);
      if (tab2 != std::string::npos)
        r.redist.push_back({value.substr(0, tab), value.substr(tab + 1, tab2 - tab - 1), value.substr(tab2 + 1)});
    }
  }
  if (r.product_id == 0) return std::nullopt;
  return r;
}

std::optional<InstallRecord> ReadInstallRecord(const std::string& root) {
  FILE* file = fopen((root + "/" + kInstallRecordName).c_str(), "rb");
  if (!file) return std::nullopt;
  std::string text;
  char buffer[4096];
  std::size_t got;
  while ((got = fread(buffer, 1, sizeof(buffer), file)) > 0 && text.size() < 65536) text.append(buffer, got);
  fclose(file);
  return DecodeInstallRecord(text);
}

bool WriteInstallRecord(const std::string& root, const InstallRecord& record) {
  return WriteFileSynced(root + "/" + kInstallRecordName, EncodeInstallRecord(record));
}

bool IsPartialInstall(const std::string& root) {
  struct stat st;
  return IsFolder(root + "/" + pg::kDownloadDirName) &&
         lstat((root + "/" + kInstallRecordName).c_str(), &st) != 0;
}

const char* InstallErrorName(Error error) {
  switch (error) {
    case Error::kNone: return "none";
    case Error::kCanceled: return "canceled";
    case Error::kSignedOut: return "signed_out";
    case Error::kNetwork: return "network";
    case Error::kCorrupt: return "corrupt";
    case Error::kNoSpace: return "no_space";
    case Error::kStorage: return "storage";
    case Error::kProtocol: return "protocol";
    case Error::kNoBuild: return "no_build";
    case Error::kNotOwned: return "not_owned";
  }
  return "unknown";
}

std::string InstallErrorText(Error error) {
  switch (error) {
    case Error::kNone: return "";
    case Error::kCanceled: return "The install was stopped. What was downloaded is kept for the next try.";
    case Error::kSignedOut: return "You're signed out of GOG. Sign in under Settings, then install again.";
    case Error::kNetwork: return "GOG can't be reached. What was downloaded is kept: install again to go on.";
    case Error::kCorrupt: return "A game file was still damaged after it was downloaded again. Install again to download it once more.";
    case Error::kNoSpace: return "There isn't enough free space on this drive. Choose another drive or free some space.";
    case Error::kStorage: return "The game's files couldn't be written to this drive.";
    case Error::kProtocol: return "GOG answered in a way OrbisDesk doesn't understand yet.";
    case Error::kNoBuild: return "GOG has no Windows version of this game to download.";
    case Error::kNotOwned: return "This GOG account doesn't own this game.";
  }
  return "";
}

InstallOutcome RunInstall(Account& account, const InstallJob& job, const InstallHooks& hooks,
                          const std::atomic<bool>& cancel, const InstallProgressFn& progress) {
  InstallOutcome result;
  const auto log = [&](const std::string& line) {
    if (hooks.log) hooks.log("PWGOG " + line);
  };
  const std::string game = "install product=" + std::to_string(job.product_id);
  if (!MakeDirs(job.root)) {
    log(game + " step=folder result=failed errno=" + std::to_string(errno));
    result.error = Error::kStorage;
    return result;
  }
  pg::GogInstaller::Hooks installer_hooks;
  installer_hooks.make_transport = hooks.make_transport;
  installer_hooks.token = [&account](const std::atomic<bool>& stop) {
    WorkToken work = account.Token(stop);
    pg::AccessToken token;
    switch (work.status) {
      case WorkToken::Status::kOk: token.status = pg::AccessToken::Status::kOk; break;
      case WorkToken::Status::kNetwork: token.status = pg::AccessToken::Status::kNetwork; break;
      case WorkToken::Status::kCanceled: token.status = pg::AccessToken::Status::kCanceled; break;
      case WorkToken::Status::kSignedOut: token.status = pg::AccessToken::Status::kSignedOut; break;
    }
    token.token = work.token;
    token.generation = work.generation;
    return token;
  };
  installer_hooks.invalidate = [&account](std::uint64_t generation, std::string_view) {
    account.InvalidateToken(generation);
  };
  installer_hooks.free_bytes = hooks.free_bytes ? hooks.free_bytes : [](const std::string& path) -> std::uint64_t {
    struct statvfs info {};
    if (statvfs(path.c_str(), &info) != 0) return std::numeric_limits<std::uint64_t>::max();
    return static_cast<std::uint64_t>(info.f_bavail) * info.f_frsize;
  };
  installer_hooks.pause = [](std::uint32_t ms, const std::atomic<bool>& stop) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (!stop.load() && std::chrono::steady_clock::now() < until)
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
  };
  installer_hooks.now_seconds = hooks.unix_seconds ? hooks.unix_seconds
                                                   : [] { return static_cast<std::int64_t>(time(nullptr)); };
  installer_hooks.log = [&](const std::string& line) { log(line); };
  installer_hooks.parallel = hooks.parallel;
  pg::GogInstaller installer(installer_hooks);
  pg::GogInstaller::Target target;
  target.product = job.product_id;
  target.root = job.root;
  target.language = job.language.empty() ? "english" : job.language;
  const auto outcome = installer.Run(target, cancel, [&](const pg::GogInstaller::Progress& p) {
    if (progress) progress(p.done, p.total);
  });
  result.error = MapError(outcome.error);
  log(game + " step=download result=" + InstallErrorName(result.error) + " generation=" +
      std::to_string(outcome.generation) + " files=" + std::to_string(outcome.files) + " bytes=" +
      std::to_string(outcome.install_bytes) + " products=" + std::to_string(outcome.products.size()) +
      " corrupt_retries=" + std::to_string(outcome.stats.corrupt_retries) + " stalls=" +
      std::to_string(outcome.stats.stalls) + " redone=" + std::to_string(outcome.stats.redone_files));
  if (result.error != Error::kNone) return result;

  InstallRecord& record = result.record;
  record.product_id = job.product_id;
  record.title = job.title;
  record.generation = outcome.generation == 1 ? 1 : 2;
  record.build_id = outcome.build_id;
  record.meta_id = outcome.meta_id;
  record.language = outcome.language;
  record.install_bytes = outcome.install_bytes;
  record.files = outcome.files;
  record.products = outcome.products;
  record.installed_at = hooks.unix_seconds ? hooks.unix_seconds() : static_cast<std::int64_t>(time(nullptr));

  // 1. the base game's primary play task
  const auto info_path = pg::FindInfoFile(job.root, job.product_id);
  const auto info = info_path ? pg::ReadInfo(*info_path) : std::nullopt;
  const auto launches = info ? pg::LaunchesFromInfo(*info) : std::vector<playden::stores::LaunchOption>{};
  if (!launches.empty()) {
    record.launch_exe = Slashes(launches.front().executable);
    record.launch_working_dir = Slashes(launches.front().working_directory);
    record.launch_arguments = launches.front().arguments;
  }
  log(game + " step=info result=" + (info ? "ok" : info_path ? "unreadable" : "missing") + " launches=" +
      std::to_string(launches.size()));

  // 2. each product's script, with its copies; 3. their registry values
  std::vector<pg::RegistrySetting> registry;
  for (const auto product : outcome.products) {
    const auto path = pg::FindScriptFile(job.root, product);
    if (!path) continue;
    ++result.scripts;
    const auto script = pg::ReadScript(*path);
    if (!script) {
      ++result.script_failures;
      log(game + " step=script product=" + std::to_string(product) + " result=unreadable");
      continue;
    }
    pg::ScriptContext context;
    context.game_root = job.root;
    context.support_root = job.root + "/" + pg::kGogDirName + "/support/" + std::to_string(product);
    context.product = std::to_string(product);
    context.gog_language = outcome.language;
    context.windows_app = job.windows_root;
    std::size_t left_out = 0, registry_skipped = 0;
    const auto steps = pg::PlanScript(*script, context, /*skip_copies=*/false, &left_out);
    const auto run = pg::RunScript(steps);
    if (run.failed) ++result.script_failures;
    const auto values = pg::PlanRegistry(*script, context, &registry_skipped);
    registry.insert(registry.end(), values.begin(), values.end());
    log(game + " step=script product=" + std::to_string(product) + " result=" + (run.failed ? "failed" : "ok") +
        " steps=" + std::to_string(steps.size()) + " changed=" + std::to_string(run.changed) + " skipped=" +
        std::to_string(left_out + run.skipped) + " failed=" + std::to_string(run.failed) + " registry=" +
        std::to_string(values.size()) + " registry_skipped=" + std::to_string(registry_skipped));
  }
  const std::string seed = RegistrySeed(registry, &record.registry_values);
  const std::string seed_path = job.root + "/" + kSeedFile;
  if (!seed.empty() && !WriteFileSynced(seed_path, seed)) {
    log(game + " step=registry result=failed errno=" + std::to_string(errno));
    record.registry_values = 0;
  }

  // the redistributables the build names, for the page (Play runs none yet)
  const auto redist = pg::ReadRedistList(job.root);
  for (const auto& entry : redist.entries)
    if (entry.package) record.redist.push_back({entry.id, entry.program, entry.arguments});

  // 4. the record, last
  result.record_saved = WriteInstallRecord(job.root, record);
  const bool removed = result.record_saved && RemoveDownloadFolder(job.root);
  log(game + " step=record result=" + (result.record_saved ? "ok" : "failed") + " journal_removed=" +
      (removed ? "1" : "0") + " registry_values=" + std::to_string(record.registry_values) + " redist=" +
      std::to_string(record.redist.size()));
  if (!result.record_saved) result.error = Error::kStorage;
  return result;
}

InstallRecord WithInfoLaunch(const std::string& root, InstallRecord record) {
  if (!record.product_id) return record;
  const auto info_path = pg::FindInfoFile(root, record.product_id);
  const auto info = info_path ? pg::ReadInfo(*info_path) : std::nullopt;
  const auto launches = info ? pg::LaunchesFromInfo(*info) : std::vector<playden::stores::LaunchOption>{};
  if (launches.empty()) return record;
  record.launch_exe = Slashes(launches.front().executable);
  record.launch_working_dir = Slashes(launches.front().working_directory);
  record.launch_arguments = launches.front().arguments;
  return record;
}

}  // namespace orbisdesk::gog
