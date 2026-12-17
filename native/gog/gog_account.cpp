// SPDX-License-Identifier: GPL-3.0-or-later
// The GOG account worker (gog_account.h).
#include "gog_account.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <map>
#include <utility>

#include "gog/api.h"
#include "gog/auth.h"
#include "gog/user.h"
#include "gog_session.h"
#include "platform/secret.h"

namespace orbisdesk::gog {
namespace {

namespace pg = playden::gog;
using playden::platform::ZeroizeSecret;

constexpr std::int64_t kTokenMarginSeconds = 300;
constexpr std::size_t kMaxLibraryFile = 4 * 1024 * 1024;
constexpr std::size_t kProductBatch = 8;   // games published at a time while database entries arrive
constexpr std::size_t kMaxUnanswered = 5;  // database requests without any answer before the read stops

bool ReadText(const std::string& path, std::string* out) {
  const int fd = open(path.c_str(), O_RDONLY);
  if (fd < 0) return false;
  char buffer[8192];
  for (;;) {
    const ssize_t got = read(fd, buffer, sizeof(buffer));
    if (got < 0 && errno == EINTR) continue;
    if (got < 0 || out->size() + static_cast<std::size_t>(got) > kMaxLibraryFile) {
      close(fd);
      return false;
    }
    if (got == 0) break;
    out->append(buffer, static_cast<std::size_t>(got));
  }
  close(fd);
  return true;
}

bool WriteText(const std::string& path, const std::string& text) {
  const std::string temporary = path + ".tmp";
  unlink(temporary.c_str());
  const int fd = open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644);
  if (fd < 0) return false;
  std::size_t done = 0;
  while (done < text.size()) {
    const ssize_t put = write(fd, text.data() + done, text.size() - done);
    if (put < 0 && errno == EINTR) continue;
    if (put <= 0) break;
    done += static_cast<std::size_t>(put);
  }
  const bool ok = done == text.size() && fsync(fd) == 0;
  close(fd);
  if (!ok || rename(temporary.c_str(), path.c_str())) {
    unlink(temporary.c_str());
    return false;
  }
  return true;
}

std::string Lower(std::string text) {
  for (char& c : text)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return text;
}

std::vector<LibraryGame> Shown(const std::vector<LibraryGame>& known) {
  std::vector<LibraryGame> out;
  for (const auto& game : known)
    if (!game.hidden) out.push_back(game);
  std::sort(out.begin(), out.end(), [](const LibraryGame& a, const LibraryGame& b) {
    const std::string la = Lower(a.title), lb = Lower(b.title);
    return la != lb ? la < lb : a.product_id < b.product_id;
  });
  return out;
}

const char* TokenName(pg::TokenResult::Kind kind) {
  switch (kind) {
    case pg::TokenResult::Kind::kOk: return "ok";
    case pg::TokenResult::Kind::kRejected: return "rejected";
    case pg::TokenResult::Kind::kNetwork: return "network";
    case pg::TokenResult::Kind::kProtocol: return "protocol";
  }
  return "unknown";
}

const char* OwnedName(pg::OwnedResult::Kind kind) {
  switch (kind) {
    case pg::OwnedResult::Kind::kOk: return "ok";
    case pg::OwnedResult::Kind::kRejected: return "rejected";
    case pg::OwnedResult::Kind::kNetwork: return "network";
    case pg::OwnedResult::Kind::kProtocol: return "protocol";
  }
  return "unknown";
}

}  // namespace

Account::Account(Options options) : options_(std::move(options)) { transport_ = options_.transport; }

WorkToken::~WorkToken() {
  ZeroizeSecret(token);
  ZeroizeSecret(user_id);
}

struct Account::TokenRequest {
  std::mutex mutex;
  std::condition_variable done_cv;
  bool done = false;
  WorkToken answer;
};

Account::~Account() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stop_ = true;
    cancel_ = true;
  }
  wake_.notify_all();
  if (worker_.joinable()) worker_.join();
  for (auto& request : token_requests_) {
    std::lock_guard<std::mutex> lock(request->mutex);
    request->answer.status = WorkToken::Status::kCanceled;
    request->done = true;
    request->done_cv.notify_all();
  }
  ZeroizeSecret(pending_code_);
  ZeroizeSecret(refresh_token_);
  ZeroizeSecret(access_token_);
  ZeroizeSecret(user_id_);
  ZeroizeSecret(username_);
}

