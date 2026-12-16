// SPDX-License-Identifier: GPL-3.0-or-later
// OrbisDesk stand-in for Playden's stores/game_details.h: the vendored gog/info_file.h needs only LaunchOption, copied
// unchanged from playden-ps5 9658855. OrbisDesk's game page is its own (native/gog/gog_details.h).
#pragma once

#include <string>

namespace playden::stores {

struct LaunchOption {
  std::string executable;
  std::string arguments;
  std::string working_directory;
  std::string description;
};

}  // namespace playden::stores
