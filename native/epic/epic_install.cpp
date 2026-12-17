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
#include "installs/install_record.h"
#include "stores/epic_update.h"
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
  // dlc=<catalog item> <app name> <namespace> <manifest sha1> <build version> (the build last: it may hold spaces)
  for (const auto& d : r.dlc)
    line("dlc", d.catalog_item_id + " " + d.app_name + " " + d.namespace_id + " " + d.manifest_sha1 + " " +
                    d.build_version);
  for (const auto& id : r.excluded_dlc) line("excluded_dlc", id);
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
    else if (key == "excluded_dlc" && value.size() == 32) r.excluded_dlc.push_back(value);
    else if (key == "dlc") {
      InstallRecord::Dlc d;
      std::string* fields[] = {&d.catalog_item_id, &d.app_name, &d.namespace_id, &d.manifest_sha1};
      std::size_t from = 0;
      bool whole = true;
      for (auto* field : fields) {
        const auto space = value.find(' ', from);
        if (space == std::string::npos) {
          whole = false;
          break;
        }
        *field = value.substr(from, space - from);
        from = space + 1;
      }
      d.build_version = whole ? value.substr(from) : std::string();
      if (!whole || d.catalog_item_id.size() != 32 || d.manifest_sha1.size() != 40) return std::nullopt;
      r.dlc.push_back(std::move(d));
    }
  }
  if (r.catalog_item_id.size() != 32) return std::nullopt;
  return r;
}

std::optional<InstallRecord> ReadInstallRecord(const std::string& root) {
  return ReadInstallRecordFile(root + "/" + kInstallRecordName);
}

std::optional<InstallRecord> ReadInstallRecordFile(const std::string& path) {
  FILE* file = fopen(path.c_str(), "rb");
  if (!file) return std::nullopt;
  std::string text;
  char buffer[4096];
  std::size_t got;
  while ((got = fread(buffer, 1, sizeof(buffer), file)) > 0 && text.size() < 65536) text.append(buffer, got);
  fclose(file);
  return DecodeInstallRecord(text);
}

bool WriteInstallRecord(const std::string& root, const InstallRecord& record) {
  return WriteInstallRecordFile(root + "/" + kInstallRecordName, record);
}

bool WriteInstallRecordFile(const std::string& path, const InstallRecord& record) {
  const std::string temp = path + ".new";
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

namespace {

// The installer's hooks over `account`: tokens for its planner and workers (the account id comes with each token).
struct InstallerSetup {
  std::mutex account_mutex;
  std::string account_id;
};

pe::EpicInstaller::Hooks InstallerHooks(Account& account, const InstallHooks& hooks, InstallerSetup* setup,
                                        const std::function<void(const std::string&)>& log) {
  pe::EpicInstaller::Hooks installer_hooks;
  installer_hooks.make_transport = hooks.make_transport;
  installer_hooks.config = [] { return pe::ClientConfig::Default(); };
  installer_hooks.token = [&account, setup](const std::atomic<bool>& stop) {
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
      std::lock_guard<std::mutex> lock(setup->account_mutex);
      setup->account_id = work.account_id;
    }
    return token;
  };
  installer_hooks.account_id = [setup] {
    std::lock_guard<std::mutex> lock(setup->account_mutex);
    return setup->account_id;
  };
  installer_hooks.invalidate = [&account](std::uint64_t generation, std::string_view) {
    account.InvalidateToken(generation);
  };
  installer_hooks.free_bytes = hooks.free_bytes;
  installer_hooks.log = log;
  installer_hooks.heap_bytes = [] { return std::optional<std::size_t>(); };
  installer_hooks.parallel = hooks.parallel;
  return installer_hooks;
}

// The record of the build `outcome` installed (or staged).
InstallRecord RecordFrom(const pe::EpicInstaller::Outcome& outcome, const std::string& catalog_item_id,
                         const std::string& title, const InstallHooks& hooks) {
  InstallRecord record;
  record.catalog_item_id = outcome.catalog_item_id.empty() ? catalog_item_id : outcome.catalog_item_id;
  record.namespace_id = outcome.namespace_id;
  record.app_name = outcome.app_name;
  record.title = title;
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
  for (const auto& source : outcome.dlc)
    record.dlc.push_back({source.catalog_item_id, source.app_name, source.namespace_id, source.build_version,
                          source.manifest_sha1});
  return record;
}

bool IsFolder(const std::string& path) {
  struct stat st;
  return lstat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

// Writes `text` to `path` through a temporary file, synced.
bool WriteSyncedFile(const std::string& path, const std::string& text) {
  const std::string temp = path + ".new";
  const int fd = open(temp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0) return false;
  std::size_t written = 0;
  while (written < text.size()) {
    const ssize_t n = write(fd, text.data() + written, text.size() - written);
    if (n <= 0) break;
    written += static_cast<std::size_t>(n);
  }
  const bool ok = written == text.size() && fsync(fd) == 0;
  close(fd);
  if (!ok || rename(temp.c_str(), path.c_str()) != 0) {
    unlink(temp.c_str());
    return false;
  }
  return true;
}

}  // namespace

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
  InstallerSetup setup;
  pe::EpicInstaller::Target target;
  target.catalog_item_id = job.catalog_item_id;
  target.root = job.root;
  target.language = job.language;

  log("install start parallel=" + std::to_string(hooks.parallel) + " language=" +
      (job.language.empty() ? std::string("all") : job.language));
  pe::EpicInstaller installer(InstallerHooks(account, hooks, &setup, log));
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
  record = RecordFrom(outcome, job.catalog_item_id, job.title, hooks);
  result.record_saved = WriteInstallRecord(job.root, record);
  log(std::string("install record=") + (result.record_saved ? "saved" : "failed") + " exe=" +
      (record.launch_exe.empty() ? "none" : "set") + " offline=" + (record.can_run_offline ? "1" : "0") +
      " ownership_token=" + (record.ownership_token ? "1" : "0") + " dlc=" + std::to_string(record.dlc.size()));
  if (!result.record_saved) result.error = Error::kStorage;
  return result;
}