void Account::Start() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (worker_.joinable()) return;
  commands_.push_back(Command::kStart);
  worker_ = std::thread([this] { Run(); });
}

void Account::BeginSignIn() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (view_.state != AccountState::kSignedOut) return;
    cancel_sign_in_ = false;
    view_.state = AccountState::kWaiting;
    view_.message.clear();
    ++view_.version;
  }
  if (options_.changed) options_.changed();
}

void Account::CancelSignIn() {
  bool changed = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (view_.state == AccountState::kWaiting) {
      ZeroizeSecret(pending_code_);
      view_.state = AccountState::kSignedOut;
      ++view_.version;
      changed = true;
    } else if (view_.state == AccountState::kExchanging) {
      cancel_sign_in_ = true;
      cancel_ = true;
    }
  }
  if (changed && options_.changed) options_.changed();
  wake_.notify_all();
}

bool Account::SubmitCode(const std::string& code) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stop_ || view_.state != AccountState::kWaiting || code.empty()) return false;
    pending_code_ = code;
    cancel_sign_in_ = false;
    cancel_ = false;
    view_.state = AccountState::kExchanging;
    view_.message.clear();
    ++view_.version;
    commands_.push_back(Command::kExchange);
  }
  wake_.notify_all();
  if (options_.changed) options_.changed();
  return true;
}

void Account::SignOut() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    commands_.push_back(Command::kSignOut);
  }
  wake_.notify_all();
}

void Account::Refresh() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (view_.state != AccountState::kSignedIn || view_.loading) return;
    view_.loading = true;
    ++view_.version;
    commands_.push_back(Command::kRefresh);
  }
  wake_.notify_all();
}

WorkToken Account::Token(const std::atomic<bool>& cancel) {
  if (cancel) {  // already stopped: no token, even when the worker would answer before the wait below began
    WorkToken canceled;
    canceled.status = WorkToken::Status::kCanceled;
    return canceled;
  }
  auto request = std::make_shared<TokenRequest>();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stop_ || !worker_.joinable()) {
      request->answer.status = WorkToken::Status::kSignedOut;
      return request->answer;
    }
    token_requests_.push_back(request);
    commands_.push_back(Command::kToken);
  }
  wake_.notify_all();
  std::unique_lock<std::mutex> lock(request->mutex);
  while (!request->done) {
    if (cancel) {
      WorkToken canceled;
      canceled.status = WorkToken::Status::kCanceled;
      return canceled;  // the worker still answers the request, to nobody
    }
    request->done_cv.wait_for(lock, std::chrono::milliseconds(200));
  }
  return request->answer;
}

void Account::InvalidateToken(std::uint64_t generation) {
  if (generation) stale_generation_ = generation;
}

// On the worker: answers every waiting Token() with the access token (refreshed when needed).
void Account::AnswerTokens() {
  for (;;) {
    std::shared_ptr<TokenRequest> request;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (token_requests_.empty()) return;
      request = token_requests_.front();
      token_requests_.pop_front();
    }
    if (stale_generation_.load() == generation_ && generation_) {
      ZeroizeSecret(access_token_);  // GOG refused it: the next one is a fresh one
      access_expires_at_ = 0;
    }
    WorkToken answer;
    const bool had_session = !refresh_token_.empty();
    std::string token;
    if (AccessToken(&token)) {
      answer.status = WorkToken::Status::kOk;
      answer.token = token;
      answer.generation = generation_;
      answer.user_id = user_id_;
    } else {
      answer.status = had_session && !refresh_token_.empty() ? WorkToken::Status::kNetwork
                                                               : WorkToken::Status::kSignedOut;
    }
    ZeroizeSecret(token);
    std::lock_guard<std::mutex> lock(request->mutex);
    request->answer = answer;
    request->done = true;
    request->done_cv.notify_all();
  }
}

AccountView Account::View() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return view_;
}

void Account::Publish(const std::function<void(AccountView&)>& change) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    change(view_);
    ++view_.version;
  }
  if (options_.changed) options_.changed();
}

