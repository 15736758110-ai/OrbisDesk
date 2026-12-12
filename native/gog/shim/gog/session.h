// SPDX-License-Identifier: GPL-3.0-or-later
// OrbisDesk stand-in for Playden's gog/session.h: the vendored installer (native/gog/playden/gog/installer.h) needs
// only AccessToken from it, and gets its tokens through Installer::Options::token. OrbisDesk's own session is
// native/gog/gog_session.h; Playden's Session and SessionStore need a newer Storage than OrbisDesk's Playden.
// AccessToken is copied from playden-ps5 9658855 src/gog/session.h, with Wipe defined inline.
#pragma once

#include "gog/auth.h"
#include "platform/secret.h"

#include <cstdint>
#include <string>

namespace playden::gog {

struct AccessToken {
  enum class Status {
    kOk,
    kNetwork,    // no fresh token now (no answer, or GOG's answer was unusable); try again later
    kRevoked,    // GOG refused the refresh token: the session was cleared
    kSignedOut,  // no session, or it ended while the refresh ran
    kCanceled,   // the caller's cancel flag was set
  };
  Status status = Status::kSignedOut;
  std::string token;             // kOk only. The caller wipes it when done (Wipe, or the destructor).
  std::uint64_t generation = 0;  // the generation the token belongs to
  bool lookup_failed = false;    // kNetwork because the console's resolver failed for the refresh (a DNS problem)

  AccessToken() = default;
  AccessToken(const AccessToken&) = default;
  AccessToken& operator=(const AccessToken&) = default;
  void Wipe() { platform::ZeroizeSecret(token); }
  ~AccessToken() { Wipe(); }
};

}  // namespace playden::gog
