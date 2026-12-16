// SPDX-License-Identifier: GPL-3.0-or-later
// Installing an Epic game (stage 2): Playden's installer (native/epic/playden/epic/installer.h) downloads the game's
// Windows build into <drive's Epic folder>/<catalog item ID>, and OrbisDesk keeps what it reports about the install in
// that folder's .orbisdesk-epic file (the launch program for stage 3, the build for updates in stage 4).
//
// The Epic folder of a drive sits beside its Steam folder: /data/orbisdesk/epic-games on the internal drive and
// "<drive>/Epic Games" on a USB drive. Steam's library never looks in it, and an Epic uninstall never leaves it.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "epic_account.h"

namespace orbisdesk::epic {

constexpr char kInternalEpicGames[] = "/data/orbisdesk/epic-games";
constexpr char kExternalEpicGames[] = "Epic Games";  // on a USB drive, beside "Steam Games"
constexpr char kInstallRecordName[] = ".orbisdesk-epic";

// The Epic folder on the USB drive mounted at `usb_mount`, or on the internal drive when it is empty.
std::string EpicGamesDir(const std::string& usb_mount);
// A game's folder in that Epic folder.
std::string EpicGameRoot(const std::string& usb_mount, const std::string& catalog_item_id);

// What .orbisdesk-epic holds: the installed build and how to start it.
struct InstallRecord {
  std::string catalog_item_id, namespace_id, app_name, title;
  std::string build_version, manifest_sha1;
  std::string deployment_id;  // Epic's deployment of the game (the manifest's sidecar): -epicdeploymentid at Play
  std::string launch_exe, launch_working_dir, launch_arguments;
  std::string prereq_name, prereq_path, prereq_args;
  std::uint64_t install_bytes = 0;
  std::size_t files = 0;
  bool can_run_offline = true;
  bool ownership_token = false;
  std::int64_t installed_at = 0;
  // The owned DLC installed with the game, by catalog item ID: each one's build (the plan header's), and the owned
  // DLC left out. An update takes the same choice.
  struct Dlc {
    std::string catalog_item_id, app_name, namespace_id, build_version, manifest_sha1;
  };
  std::vector<Dlc> dlc;
  std::vector<std::string> excluded_dlc;
};
std::string EncodeInstallRecord(const InstallRecord& record);
std::optional<InstallRecord> DecodeInstallRecord(const std::string& text);
std::optional<InstallRecord> ReadInstallRecord(const std::string& root);
bool WriteInstallRecord(const std::string& root, const InstallRecord& record);
// The same, for a record at `path` (an update's work folder keeps the new build's record there until it is in place).
std::optional<InstallRecord> ReadInstallRecordFile(const std::string& path);
bool WriteInstallRecordFile(const std::string& path, const InstallRecord& record);

struct InstallJob {
  std::string catalog_item_id;  // 32 lower-case hex
  std::string title;
  std::string root;             // EpicGameRoot(...): absolute, created when missing
  std::string language;         // a Steam language code (epic/language_tags.h); empty: every file
};

// The bytes in place and the bytes the install needs, as files are placed (from the installer's threads).
using InstallProgressFn = std::function<void(std::uint64_t done, std::uint64_t total)>;

struct InstallOutcome {
  enum class Error {
    kNone, kCanceled, kSignedOut, kNetwork, kCorrupt, kNoSpace, kStorage, kProtocol, kNoBuild, kNotOwned,
    kPartnerLauncher, kChunkUnavailable, kDlcUnavailable,
  };
  Error error = Error::kProtocol;
  InstallRecord record;           // kNone: what was written to .orbisdesk-epic
  std::uint64_t download_bytes = 0;
  bool record_saved = false;
};
const char* InstallErrorName(InstallOutcome::Error error);
// A sentence for the player about why an install stopped (kNone: empty).
std::string InstallErrorText(InstallOutcome::Error error);

struct InstallHooks {
  // A fresh HTTP client for each of the installer's workers (ClientTransport(CA text) on the console).
  std::function<playden::epic::Transport()> make_transport;
  std::function<std::uint64_t(const std::string& path)> free_bytes;  // default: statvfs
  std::function<void(const std::string&)> log;                       // lines start with PWEPIC, no secrets
  std::function<std::int64_t()> unix_seconds;                        // default: time()
  int parallel = 8;  // chunks fetched at once: each waits a round trip for its first byte, and the CDN may be far
};

// Installs (or resumes) `job` for the signed-in `account`. Blocks until it ends; `cancel` stops it and keeps what was
// verified for the next run.
InstallOutcome RunInstall(Account& account, const InstallJob& job, const InstallHooks& hooks,
                          const std::atomic<bool>& cancel, const InstallProgressFn& progress = {});

// ---- updates (stage 4) ----
// An update stages only the files of Epic's live build (and DLC builds) that differ from the installed ones, beside the
// game in <root>/.playden-update, without touching the game; then, once the game isn't running, it puts them in place
// (Playden's stores/epic_update.h, which can carry on after an interruption without the network). Once that starts the
// game can't be played until it finishes.
enum class UpdateStep { kNone, kStaging, kApplying };
const char* UpdateStepName(UpdateStep step);
// What is under way at `root`: nothing, a staging (stopped or not yet put in place), or files being put in place.
UpdateStep PendingUpdate(const std::string& root);
// Deletes a stopped update's work folder (not one being put in place), leaving the game as it was.
bool DiscardUpdate(const std::string& root, std::string* failure = nullptr);

struct UpdateOutcome {
  InstallOutcome::Error error = InstallOutcome::Error::kProtocol;
  bool waiting_for_game = false;  // staged; `may_apply` said the game runs (error kCanceled)
  InstallRecord record;           // kNone: the record in place now
  std::uint64_t download_bytes = 0, staged_files = 0, removed_files = 0, replaced = 0, deleted = 0;
};
// Updates (or carries on updating) the game at `root` to Epic's live build. `may_apply` (when given) is asked before
// any game file changes; `title` names the game in the new record.
UpdateOutcome RunUpdate(Account& account, const std::string& root, const std::string& title,
                        const InstallHooks& hooks, const std::atomic<bool>& cancel,
                        const InstallProgressFn& progress = {}, const std::function<bool()>& may_apply = {});

}  // namespace orbisdesk::epic