void Account::Log(const std::string& line) const {
  if (options_.log) options_.log("PWGOG " + line);
}

std::int64_t Account::Now() const {
  return options_.unix_seconds ? options_.unix_seconds() : static_cast<std::int64_t>(time(nullptr));
}

bool Account::Next(Command* command) {
  std::unique_lock<std::mutex> lock(mutex_);
  wake_.wait(lock, [this] { return stop_ || !commands_.empty(); });
  if (stop_) return false;
  *command = commands_.front();
  commands_.pop_front();
  return true;
}

void Account::Run() {
  mkdir(options_.dir.c_str(), 0755);
  Command command;
  while (Next(&command)) {
    switch (command) {
      case Command::kStart: Restore(); break;
      case Command::kExchange: Exchange(); break;
      case Command::kSignOut: DoSignOut(); break;
      case Command::kRefresh: LoadLibrary(); break;
      case Command::kToken: AnswerTokens(); break;
    }
  }
}

void Account::Forget(const std::string& message) {
  ClearSession(options_.dir);
  ZeroizeSecret(refresh_token_);
  ZeroizeSecret(access_token_);
  ZeroizeSecret(user_id_);
  ZeroizeSecret(username_);
  access_expires_at_ = 0;
  known_.clear();
  unlink((options_.dir + "/library.txt").c_str());
  Publish([&](AccountView& view) {
    view.state = AccountState::kSignedOut;
    view.username.clear();
    view.games.clear();
    view.loading = false;
    view.offline = false;
    view.message = message;
  });
}

void Account::SaveSessionNow() {
  SavedSession saved;
  saved.user_id = user_id_;
  saved.username = username_;
  saved.refresh_token = refresh_token_;
  const auto stored = SaveSession(options_.dir, saved);
  if (stored != SessionFileError::kNone) Log(std::string("session save=") + SessionFileErrorName(stored));
}

// Trades the refresh token for a new access token and a new refresh token, which is saved at once (GOG takes the old
// one back).
bool Account::Rotate() {
  auto result = pg::Refresh(transport_, refresh_token_, cancel_);
  Log(std::string("refresh result=") + TokenName(result.kind) + " status=" + std::to_string(result.status));
  if (result.kind == pg::TokenResult::Kind::kRejected) {
    result.tokens.Wipe();
    Forget("Your GOG sign-in has expired. Sign in again.");
    return false;
  }
  if (result.kind != pg::TokenResult::Kind::kOk) {
    result.tokens.Wipe();
    return false;
  }
  access_token_ = result.tokens.access_token;
  access_expires_at_ = Now() + result.tokens.expires_in;
  ++generation_;
  refresh_token_ = result.tokens.refresh_token;
  if (!result.tokens.user_id.empty()) user_id_ = result.tokens.user_id;
  result.tokens.Wipe();
  SaveSessionNow();
  return true;
}

bool Account::AccessToken(std::string* token) {
  if (refresh_token_.empty()) return false;
  if (access_token_.empty() || Now() + kTokenMarginSeconds >= access_expires_at_) {
    ZeroizeSecret(access_token_);
    if (!Rotate()) {
      if (!refresh_token_.empty())
        Publish([](AccountView& view) {
          view.offline = true;
          view.message = "GOG can't be reached. Your saved games are shown.";
        });
      return false;
    }
    Publish([&](AccountView& view) {
      view.offline = false;
      if (view.message.rfind("GOG can't be reached", 0) == 0) view.message.clear();
    });
  }
  *token = access_token_;
  return true;
}

void Account::Restore() {
  // the saved list first, so it shows while GOG is asked
  std::string text;
  std::vector<LibraryGame> saved_games;
  if (ReadText(options_.dir + "/library.txt", &text) && DecodeLibrary(text, &saved_games)) known_ = saved_games;
  SavedSession saved;
  const auto loaded = LoadSession(options_.dir, &saved);
  Log(std::string("session load=") + SessionFileErrorName(loaded));
  if (loaded != SessionFileError::kNone) {
    if (loaded != SessionFileError::kMissing) ClearSession(options_.dir);
    known_.clear();
    Publish([](AccountView& view) { view.state = AccountState::kSignedOut; });
    return;
  }
  refresh_token_ = saved.refresh_token;
  user_id_ = saved.user_id;
  username_ = saved.username;
  Publish([&](AccountView& view) {
    view.state = AccountState::kSignedIn;
    view.username = username_;
    view.games = Shown(known_);
    view.loading = true;
  });
  LoadLibrary();
}

