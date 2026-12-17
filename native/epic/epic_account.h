// SPDX-License-Identifier: GPL-3.0-or-later
// The Epic Games Store account in Big Picture: one worker thread that restores the saved sign-in, signs in with a
// device code (the player approves it at epicgames.com/activate, on a phone or in the console's browser), keeps the
// access token fresh and reads the account's games. The UI only calls the commands below and reads View(); nothing
// here blocks the caller.
//
// Logs name the step and its outcome only: never a URL, token, code, display name or account ID.
#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "epic/http.h"
#include "epic_library.h"

namespace orbisdesk::epic {

enum class AccountState {
  kStarting,   // the saved sign-in is being read and refreshed
  kSignedOut,  // nothing saved, or the player signed out
  kAsking,     // a device code is being asked
  kCode,       // user_code and verify_url are shown; waiting for the player to approve
  kSignedIn,
};

struct AccountView {
  AccountState state = AccountState::kStarting;
  std::string display_name;  // kSignedIn
  std::string user_code;     // kCode: the code to type at verify_url
  std::string verify_url;    // kCode: the page to open (the QR code), with the code already in it
  std::string message;       // the last problem, for the player; empty when none
  std::string fix_url;       // kSignedOut after Epic asked for a correction: Epic's page for it (a QR code)
  bool offline = false;      // kSignedIn with a saved sign-in Epic couldn't be asked about yet
  bool loading = false;      // the library is being read
  std::vector<LibraryGame> games;  // the games to list (no hidden ones), by title
  std::uint64_t version = 0;       // increases at every change
};

// A token for work outside the account's worker (the installer): its access token, the generation it belongs to, and
// the account it is for. Wiped on destruction.
struct WorkToken {
  enum class Status { kOk, kSignedOut, kNetwork, kCanceled };
  Status status = Status::kSignedOut;
  std::string token;
  std::uint64_t generation = 0;
  std::string account_id;
  WorkToken() = default;
  WorkToken(const WorkToken&) = default;
  WorkToken& operator=(const WorkToken&) = default;
  ~WorkToken();
};

class Account {
 public:
  struct Options {
    std::string dir;  // /data/orbisdesk/epic: session.bin, session.key, library.txt; created if missing
    // The HTTP client: playden::epic::ClientTransport(PEM text) on the console, a fake in tests.
    playden::epic::Transport transport;
    std::function<std::int64_t()> unix_seconds;  // default: time()
    std::function<void(const std::string&)> log;
    std::function<void()> changed;  // after every change of View(), on the worker thread (Big Picture: a redraw)
    std::uint32_t min_poll_seconds = 3;  // the shortest wait between sign-in polls (tests: 0)
  };

  explicit Account(Options options);
  ~Account();  // cancels the work in flight and joins the worker
  Account(const Account&) = delete;
  Account& operator=(const Account&) = delete;

  void Start();         // once: restore the saved sign-in, then read the library
  void SignIn();        // ask a device code (from kSignedOut)
  void CancelSignIn();  // back to kSignedOut from kAsking or kCode
  void SignOut();       // forget the sign-in on this console (Epic's session is ended too when it answers)
  void Refresh();       // read the library again

  AccountView View() const;

  // From any thread but the worker's: the access token, refreshed by the worker when it is near its end (and saved, as
  // every refresh is). Waits while the worker finishes what it is doing (a library read); kCanceled once `cancel` is
  // set, kSignedOut when there is no sign-in, kNetwork when Epic can't be reached for a refresh.
  WorkToken Token(const std::atomic<bool>& cancel);
  // Epic refused `generation`'s token: the next Token() refreshes. An older generation changes nothing.
  void InvalidateToken(std::uint64_t generation);

 private:
  enum class Command { kStart, kSignIn, kSignOut, kRefresh, kToken };
  struct TokenRequest;

  void Run();
  bool Next(Command* command);
  void Publish(const std::function<void(AccountView&)>& change);
  void Log(const std::string& line) const;
  std::int64_t Now() const;

  void Restore();
  void DeviceSignIn();
  void DoSignOut();
  void LoadLibrary();
  bool AccessToken(std::string* token);  // false when signed out (state already published)
  bool Rotate(const std::string& refresh_token);
  void Forget(const std::string& message);
  void SaveLibrary(const std::vector<LibraryGame>& items);
  void AnswerTokens();

  Options options_;
  playden::epic::ClientConfig config_;
  playden::epic::Transport transport_;

  mutable std::mutex mutex_;
  std::condition_variable wake_;
  std::deque<Command> commands_;
  bool stop_ = false;
  bool cancel_sign_in_ = false;
  AccountView view_;
  std::atomic<bool> cancel_{false};  // the HTTP call in flight: set at shutdown and by CancelSignIn
  std::thread worker_;
  std::deque<std::shared_ptr<TokenRequest>> token_requests_;
  std::atomic<std::uint64_t> stale_generation_{0};  // InvalidateToken's; the worker drops that token

  // worker thread only
  std::string refresh_token_;
  std::int64_t refresh_expires_at_ = 0;
  std::string account_id_;
  std::string display_name_;
  std::string access_token_;
  std::int64_t access_expires_at_ = 0;
  std::uint64_t generation_ = 0;  // increases with every access token
  std::vector<LibraryGame> known_;  // every catalog item read, hidden ones too
};

}  // namespace orbisdesk::epic
