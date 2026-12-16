// SPDX-License-Identifier: GPL-3.0-or-later
// GOG's sign-in from a phone. GOG signs in only in a web browser, and its login ends at an embed.gog.com address that
// carries a one-time code. While Settings > GOG account's sign-in is open, the console serves one page on the local
// network (Playden's web server and GOG relay, native/gog/playden/web): the TV shows its address as a QR code, with a
// one-time token in the address's fragment. The page links to GOG's login; the player signs in there, copies the
// address GOG ends at, pastes it into the page and sends it. The console takes the code from it and the account trades
// it for a session (Account::SubmitCode).
//
// The server listens only while the sign-in is open, and the token is good for ten minutes and one code: a failed code
// gives the page a new token, which the TV's QR code follows. Nothing here logs a token, a code or a pasted address.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "gog_account.h"

namespace orbisdesk::gog {

class SignInPage {
 public:
  SignInPage(Account& account, std::function<void(const std::string&)> log);
  ~SignInPage();  // Close()
  SignInPage(const SignInPage&) = delete;
  SignInPage& operator=(const SignInPage&) = delete;

  // Starts the server (ports 7031-7039) and a fresh token. False when it can't listen, or the console has no address
  // on the network: `why` says so, for the player.
  bool Open(std::string* why);
  void Close();
  bool open() const;

  // The address the QR code shows: http://<console>:<port>/gog#<token>. Empty once the token ran out (the sign-in must
  // be started again) or while a code is being traded.
  std::string Url() const;
  // The token ran out with nobody signing in, or the relay ended the sign-in: Close and start again.
  bool Ended() const;

 private:
  struct State;
  std::unique_ptr<State> state_;
};

// The console's address on the local network (the one its default route uses), dotted; empty when it has none.
std::string LocalAddress();

}  // namespace orbisdesk::gog
