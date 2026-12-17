// SPDX-License-Identifier: GPL-3.0-or-later
// Installing a GOG game: Playden's installer (native/gog/playden/gog/installer.h) downloads the game's Windows build
// (gen 2 chunks, or byte ranges of an older gen 1 build) with its owned DLC into <drive's GOG folder>/<product ID>.
// Then, as Playden's install runner does (playden-ps5 src/stores/gog_install.cpp, GPL-3.0-or-later):
// 1. the base product's goggame-<id>.info gives the program Play starts (its primary play task);
// 2. each product's goggame-<id>.script runs once: support files copied into the game's folder, INI values set;
// 3. GOG Galaxy's key for the game (HKLM\Software\GOG.com\Games\<id>, which a game's launcher may read) and the
//    scripts' registry values become the game's registry.seed (docs/STEAM_REGISTRY_SEEDS.md), which Play applies on
//    the game's first start;
// 4. OrbisDesk's record, .orbisdesk-gog, is written last, with the redistributables the build names (downloaded
//    under .playden-gog/redist/, run by the first Play: gog_redist.h), and the installer's journal folder goes.
//
// An installed game is updated (RunUpdate) to GOG's live build the same way, after Playden's GogInstallRunner::Update:
// only the files that changed are staged beside the game, then put in place by Playden's stores/gog_update.h.
//
// The GOG folder of a drive sits beside its Steam and Epic folders: /data/orbisdesk/gog-games on the internal drive
// and "<drive>/GOG Games" on a USB drive.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "gog/http.h"
#include "gog_account.h"

