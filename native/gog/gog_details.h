// SPDX-License-Identifier: GPL-3.0-or-later
// A GOG game's details for its page, before it is installed: what an install downloads and takes on the drive, and
// the build; once installed, the live build and owned DLC an update would bring. The installer plans the install (GogInstaller::Plan: the builds, the build meta and every depot manifest
// of the game and its owned DLC, in the language an install would take) into a scratch folder, as Playden measures an
// update (playden-ps5 src/stores/gog_details.cpp, GPL-3.0-or-later), and the plan's header gives the sizes.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "gog/http.h"
#include "gog_account.h"

namespace orbisdesk::gog {

struct GameDetails {
  enum class Status {
    kOk,
    kNotInstallable,  // `why` says why: no Windows build, not owned
    kSignedOut,
    kNetwork,  // GOG did not answer; asking again may work
    kFailed,   // GOG answered something unusable, or the scratch folder couldn't be written
    kCanceled,
  };
  Status status = Status::kNetwork;
  std::string why;
  std::uint64_t download_bytes = 0;  // compressed chunks, gen 1 ranges by their length; dependencies too
  std::uint64_t install_bytes = 0;
  int generation = 2;
  std::string build_id;
  std::string language;  // the GOG code an install takes ("en-US")
  std::size_t products = 0;  // the game and the owned DLC an install takes
  std::vector<std::uint64_t> product_ids;  // those, by GOG ID: an installed game compares them (UpdateAvailable)
};
const char* GameDetailsName(GameDetails::Status status);

// Asks GOG about one game of the account's library. `scratch` is a folder of its own (made and deleted here); `log`
// gets PWGOG lines with counts and statuses only.
GameDetails FetchGameDetails(Account& account, std::uint64_t product_id, const std::string& language,
                             const std::string& scratch, const std::function<playden::gog::Transport()>& make_transport,
                             const std::atomic<bool>& cancel, const std::function<void(const std::string&)>& log);

// Deletes `path` and everything under it (links are removed, never followed). True when nothing is left.
bool RemoveTree(const std::string& path);

}  // namespace orbisdesk::gog
