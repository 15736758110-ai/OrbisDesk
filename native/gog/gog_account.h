// SPDX-License-Identifier: GPL-3.0-or-later
// The GOG account in Big Picture: one worker thread that restores the saved sign-in, trades a sign-in code for a
// session, keeps the access token fresh and reads the account's games. The UI only calls the commands below and reads
// View(); nothing here blocks the caller.
//
// GOG signs in only in a web browser: its login page ends at an embed.gog.com address that carries a one-time code.
// The phone gets there from the console's sign-in page (gog_relay.h), which hands the code to SubmitCode.
//
// Logs name the step and its outcome only: never a URL, token, code, username or user ID.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "gog/http.h"
#include "gog_library.h"

namespace orbisdesk::gog {

enum class AccountState {
  kStarting,    // the saved sign-in is being read and refreshed
  kSignedOut,   // nothing saved, or the player signed out
  kWaiting,     // the sign-in page is open: waiting for the code from the phone
  kExchanging,  // the code arrived and is being traded for a session
  kSignedIn,
};

struct AccountView {
  AccountState state = AccountState::kStarting;
  std::string username;      // kSignedIn
  std::string message;       // the last problem, for the player; empty when none
  bool offline = false;      // kSignedIn with a saved sign-in GOG couldn't be asked about yet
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
  std::string user_id;
  WorkToken() = default;
  WorkToken(const WorkToken&) = default;
  WorkToken& operator=(const WorkToken&) = default;
  ~WorkToken();
};

class Account {
 public:
  struct Options {
    std::string dir;  // /data/orbisdesk/gog: session.bin, session.key, library.txt; created if missing
    // The HTTP client: playden::gog::ClientTransport(PEM text) on the console, a fake in tests.
    playden::gog::Transport transport;
    std::function<std::int64_t()> unix_seconds;  // default: time()
    std::function<void(const std::string&)> log;
    std::function<void()> changed;  // after every change of View(), on the worker thread (Big Picture: a redraw)
  };

  explicit Account(Options options);
  ~Account();  // cancels the work in flight and joins the worker
  Account(const Account&) = delete;
  Account& operator=(const Account&) = delete;

  void Start();         // once: restore the saved sign-in, then read the library
  void BeginSignIn();   // kSignedOut: wait for a code (kWaiting)
  void CancelSignIn();  // back to kSignedOut from kWaiting or kExchanging
  // From any thread (the sign-in page's): the code GOG's login page ended with. False when no sign-in waits for one.
  bool SubmitCode(const std::string& code);
  void SignOut();  // forget the sign-in on this console
  void Refresh();  // read the library again

  AccountView View() const;

  // From any thread but the worker's: the access token, refreshed by the worker when it is near its end (and saved, as
  // every refresh is). kCanceled once `cancel` is set, kSignedOut when there is no sign-in, kNetwork when GOG can't be
  // reached for a refresh.
  WorkToken Token(const std::atomic<bool>& cancel);
  // GOG refused `generation`'s token: the next Token() refreshes. An older generation changes nothing.
  void InvalidateToken(std::uint64_t generation);

 private:
  enum class Command { kStart, kExchange, kSignOut, kRefresh, kToken };
  struct TokenRequest;

  void Run();
  bool Next(Command* command);
  void Publish(const std::function<void(AccountView&)>& change);
  void Log(const std::string& line) const;
  std::int64_t Now() const;

  void Restore();
  void Exchange();
  void DoSignOut();
  void LoadLibrary();
  bool AccessToken(std::string* token);  // false when signed out or offline (state already published)
  bool Rotate();
  void Forget(const std::string& message);
  void SaveSessionNow();
  void SaveLibrary(const std::vector<LibraryGame>& items);
  void AnswerTokens();

  Options options_;
  playden::gog::Transport transport_;

  mutable std::mutex mutex_;
  std::condition_variable wake_;
  std::deque<Command> commands_;
  bool stop_ = false;
  bool cancel_sign_in_ = false;
  std::string pending_code_;  // SubmitCode's, until the worker takes it
  AccountView view_;
  std::atomic<bool> cancel_{false};  // the HTTP call in flight: set at shutdown and by CancelSignIn
  std::thread worker_;
  std::deque<std::shared_ptr<TokenRequest>> token_requests_;
  std::atomic<std::uint64_t> stale_generation_{0};  // InvalidateToken's; the worker drops that token

  // worker thread only
  std::string refresh_token_;
  std::string user_id_;
  std::string username_;
  std::string access_token_;
  std::int64_t access_expires_at_ = 0;
  std::uint64_t generation_ = 0;  // increases with every access token
  std::vector<LibraryGame> known_;  // every product read, hidden ones too
};

}  // namespace orbisdesk::gog
