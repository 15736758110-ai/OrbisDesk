// SPDX-License-Identifier: GPL-3.0-or-later
// An Epic game's details for its page, before it is installed: what an install downloads and takes on the drive, the
// build, the program it starts and whether it needs Epic online. Read from Epic's catalog and the build's manifest, as
// Playden's EpicDetailsSource does (playden-ps5 src/stores/epic_details.cpp, GPL-3.0-or-later), without its update and
// DLC checks. The sizes are MeasureManifestSelection's over every file, which is what an install takes.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "epic/api.h"
#include "epic_account.h"

namespace orbisdesk::epic {

struct GameDetails {
  enum class Status {
    kOk,
    kNotInstallable,  // `why` says why: no Windows build, a partner launcher
    kSignedOut,
    kNetwork,  // Epic did not answer; asking again may work
    kFailed,   // Epic answered something unusable
    kCanceled,
  };
  Status status = Status::kNetwork;
  std::string why;
  std::uint64_t download_bytes = 0;  // each chunk once, compressed
  std::uint64_t install_bytes = 0;
  std::uint64_t files = 0;
  std::string build_version;
  std::string launch_exe;  // relative to the game's folder, '/' separated
  std::string developer;
  bool can_run_offline = true;
  bool ownership_token = false;
  bool installer_only = false;  // the build is the game's own installer or launcher: its sizes are not the game's
  // The owned DLC an install takes with the game (the installer's choice: every owned DLC with a live build), by
  // catalog item ID. download_bytes and install_bytes above count them too; base_* are the game's alone.
  struct Dlc {
    std::string catalog_item_id, title, build_version;
    std::uint64_t download_bytes = 0, install_bytes = 0;
  };
  std::vector<Dlc> dlc;
  bool dlc_failed = false;  // Epic didn't answer for the DLC: the sizes are the game's alone
  std::uint64_t base_download_bytes = 0, base_install_bytes = 0;
};

const char* GameDetailsName(GameDetails::Status status);

// Asks Epic about one game of the account's library. `log` gets PWEPIC lines with counts and statuses only.
GameDetails FetchGameDetails(Account& account, const std::string& namespace_id, const std::string& catalog_item_id,
                             const std::string& app_name, const playden::epic::Transport& transport,
                             const std::atomic<bool>& cancel, const std::function<void(const std::string&)>& log);

}  // namespace orbisdesk::epic