namespace orbisdesk::gog {

constexpr char kInternalGogGames[] = "/data/orbisdesk/gog-games";
constexpr char kExternalGogGames[] = "GOG Games";  // on a USB drive, beside "Steam Games" and "Epic Games"
constexpr char kInstallRecordName[] = ".orbisdesk-gog";

// The GOG folder on the USB drive mounted at `usb_mount`, or on the internal drive when it is empty.
std::string GogGamesDir(const std::string& usb_mount);
// A game's folder in that GOG folder.
std::string GogGameRoot(const std::string& usb_mount, std::uint64_t product_id);

// What .orbisdesk-gog holds: the installed build and how to start it.
struct InstallRecord {
  std::uint64_t product_id = 0;
  std::string title;
  int generation = 2;      // 1: an older build, byte ranges of main.bin; 2: chunks
  std::string build_id;    // GOG's builds item
  std::string meta_id;     // gen 2: the build meta's MD5; gen 1: repository.json's
  std::string language;    // the GOG code installed ("en-US")
  // The primary play task: game-relative with '/' separators, its folder ("" for the game's folder) and arguments.
  std::string launch_exe, launch_working_dir, launch_arguments;
  std::uint64_t install_bytes = 0;
  std::size_t files = 0;
  std::int64_t installed_at = 0;
  std::vector<std::uint64_t> products;  // the base game and the DLC installed with it
  // The redistributables the build names (Visual C++, DirectX, PhysX...): the program of each, game-relative, and its
  // arguments, as the installer's redist list has them, or why the list skips it (`skip`: missing, no_program,
  // refused). Play runs the ones the Wine prefix lacks, once (gog_redist.h).
  struct Redist {
    std::string id, program, arguments;
    std::string skip;
  };
  std::vector<Redist> redist;
  std::size_t registry_values = 0;  // in registry.seed
};

std::string EncodeInstallRecord(const InstallRecord& record);
std::optional<InstallRecord> DecodeInstallRecord(const std::string& text);
std::optional<InstallRecord> ReadInstallRecord(const std::string& root);
// The record with the program Play starts: the game's goggame-<product>.info read again through PlayLaunchesFromInfo
// (a launcher default gives way to its game), so an install from any earlier build plays the same way. The record's
// own task when the file is missing or names none. Not saved: the record keeps GOG's primary task.
InstallRecord WithInfoLaunch(const std::string& root, InstallRecord record);
bool WriteInstallRecord(const std::string& root, const InstallRecord& record);
// The same, for a record at `path` (an update's work folder keeps the new build's record there until it is in place).
std::optional<InstallRecord> ReadInstallRecordFile(const std::string& path);
bool WriteInstallRecordFile(const std::string& path, const InstallRecord& record);

struct InstallJob {
  std::uint64_t product_id = 0;
  std::string title;
  std::string root;      // GogGameRoot(...): absolute, created when missing
  std::string language;  // a Steam language code ("english"); GOG's nearest is installed
  std::string windows_root;  // the root as Windows sees it ("D:\GOG Games\1207658924"): {app} in scripts and seeds
};

// The bytes in place and the bytes the install needs, as files are placed (from the installer's threads).
using InstallProgressFn = std::function<void(std::uint64_t done, std::uint64_t total)>;

struct InstallOutcome {
  enum class Error { kNone, kCanceled, kSignedOut, kNetwork, kCorrupt, kNoSpace, kStorage, kProtocol, kNoBuild, kNotOwned };
  Error error = Error::kProtocol;
  InstallRecord record;  // kNone: what was written to .orbisdesk-gog
  bool record_saved = false;
  std::size_t scripts = 0, script_failures = 0;
};
const char* InstallErrorName(InstallOutcome::Error error);
// A sentence for the player about why an install stopped (kNone: empty).
std::string InstallErrorText(InstallOutcome::Error error);

struct InstallHooks {
  // A fresh HTTP client for each of the installer's workers (ClientTransport(CA text) on the console).
  std::function<playden::gog::Transport()> make_transport;
  std::function<std::uint64_t(const std::string& path)> free_bytes;  // default: statvfs
  std::function<void(const std::string&)> log;                       // lines start with PWGOG, no secrets
  std::function<std::int64_t()> unix_seconds;                        // default: time()
  int parallel = 8;
};

// Installs (or resumes) `job` for the signed-in `account`. Blocks until it ends; `cancel` stops it and keeps what was
// verified for the next run.
InstallOutcome RunInstall(Account& account, const InstallJob& job, const InstallHooks& hooks,
                          const std::atomic<bool>& cancel, const InstallProgressFn& progress = {});

// A stopped install's folder: the installer's journal is there and the record isn't.
bool IsPartialInstall(const std::string& root);

// Brings the game's registry.seed up to the values this OrbisDesk writes for it (GOG Galaxy's key, then its scripts'
// registry values), for a game an older one installed: its record and its scripts stay as they are. True when the
// seed changed (and the record's count with it); the caller arms it, so the next start applies it.
bool RefreshRegistrySeed(const std::string& root, std::string windows_root, InstallRecord* record);

// ---- updates ----
// An update stages only the files of GOG's live build (with the owned DLC, as an install takes them) that differ from
// the installed ones, beside the game in <root>/.playden-update, without touching the game; then, once the game isn't
// running, it puts them in place (Playden's stores/gog_update.h: by rename, the files the new build dropped deleted,
// the plan, file list and record moved to the new build), which can carry on after an interruption without the
// network. Once that starts the game can't be played until it finishes. The installed GOG language is kept.
enum class UpdateStep {
  kNone,
  kStaging,   // stopped while downloading: going on downloads only what is missing, or it can be discarded
  kReady,     // everything downloaded (the game was running): finishing needs no session and no network
  kApplying,  // files being put in place: Play waits until it finishes
};
const char* UpdateStepName(UpdateStep step);
// What is under way at `root`.
UpdateStep PendingUpdate(const std::string& root);
// Deletes a stopped update's work folder (not one being put in place), leaving the game as it was.
bool DiscardUpdate(const std::string& root, std::string* failure = nullptr);
// Whether GOG's live build of the game differs from the installed one: another build, or other owned DLC (one bought
// since, or one no longer owned), as Playden's UpdateTarget names an update. `products` are the live plan's.
bool UpdateAvailable(const InstallRecord& record, const std::string& build_id, int generation,
                     const std::vector<std::uint64_t>& products);

struct UpdateOutcome {
  InstallOutcome::Error error = InstallOutcome::Error::kProtocol;
  bool waiting_for_game = false;  // staged; `may_apply` said the game runs (error kCanceled)
  InstallRecord record;           // kNone: the record in place now
  std::uint64_t download_bytes = 0, staged_files = 0, removed_files = 0, replaced = 0, deleted = 0;
  std::size_t scripts = 0, script_failures = 0;
};
// Updates (or carries on updating) the game at `root` to GOG's live build. `windows_root` is {app} for the install
// scripts, as InstallJob's. `may_apply` (when given) is asked before any game file changes.
UpdateOutcome RunUpdate(Account& account, const std::string& root, const std::string& windows_root,
                        const InstallHooks& hooks, const std::atomic<bool>& cancel,
                        const InstallProgressFn& progress = {}, const std::function<bool()>& may_apply = {});

}  // namespace orbisdesk::gog