void Account::Exchange() {
  std::string code;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    code.swap(pending_code_);
  }
  auto canceled = [&] {
    std::lock_guard<std::mutex> lock(mutex_);
    return stop_ || cancel_sign_in_;
  };
  // A code that didn't work leaves the sign-in page open for another (kWaiting); Back on the TV ends it.
  auto finish = [&](const std::string& message) {
    cancel_ = false;  // only the calls of this sign-in were canceled
    const bool again = !canceled();
    Publish([&](AccountView& view) {
      view.state = again ? AccountState::kWaiting : AccountState::kSignedOut;
      view.message = message;
    });
  };
  auto result = pg::Exchange(transport_, code, cancel_);
  ZeroizeSecret(code);
  Log(std::string("exchange result=") + TokenName(result.kind) + " status=" + std::to_string(result.status));
  if (canceled()) {
    result.tokens.Wipe();
    return finish("");
  }
  if (result.kind != pg::TokenResult::Kind::kOk) {
    result.tokens.Wipe();
    return finish(result.kind == pg::TokenResult::Kind::kRejected
                      ? "GOG refused that sign-in. Its address works once and for a few minutes: sign in on the phone again."
                  : result.kind == pg::TokenResult::Kind::kNetwork ? "GOG can't be reached. Try again."
                                                                   : "GOG's answer wasn't understood. Try again.");
  }
  auto user = pg::FetchUser(transport_, result.tokens.access_token, cancel_);
  Log(std::string("user result=") + std::to_string(static_cast<int>(user.kind)) + " status=" + std::to_string(user.status));
  if (canceled()) {
    result.tokens.Wipe();
    return finish("");
  }
  // GOG's name for the account is only shown: a sign-in without it still works
  access_token_ = result.tokens.access_token;
  access_expires_at_ = Now() + result.tokens.expires_in;
  ++generation_;
  refresh_token_ = result.tokens.refresh_token;
  user_id_ = result.tokens.user_id;
  username_ = user.kind == pg::UserResult::Kind::kOk ? user.username : "";
  result.tokens.Wipe();
  ZeroizeSecret(user.username);
  SavedSession saved;
  saved.user_id = user_id_;
  saved.username = username_;
  saved.refresh_token = refresh_token_;
  const auto stored = SaveSession(options_.dir, saved);
  Log(std::string("session save=") + SessionFileErrorName(stored));
  known_.clear();
  Publish([&](AccountView& view) {
    // a Circle pressed after the last canceled() check finds kSignedIn from here on (CancelSignIn holds the same
    // lock): drop it, or every later GOG call would fail at once until sign-out
    cancel_sign_in_ = false;
    if (!stop_) cancel_ = false;
    view.state = AccountState::kSignedIn;
    view.username = username_;
    view.message = stored == SessionFileError::kNone ? "" : "Signed in, but the sign-in couldn't be saved on the console.";
    view.games.clear();
    view.loading = true;
  });
  LoadLibrary();
}

void Account::DoSignOut() {
  Log("sign_out");  // GOG has no call that ends a session: the tokens are forgotten here
  Forget("");
}

void Account::SaveLibrary(const std::vector<LibraryGame>& items) {
  if (!WriteText(options_.dir + "/library.txt", EncodeLibrary(items))) Log("library save=failed");
}