// ---- updates (stage 4), after Playden's EpicInstallRunner::RunUpdate (playden-ps5 src/stores/epic_install.cpp) ----

const char* UpdateStepName(UpdateStep step) {
  switch (step) {
    case UpdateStep::kNone: return "none";
    case UpdateStep::kStaging: return "staging";
    case UpdateStep::kApplying: return "applying";
  }
  return "?";
}

UpdateStep PendingUpdate(const std::string& root) {
  if (!IsFolder(root + "/" + playden::installs::kUpdateDirName)) return UpdateStep::kNone;
  const auto state = playden::installs::ReadUpdateState(root);
  return state && state->phase != playden::installs::UpdatePhase::kStaging ? UpdateStep::kApplying
                                                                          : UpdateStep::kStaging;
}

bool DiscardUpdate(const std::string& root, std::string* failure) {
  return playden::stores::DiscardEpicUpdate(root, failure);
}

UpdateOutcome RunUpdate(Account& account, const std::string& root, const std::string& title,
                        const InstallHooks& hooks, const std::atomic<bool>& cancel,
                        const InstallProgressFn& progress, const std::function<bool()>& may_apply) {
  namespace pi = playden::installs;
  namespace ps = playden::stores;
  const auto log = [&](const std::string& line) {
    if (hooks.log) hooks.log("PWEPIC update " + line);
  };
  UpdateOutcome result;
  const auto apply = [&]() {
    const auto applied = ps::ApplyEpicUpdate(root, cancel);
    result.replaced = applied.replaced;
    result.deleted = applied.deleted;
    result.error = MapError(applied.error);
    log(std::string("step=apply result=") + InstallErrorName(result.error) + " replaced=" +
        std::to_string(applied.replaced) + " deleted=" + std::to_string(applied.deleted) +
        " skipped=" + std::to_string(applied.skipped));
    if (result.error == Error::kNone) {
      if (auto now = ReadInstallRecord(root)) result.record = std::move(*now);
      log("step=finish result=ok bytes=" + std::to_string(result.record.install_bytes) +
          " dlc=" + std::to_string(result.record.dlc.size()));
    }
    return result;
  };
  // The game's folder is gone (its drive unplugged): nothing is made where it was.
  if (!IsFolder(root)) {
    log("step=plan result=no_folder");
    result.error = Error::kStorage;
    return result;
  }
  // (a) Putting its files in place already: it finishes without a session or the network, once the game is closed.
  if (PendingUpdate(root) == UpdateStep::kApplying) {
    if (may_apply && !may_apply()) {
      result.waiting_for_game = true;
      result.error = Error::kCanceled;
      return result;
    }
    return apply();
  }
  // (b) Staging: the installed build's record, then the changed files beside the game.
  const auto installed = ReadInstallRecord(root);
  if (!installed) {
    log("step=plan result=no_record");
    result.error = Error::kProtocol;
    return result;
  }
  const std::string work = root + "/" + pi::kUpdateDirName;
  const std::string state_path = work + "/" + pi::kUpdateStateName;
  const std::string record_path = work + "/" + ps::kEpicUpdateRecordName;
  pi::UpdateState staging_state;
  staging_state.phase = pi::UpdatePhase::kStaging;
  if (ps::EpicUpdateStaged(root)) {
    log("step=stage result=ready");
  } else {
    if ((mkdir(work.c_str(), 0777) != 0 && errno != EEXIST) || !IsFolder(work) ||
        (!pi::ReadUpdateState(root) && !WriteSyncedFile(state_path, pi::FormatUpdateState(staging_state))) ||
        (unlink(record_path.c_str()) != 0 && errno != ENOENT)) {
      log("step=plan result=storage errno=" + std::to_string(errno));
      result.error = Error::kStorage;
      return result;
    }
    InstallerSetup setup;
    pe::EpicInstaller::Target target;
    target.catalog_item_id = installed->catalog_item_id;
    target.root = root;
    target.update = true;
    target.excluded_dlc = installed->excluded_dlc;
    for (const auto& d : installed->dlc) target.known_dlc.push_back(d.catalog_item_id);
    // the language the game was installed in (its install plan's): with none, every other language's files would
    // count as changed, and the update's plan would record the game as installed in every language
    pe::EpicInstaller::Target installed_plan;
    installed_plan.catalog_item_id = installed->catalog_item_id;
    installed_plan.root = root;
    const auto installed_language = pe::EpicInstaller::SavedLanguage(installed_plan);
    if (installed_language && *installed_language != "\n") target.language = *installed_language;
    log("step=stage start build=" + installed->build_version + " dlc=" + std::to_string(installed->dlc.size()) +
        " language=" + (target.language.empty() ? std::string("all") : target.language));
    pe::EpicInstaller installer(InstallerHooks(account, hooks, &setup, [&](const std::string& line) {
      if (hooks.log) hooks.log("PWEPIC " + line);
    }));
    const auto outcome = installer.Run(target, cancel, [&](const pe::EpicInstaller::Progress& now) {
      if (progress) progress(now.done, now.total);
    });
    result.error = MapError(outcome.error);
    result.download_bytes = outcome.download_bytes;
    result.staged_files = outcome.staged_files;
    result.removed_files = outcome.removed_files;
    log(std::string("step=stage result=") + InstallErrorName(result.error) + " build=" + outcome.build_version +
        " files=" + std::to_string(outcome.files) + " changed=" + std::to_string(outcome.staged_files) +
        " removed=" + std::to_string(outcome.removed_files) + " hashed=" + std::to_string(outcome.hashed_files) +
        " bytes=" + std::to_string(outcome.download_bytes) + " dlc=" + std::to_string(outcome.dlc.size()));
    if (result.error != Error::kNone) return result;
    // (c) The new record, before the phase leaves staging: an apply that is interrupted finishes from it.
    InstallRecord next = RecordFrom(outcome, installed->catalog_item_id, title.empty() ? installed->title : title,
                                    hooks);
    if (next.deployment_id.empty()) next.deployment_id = installed->deployment_id;
    next.excluded_dlc = installed->excluded_dlc;
    if (!WriteInstallRecordFile(record_path, next)) {
      log("step=record result=failed");
      result.error = Error::kStorage;
      return result;
    }
  }
  // Every folder the new build needs can be made: once replacing starts the update can only finish.
  if (!ps::EpicUpdateFoldersClear(root)) {
    log("step=apply result=blocked");
    result.error = Error::kStorage;
    return result;
  }
  // (d) From here the game's files change: not while it runs.
  if (may_apply && !may_apply()) {
    log("step=apply result=game_running");
    result.waiting_for_game = true;
    result.error = Error::kCanceled;
    return result;
  }
  // (e) Replacing, then the files in place.
  auto replacing = pi::ReadUpdateState(root).value_or(staging_state);
  replacing.phase = pi::UpdatePhase::kReplacing;
  if (!WriteSyncedFile(state_path, pi::FormatUpdateState(replacing))) {
    log("step=apply result=storage");
    result.error = Error::kStorage;
    return result;
  }
  return apply();
}

}  // namespace orbisdesk::epic

// The record an update reads (native/epic/playden/stores/epic_update.h): OrbisDesk's .orbisdesk-epic.
namespace playden::stores {
const char kEpicGameRecordName[] = ".orbisdesk-epic";

std::optional<EpicUpdateRecord> ReadEpicUpdateRecord(const std::string& path) {
  const auto record = orbisdesk::epic::ReadInstallRecordFile(path);
  if (!record) return std::nullopt;
  EpicUpdateRecord out;
  out.catalog_item_id = record->catalog_item_id;
  out.build_version = record->build_version;
  out.manifest_sha1 = record->manifest_sha1;
  out.install_bytes = record->install_bytes;
  for (const auto& d : record->dlc) out.dlc_builds.push_back({d.catalog_item_id, d.build_version, d.manifest_sha1});
  return out;
}
}  // namespace playden::stores
