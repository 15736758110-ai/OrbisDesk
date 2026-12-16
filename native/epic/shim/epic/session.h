// SPDX-License-Identifier: GPL-3.0-or-later
// OrbisDesk stand-in for Playden's epic/session.h: the vendored installer (native/epic/playden/epic/installer.h) needs
// only AccessToken from it, and gets its tokens through Installer::Options::token. OrbisDesk's own session is
// native/epic/epic_session.h and epic_account.h; Playden's Session needs a newer Storage than OrbisDesk's Playden.
// AccessToken is copied unchanged from playden-ps5 d963fbe src/epic/session.h.
#pragma once

#include "epic/auth.h"
#include "platform/secret.h"

#include <cstdint>
#include <string>

namespace playden::epic {

struct AccessToken {
  enum class Status {
    kOk,
    kNetwork,    // transient error; session preserved
    kRevoked,    // Epic rejected the refresh token; session cleared
    kSignedOut,  // no session, or ended during refresh
    kCanceled,   // caller's cancel flag set
  };
  Status status = Status::kSignedOut;
  std::string token;             // kOk only; wiped on destruction
  std::uint64_t generation = 0;  // generation the token belongs to

  AccessToken() = default;
  AccessToken(const AccessToken&) = default;
  AccessToken& operator=(const AccessToken&) = default;
  void Wipe() { platform::ZeroizeSecret(token); }
  ~AccessToken() { Wipe(); }
};

}  // namespace playden::epic
