// SPDX-License-Identifier: GPL-3.0-or-later
// The saved GOG sign-in: the account's user ID, username and refresh token, sealed like the Steam session
// (native/steam/steam_session.h) in /data/orbisdesk/gog/session.bin under session.key. It never holds an access token;
// one comes from the refresh token at each start. GOG turns the refresh token over at every refresh, so the session is
// saved again each time.
#pragma once

#include <string>

#include "steam_session.h"

namespace orbisdesk::gog {

struct SavedSession {
  std::string user_id;        // GOG's user ID: 1 to 20 decimal digits; never logged
  std::string username;       // shown in Big Picture, never logged
  std::string refresh_token;  // never logged

  SavedSession() = default;
  SavedSession(const SavedSession&) = default;
  SavedSession& operator=(const SavedSession&) = default;
  void Wipe();
  ~SavedSession() { Wipe(); }
};

// dir must exist
SessionFileError LoadSession(const std::string& dir, SavedSession* session);
SessionFileError SaveSession(const std::string& dir, const SavedSession& session);
void ClearSession(const std::string& dir);

}  // namespace orbisdesk::gog