void Account::LoadLibrary() {
  auto done = [&](const std::string& message) {
    Publish([&](AccountView& view) {
      view.loading = false;
      if (!message.empty()) view.message = message;
    });
  };
  std::string token;
  if (!AccessToken(&token)) return done("");
  auto owned = pg::FetchOwned(transport_, token, cancel_);
  ZeroizeSecret(token);
  Log(std::string("library owned=") + OwnedName(owned.kind) + " status=" + std::to_string(owned.status) +
      " count=" + std::to_string(owned.ids.size()));
  if (owned.kind == pg::OwnedResult::Kind::kRejected) {
    ZeroizeSecret(access_token_);  // the next call refreshes
    return done("GOG refused the library request. Refresh to try again.");
  }
  if (owned.kind != pg::OwnedResult::Kind::kOk) return done("GOG can't be reached. Your saved games are shown.");
  std::map<std::uint64_t, LibraryGame> before;
  for (auto& game : known_) before[game.product_id] = game;
  std::vector<LibraryGame> items;
  const std::int64_t now = Now();
  std::size_t fetched = 0, kept = 0, failed = 0, unanswered = 0, asked = 0;
  for (std::size_t i = 0; i < owned.ids.size(); ++i) {
    {
      // a sign-out asked meanwhile runs next, without waiting for the rest of the library
      std::lock_guard<std::mutex> lock(mutex_);
      if (stop_ || std::find(commands_.begin(), commands_.end(), Command::kSignOut) != commands_.end()) return;
    }
    // a game page or an install asking for a token doesn't wait for the whole library either
    AnswerTokens();
    const std::uint64_t id = owned.ids[i];
    const auto old = before.find(id);
    const bool fresh = old != before.end() && now >= old->second.fetched_at &&
                       now - old->second.fetched_at < kProductRefreshSeconds;
    if (fresh) {
      items.push_back(old->second);
      ++kept;
    } else {
      ++asked;
      const std::string etag = old != before.end() ? old->second.etag : "";
      auto product = pg::FetchProduct(transport_, id, etag, cancel_);
      unanswered = product.status == 0 ? unanswered + 1 : 0;
      if (product.kind == pg::ProductResult::Kind::kModified) {
        const auto info = pg::ParseProduct(product.body, id);
        LibraryGame game;
        game.product_id = id;
        game.title = info.title;
        game.developer = info.developer;
        if (IsGogImageUrl(info.cover)) game.cover_url = info.cover;
        if (IsGogImageUrl(info.hero)) game.hero_url = info.hero;
        game.etag = pg::UsableEtag(product.etag) ? product.etag : "";
        game.fetched_at = now;
        game.hidden = info.kind != pg::ProductInfo::Kind::kGame;
        items.push_back(std::move(game));
        ++fetched;
      } else if (product.kind == pg::ProductResult::Kind::kNotModified && old != before.end()) {
        LibraryGame game = old->second;
        game.fetched_at = now;
        items.push_back(std::move(game));
        ++kept;
      } else if (product.kind == pg::ProductResult::Kind::kMissing) {
        LibraryGame game;  // no database entry: nothing to list, and not asked again for a while
        game.product_id = id;
        game.title = "-";
        game.fetched_at = now;
        game.hidden = true;
        items.push_back(std::move(game));
      } else {
        ++failed;
        if (old != before.end()) items.push_back(old->second);
        if (unanswered >= kMaxUnanswered) break;
      }
    }
    // the first read shows games as they arrive; a later one keeps the saved list until it is done (a part of it
    // would hide the games not reached yet)
    if (before.empty() && (i + 1) % kProductBatch == 0) {
      auto shown = Shown(items);
      Publish([&](AccountView& view) { view.games = std::move(shown); });
    }
  }
  Log("library owned=" + std::to_string(owned.ids.size()) + " asked=" + std::to_string(asked) +
      " fetched=" + std::to_string(fetched) + " kept=" + std::to_string(kept) + " failed=" + std::to_string(failed));
  // a read cut short keeps the saved games it didn't reach
  if (failed && unanswered >= kMaxUnanswered) {
    for (const auto& entry : before) {
      const std::uint64_t id = entry.first;
      if (std::none_of(items.begin(), items.end(), [&](const LibraryGame& g) { return g.product_id == id; }))
        items.push_back(entry.second);
    }
  }
  known_ = items;
  SaveLibrary(known_);
  auto shown = Shown(known_);
  Publish([&](AccountView& view) {
    view.games = std::move(shown);
    view.loading = false;
    if (failed) view.message = "Some games' details couldn't be read. Refresh to try again.";
    else if (view.message.rfind("Some games", 0) == 0 || view.message.rfind("GOG", 0) == 0) view.message.clear();
  });
}

}  // namespace orbisdesk::gog
