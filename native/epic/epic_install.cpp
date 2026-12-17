// SPDX-License-Identifier: GPL-3.0-or-later
#include "epic_install.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <limits>
#include <mutex>
#include <utility>

#include "epic/client_config.h"
#include "epic/installer.h"
#include "epic/plan_file.h"
#include "platform/secret.h"

namespace orbisdesk::epic {
namespace {

namespace pe = playden::epic;
using Error = InstallOutcome::Error;

constexpr char kRecordHeader[] = "odepic-install 1";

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

Error MapError(pe::EpicInstaller::Outcome::Error error) {
  using E = pe::EpicInstaller::Outcome::Error;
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
    case E::kPartnerLauncher: return Error::kPartnerLauncher;
    case E::kChunkUnavailable: return Error::kChunkUnavailable;
    case E::kDlcUnavailable: return Error::kDlcUnavailable;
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

// A Playden work folder (.playden-epic, .playden-download) and what it holds. readdir's type decides (the SDK's
// struct stat is not the kernel's): a folder is entered, anything else, links included, is unlinked.
void RemoveTree(const std::string& path) {
  if (DIR* dir = opendir(path.c_str())) {
    while (const dirent* entry = readdir(dir)) {
      const std::string name = entry->d_name;
      if (name == "." || name == "..") continue;
      const std::string child = path + "/" + name;
      if (entry->d_type == DT_DIR) RemoveTree(child);
      else unlink(child.c_str());
    }
    closedir(dir);
  }
  rmdir(path.c_str());
}

// The game folder holds nothing but Playden's work folders: no file of the game to go on from
bool OnlyWorkFolders(const std::string& root) {
  DIR* dir = opendir(root.c_str());
  if (!dir) return false;
  bool only = true;
  while (const dirent* entry = readdir(dir)) {
    const std::string name = entry->d_name;
    if (name == "." || name == ".." || name == pe::kEpicDirName || name == pe::kDownloadDirName) continue;
    only = false;
    break;
  }
  closedir(dir);
  return only;
}

}  // namespace

std::string EpicGamesDir(const std::string& usb_mount) {
  if (usb_mount.empty()) return kInternalEpicGames;
  return usb_mount + "/" + kExternalEpicGames;
}

std::string EpicGameRoot(const std::string& usb_mount, const std::string& catalog_item_id) {
  return EpicGamesDir(usb_mount) + "/" + catalog_item_id;
}

std::string EncodeInstallRecord(const InstallRecord& r) {
  std::string out = std::string(kRecordHeader) + "\n";
  const auto line = [&](const char* key, const std::string& value) { out += std::string(key) + "=" + Clean(value) + "\n"; };
  line("catalog_item_id", r.catalog_item_id);
  line("namespace_id", r.namespace_id);
  line("app_name", r.app_name);
  line("title", r.title);
  line("build_version", r.build_version);
  line("manifest_sha1", r.manifest_sha1);
  if (!r.deployment_id.empty()) line("deployment_id", r.deployment_id);
  line("launch_exe", r.launch_exe);
  line("launch_working_dir", r.launch_working_dir);
  line("launch_arguments", r.launch_arguments);
  line("prereq_name", r.prereq_name);
  line("prereq_path", r.prereq_path);
  line("prereq_args", r.prereq_args);
  line("install_bytes", std::to_string(r.install_bytes));
  line("files", std::to_string(r.files));
  line("can_run_offline", r.can_run_offline ? "1" : "0");
  line("ownership_token", r.ownership_token ? "1" : "0");
  line("installed_at", std::to_string(r.installed_at));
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
    if (key == "catalog_item_id") r.catalog_item_id = value;
    else if (key == "namespace_id") r.namespace_id = value;
    else if (key == "app_name") r.app_name = value;
    else if (key == "title") r.title = value;
    else if (key == "build_version") r.build_version = value;
    else if (key == "manifest_sha1") r.manifest_sha1 = value;
    else if (key == "deployment_id") r.deployment_id = value;
    else if (key == "launch_exe") r.launch_exe = value;
    else if (key == "launch_working_dir") r.launch_working_dir = value;
    else if (key == "launch_arguments") r.launch_arguments = value;
    else if (key == "prereq_name") r.prereq_name = value;
    else if (key == "prereq_path") r.prereq_path = value;
    else if (key == "prereq_args") r.prereq_args = value;
    else if (key == "install_bytes" && ParseUnsigned(value, &number)) r.install_bytes = number;
    else if (key == "files" && ParseUnsigned(value, &number)) r.files = static_cast<std::size_t>(number);
    else if (key == "can_run_offline") r.can_run_offline = value == "1";
    else if (key == "ownership_token") r.ownership_token = value == "1";
    else if (key == "installed_at" && ParseUnsigned(value, &number)) r.installed_at = static_cast<std::int64_t>(number);
  }
  if (r.catalog_item_id.size() != 32) return std::nullopt;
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
  const std::string path = root + "/" + kInstallRecordName, temp = path + ".new";
  const std::string text = EncodeInstallRecord(record);
  const int fd = open(temp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0) return false;
  std::size_t written = 0;
  while (written < text.size()) {
    const ssize_t n = write(fd, text.data() + written, text.size() - written);
    if (n <= 0) {
      close(fd);
      unlink(temp.c_str());
      return false;
    }
    written += static_cast<std::size_t>(n);
  }
  fsync(fd);
  close(fd);
  if (rename(temp.c_str(), path.c_str()) != 0) {
    unlink(temp.c_str());
    return false;
  }
  return true;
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
    case Error::kPartnerLauncher: return "partner_launcher";
    case Error::kChunkUnavailable: return "chunk_unavailable";
    case Error::kDlcUnavailable: return "dlc_unavailable";
  }
  return "unknown";
}

