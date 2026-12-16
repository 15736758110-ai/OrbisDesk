// SPDX-License-Identifier: GPL-3.0-or-later
// The saved Epic sign-in: the account and its refresh token, sealed like the Steam session
// (native/steam/steam_session.h) in /data/orbisdesk/epic/session.bin under session.key. It never holds an access
// token; one comes from the refresh token at each start.
#pragma once

#include <cstdint>
#include <string>

#include "steam_session.h"

namespace orbisdesk::epic {

struct SavedSession {
  std::string account_id;     // 32 lowercase hex digits
  std::string display_name;   // shown in Big Picture, never logged
  std::string refresh_token;  // never logged
  std::int64_t refresh_expires_at = 0;  // Unix seconds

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

}  // namespace orbisdesk::epic