std::string InstallErrorText(Error error) {
  switch (error) {
    case Error::kNone: return "";
    case Error::kCanceled: return "The install was stopped. What was downloaded is kept for the next try.";
    case Error::kSignedOut: return "You're signed out of Epic Games. Sign in under Settings, then install again.";
    case Error::kNetwork: return "Epic can't be reached. What was downloaded is kept: install again to go on.";
    case Error::kCorrupt: return "A game file was still damaged after it was downloaded again. Install again to download it once more.";
    case Error::kNoSpace: return "There isn't enough free space on this drive. Choose another drive or free some space.";
    case Error::kStorage: return "The game's files couldn't be written to this drive.";
    case Error::kProtocol: return "Epic answered in a way OrbisDesk doesn't understand yet.";
    case Error::kNoBuild: return "Epic has no Windows version of this game to download.";
    case Error::kNotOwned: return "This Epic account doesn't own this game.";
    case Error::kPartnerLauncher:
      return "This game is installed through another publisher's launcher (EA, Ubisoft), which OrbisDesk can't run.";
    case Error::kChunkUnavailable: return "Part of the game is missing from Epic's servers. Try again later.";
    case Error::kDlcUnavailable: return "A DLC of this game has no download for this account.";
  }
  return "";
}

InstallOutcome RunInstall(Account& account, const InstallJob& job, const InstallHooks& hooks,
                          const std::atomic<bool>& cancel, const InstallProgressFn& progress) {
  const auto log = [&](const std::string& line) {
    if (hooks.log) hooks.log("PWEPIC " + line);
  };
  InstallOutcome result;
  if (!MakeDirs(job.root)) {
    log("install mkdir failed errno=" + std::to_string(errno));
    result.error = Error::kStorage;
    return result;
  }

  // the installer asks for tokens from its planner and its workers; the account id comes with each token
  std::mutex account_mutex;
  std::string account_id;
  pe::EpicInstaller::Hooks installer_hooks;
  installer_hooks.make_transport = hooks.make_transport;
  installer_hooks.config = [] { return pe::ClientConfig::Default(); };
  installer_hooks.token = [&](const std::atomic<bool>& stop) {
    WorkToken work = account.Token(stop);
    pe::AccessToken token;
    switch (work.status) {
      case WorkToken::Status::kOk: token.status = pe::AccessToken::Status::kOk; break;
      case WorkToken::Status::kNetwork: token.status = pe::AccessToken::Status::kNetwork; break;
      case WorkToken::Status::kCanceled: token.status = pe::AccessToken::Status::kCanceled; break;
      case WorkToken::Status::kSignedOut: token.status = pe::AccessToken::Status::kSignedOut; break;
    }
    token.token = work.token;
    token.generation = work.generation;
    if (!work.account_id.empty()) {
      std::lock_guard<std::mutex> lock(account_mutex);
      account_id = work.account_id;
    }
    return token;
  };
  installer_hooks.account_id = [&] {
    std::lock_guard<std::mutex> lock(account_mutex);
    return account_id;
  };
  installer_hooks.invalidate = [&](std::uint64_t generation, std::string_view) { account.InvalidateToken(generation); };
  installer_hooks.free_bytes = hooks.free_bytes;
  installer_hooks.log = [&](const std::string& line) { log(line); };
  installer_hooks.heap_bytes = [] { return std::optional<std::size_t>(); };
  installer_hooks.parallel = hooks.parallel;

  pe::EpicInstaller::Target target;
  target.catalog_item_id = job.catalog_item_id;
  target.root = job.root;
  target.language = job.language;

  log("install start parallel=" + std::to_string(hooks.parallel) + " language=" +
      (job.language.empty() ? std::string("all") : job.language));
  pe::EpicInstaller installer(std::move(installer_hooks));
  const auto outcome = installer.Run(target, cancel, [&](const pe::EpicInstaller::Progress& now) {
    if (progress) progress(now.done, now.total);
  });
  result.error = MapError(outcome.error);
  result.download_bytes = outcome.download_bytes;
  log(std::string("install end result=") + InstallErrorName(result.error) + " files=" +
      std::to_string(outcome.files) + " install_bytes=" + std::to_string(outcome.install_bytes) +
      " download_bytes=" + std::to_string(outcome.download_bytes) + " dlc=" + std::to_string(outcome.dlc.size()) +
      " corrupt_retries=" + std::to_string(outcome.stats.corrupt_retries) +
      " stalls=" + std::to_string(outcome.stats.stalls) + " gap_fills=" + std::to_string(outcome.stats.gap_fills) +
      " gap_fill_kb=" + std::to_string(outcome.stats.gap_fill_bytes >> 10));
  if (result.error != Error::kNone) {
    // a folder with no record reads as a stopped download (GO ON, Downloads › Paused). An install that can never
    // go on (no Windows build, not owned, a partner launcher) and left only Playden's work folders removes it, so
    // the game reads as not installed; a folder holding anything else is kept.
    const bool permanent = result.error == Error::kNoBuild || result.error == Error::kNotOwned ||
                           result.error == Error::kPartnerLauncher;
    if (permanent && OnlyWorkFolders(job.root)) {
      RemoveTree(job.root + "/" + pe::kEpicDirName);
      RemoveTree(job.root + "/" + pe::kDownloadDirName);
      if (rmdir(job.root.c_str()) == 0) log("install folder removed (nothing to go on from)");
    }
    return result;
  }

  InstallRecord& record = result.record;
  record.catalog_item_id = outcome.catalog_item_id.empty() ? job.catalog_item_id : outcome.catalog_item_id;
  record.namespace_id = outcome.namespace_id;
  record.app_name = outcome.app_name;
  record.title = job.title;
  record.build_version = outcome.build_version;
  record.manifest_sha1 = outcome.manifest_sha1;
  record.deployment_id = outcome.deployment_id;
  record.launch_exe = outcome.launch_exe;
  record.launch_working_dir = outcome.launch_working_dir;
  record.launch_arguments = outcome.launch_arguments;
  record.prereq_name = outcome.prereq_name;
  record.prereq_path = outcome.prereq_path;
  record.prereq_args = outcome.prereq_args;
  record.install_bytes = outcome.install_bytes;
  record.files = outcome.files;
  record.can_run_offline = outcome.can_run_offline;
  record.ownership_token = outcome.ownership_token;
  record.installed_at = hooks.unix_seconds ? hooks.unix_seconds() : static_cast<std::int64_t>(time(nullptr));
  result.record_saved = WriteInstallRecord(job.root, record);
  log(std::string("install record=") + (result.record_saved ? "saved" : "failed") + " exe=" +
      (record.launch_exe.empty() ? "none" : "set") + " offline=" + (record.can_run_offline ? "1" : "0") +
      " ownership_token=" + (record.ownership_token ? "1" : "0"));
  if (!result.record_saved) result.error = Error::kStorage;
  return result;
}

}  // namespace orbisdesk::epic
