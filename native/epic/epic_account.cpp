// SPDX-License-Identifier: GPL-3.0-or-later
// The Epic account worker (epic_account.h).
#include "epic_account.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <map>
#include <utility>

#include "epic/auth.h"
#include "epic_session.h"
#include "platform/secret.h"

namespace orbisdesk::epic {
namespace {

namespace pe = playden::epic;
using playden::platform::ZeroizeSecret;

constexpr std::int64_t kTokenMarginSeconds = 300;
constexpr std::size_t kMaxLibraryFile = 4 * 1024 * 1024;
constexpr std::size_t kCatalogBatch = 8;  // games published at a time while catalog entries arrive
constexpr std::size_t kMaxUnanswered = 5;  // catalog requests without any answer before the read stops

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
    return la != lb ? la < lb : a.catalog_item_id < b.catalog_item_id;
  });
  return out;
}

const char* PollName(pe::DevicePollResult::Kind kind) {
  switch (kind) {
    case pe::DevicePollResult::Kind::kPending: return "pending";
    case pe::DevicePollResult::Kind::kSignedIn: return "signed_in";
    case pe::DevicePollResult::Kind::kCorrectiveAction: return "corrective_action";
    case pe::DevicePollResult::Kind::kExpired: return "expired";
    case pe::DevicePollResult::Kind::kNetwork: return "network";
    case pe::DevicePollResult::Kind::kProtocol: return "protocol";
  }
  return "unknown";
}

const char* TokenName(pe::TokenResult::Kind kind) {
  switch (kind) {
    case pe::TokenResult::Kind::kOk: return "ok";
    case pe::TokenResult::Kind::kNetwork: return "network";
    case pe::TokenResult::Kind::kRejected: return "rejected";
    case pe::TokenResult::Kind::kCorrectiveAction: return "corrective_action";
    case pe::TokenResult::Kind::kProtocol: return "protocol";
  }
  return "unknown";
}

const char* ApiName(pe::ApiStatus status) {
  switch (status) {
    case pe::ApiStatus::kOk: return "ok";
    case pe::ApiStatus::kNotFound: return "not_found";
    case pe::ApiStatus::kUnauthorized: return "unauthorized";
    case pe::ApiStatus::kNetwork: return "network";
    case pe::ApiStatus::kProtocol: return "protocol";
  }
  return "unknown";
}

}  // namespace

Account::Account(Options options) : options_(std::move(options)), config_(pe::ClientConfig::Default()) {
  transport_ = options_.transport;
}

WorkToken::~WorkToken() {
  ZeroizeSecret(token);
  ZeroizeSecret(account_id);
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
  ZeroizeSecret(refresh_token_);
  ZeroizeSecret(access_token_);
  ZeroizeSecret(account_id_);
  ZeroizeSecret(display_name_);
  config_.Wipe();
}

void Account::Start() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (worker_.joinable()) return;
  commands_.push_back(Command::kStart);
  worker_ = std::thread([this] { Run(); });
}

void Account::SignIn() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (view_.state != AccountState::kSignedOut) return;
    cancel_sign_in_ = false;
    cancel_ = false;
    view_.state = AccountState::kAsking;
    view_.message.clear();
    view_.fix_url.clear();
    ++view_.version;
    commands_.push_back(Command::kSignIn);
  }
  wake_.notify_all();
}

void Account::CancelSignIn() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (view_.state != AccountState::kAsking && view_.state != AccountState::kCode) return;
    cancel_sign_in_ = true;
    cancel_ = true;
  }
  wake_.notify_all();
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
      ZeroizeSecret(access_token_);  // Epic refused it: the next one is a fresh one
      access_expires_at_ = 0;
    }
    WorkToken answer;
    const bool had_session = !refresh_token_.empty();
    std::string token;
    if (AccessToken(&token)) {
      answer.status = WorkToken::Status::kOk;
      answer.token = token;
      answer.generation = generation_;
      answer.account_id = account_id_;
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
  if (options_.log) options_.log("PWEPIC " + line);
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
      case Command::kSignIn: DeviceSignIn(); break;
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
  ZeroizeSecret(account_id_);
  ZeroizeSecret(display_name_);
  refresh_expires_at_ = access_expires_at_ = 0;
  known_.clear();
  unlink((options_.dir + "/library.txt").c_str());
  Publish([&](AccountView& view) {
    view.state = AccountState::kSignedOut;
    view.display_name.clear();
    view.games.clear();
    view.loading = false;
    view.offline = false;
    view.message = message;
  });
}

// Trades the refresh token for a new access token and a rotated refresh token, which is saved at once.
bool Account::Rotate(const std::string& refresh_token) {
  auto result = pe::RefreshLauncherSession(transport_, config_, refresh_token, cancel_);
  Log(std::string("refresh result=") + TokenName(result.kind) + " status=" + std::to_string(result.status));
  if (result.kind == pe::TokenResult::Kind::kRejected || result.kind == pe::TokenResult::Kind::kCorrectiveAction) {
    Forget(result.kind == pe::TokenResult::Kind::kCorrectiveAction
               ? "Epic needs you to accept its updated terms at epicgames.com. Then sign in again."
               : "Your Epic sign-in has expired. Sign in again.");
    return false;
  }
  if (result.kind != pe::TokenResult::Kind::kOk) return false;
  const std::int64_t now = Now();
  access_token_ = result.tokens.access_token;
  access_expires_at_ = now + result.tokens.expires_in;
  ++generation_;
  refresh_token_ = result.tokens.refresh_token;
  refresh_expires_at_ = now + result.tokens.refresh_expires;
  if (!result.tokens.account_id.empty()) account_id_ = result.tokens.account_id;
  if (!result.tokens.display_name.empty()) display_name_ = result.tokens.display_name;
  SavedSession saved;
  saved.account_id = account_id_;
  saved.display_name = display_name_;
  saved.refresh_token = refresh_token_;
  saved.refresh_expires_at = refresh_expires_at_;
  const auto stored = SaveSession(options_.dir, saved);
  if (stored != SessionFileError::kNone) Log(std::string("session save=") + SessionFileErrorName(stored));
  return true;
}

bool Account::AccessToken(std::string* token) {
  if (refresh_token_.empty()) return false;
  if (access_token_.empty() || Now() + kTokenMarginSeconds >= access_expires_at_) {
    ZeroizeSecret(access_token_);
    std::string copy = refresh_token_;
    const bool rotated = Rotate(copy);
    ZeroizeSecret(copy);
    if (!rotated) {
      if (!refresh_token_.empty())
        Publish([](AccountView& view) {
          view.offline = true;
          view.message = "Epic can't be reached. Your saved games are shown.";
        });
      return false;
    }
    Publish([&](AccountView& view) {
      view.offline = false;
      view.display_name = display_name_;
      if (view.message.rfind("Epic can't be reached", 0) == 0) view.message.clear();
    });
  }
  *token = access_token_;
  return true;
}

void Account::Restore() {
  // the saved list first, so it shows while Epic is asked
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
  refresh_expires_at_ = saved.refresh_expires_at;
  account_id_ = saved.account_id;
  display_name_ = saved.display_name;
  Publish([&](AccountView& view) {
    view.state = AccountState::kSignedIn;
    view.display_name = display_name_;
    view.games = Shown(known_);
    view.loading = true;
  });
  LoadLibrary();
}

void Account::DeviceSignIn() {
  auto finish = [&](const std::string& message, const std::string& fix_url = std::string()) {
    cancel_ = false;  // only the calls of this sign-in were canceled
    Publish([&](AccountView& view) {
      view.state = AccountState::kSignedOut;
      view.user_code.clear();
      view.verify_url.clear();
      view.message = message;
      view.fix_url = fix_url;
    });
  };
  auto canceled = [&] {
    std::lock_guard<std::mutex> lock(mutex_);
    return stop_ || cancel_sign_in_;
  };
  auto start = pe::StartDeviceAuthorization(transport_, config_, cancel_);
  Log("device start result=" + std::to_string(static_cast<int>(start.kind)) + " status=" + std::to_string(start.status));
  if (canceled()) return finish("");
  if (start.kind != pe::DeviceStartResult::Kind::kOk) return finish("Epic can't be reached. Try again.");
  const std::string device_code = start.authorization.device_code;
  const std::string url = start.authorization.verification_uri_complete.empty()
                              ? start.authorization.verification_uri
                              : start.authorization.verification_uri_complete;
  Publish([&](AccountView& view) {
    view.state = AccountState::kCode;
    view.user_code = start.authorization.user_code;
    view.verify_url = url;
  });
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(start.authorization.expires_in);
  std::uint32_t interval = std::max<std::uint32_t>(start.authorization.interval, options_.min_poll_seconds);
  std::string code_copy = device_code;
  for (;;) {
    {
      std::unique_lock<std::mutex> lock(mutex_);
      wake_.wait_for(lock, std::chrono::seconds(interval), [this] { return stop_ || cancel_sign_in_; });
    }
    if (canceled()) {
      ZeroizeSecret(code_copy);
      return finish("");
    }
    if (std::chrono::steady_clock::now() >= deadline) {
      ZeroizeSecret(code_copy);
      return finish("The code expired. Sign in again for a new one.");
    }
    auto poll = pe::PollDeviceAuthorization(transport_, config_, code_copy, cancel_);
    if (poll.kind != pe::DevicePollResult::Kind::kPending)
      Log(std::string("device poll result=") + PollName(poll.kind) + " status=" + std::to_string(poll.status));
    if (canceled()) {
      ZeroizeSecret(code_copy);
      return finish("");
    }
    switch (poll.kind) {
      case pe::DevicePollResult::Kind::kPending: continue;
      case pe::DevicePollResult::Kind::kNetwork:
        interval = std::min<std::uint32_t>(std::max<std::uint32_t>(interval, 1) * 2, 30);
        continue;
      case pe::DevicePollResult::Kind::kCorrectiveAction: {
        ZeroizeSecret(code_copy);
        // the page's address only: its query can hold the correction's token
        const std::string& fix = poll.continuation_url;
        Log("device corrective action=" + (poll.corrective_action.empty() ? std::string("unnamed") : poll.corrective_action) +
            " page=" + fix.substr(0, fix.find_first_of("?#")));
        return finish("Epic needs you to accept something on your account first" +
                          (poll.corrective_action.empty() ? std::string() : " (" + poll.corrective_action + ")") +
                          ". Scan the code with your phone, accept it on Epic's page, then sign in again.",
                      fix);
      }
      case pe::DevicePollResult::Kind::kExpired:
        ZeroizeSecret(code_copy);
        return finish("The code expired or was refused. Sign in again for a new one.");
      case pe::DevicePollResult::Kind::kProtocol:
        ZeroizeSecret(code_copy);
        return finish("Epic's answer wasn't understood. Try again.");
      case pe::DevicePollResult::Kind::kSignedIn: break;
    }
    ZeroizeSecret(code_copy);
    const std::int64_t now = Now();
    access_token_ = poll.tokens.access_token;
    access_expires_at_ = now + poll.tokens.expires_in;
    ++generation_;
    refresh_token_ = poll.tokens.refresh_token;
    refresh_expires_at_ = now + poll.tokens.refresh_expires;
    account_id_ = poll.tokens.account_id;
    display_name_ = poll.tokens.display_name;
    SavedSession saved;
    saved.account_id = account_id_;
    saved.display_name = display_name_;
    saved.refresh_token = refresh_token_;
    saved.refresh_expires_at = refresh_expires_at_;
    const auto stored = SaveSession(options_.dir, saved);
    Log(std::string("session save=") + SessionFileErrorName(stored));
    known_.clear();
    Publish([&](AccountView& view) {
      // a Circle pressed after the last canceled() check finds kSignedIn from here on (CancelSignIn holds the
      // same lock): drop it, or every later Epic call would fail at once until sign-out
      cancel_sign_in_ = false;
      if (!stop_) cancel_ = false;
      view.state = AccountState::kSignedIn;
      view.user_code.clear();
      view.verify_url.clear();
      view.display_name = display_name_;
      view.message = stored == SessionFileError::kNone ? "" : "Signed in, but the sign-in couldn't be saved on the console.";
      view.games.clear();
      view.loading = true;
    });
    LoadLibrary();
    return;
  }
}

void Account::DoSignOut() {
  if (!access_token_.empty()) pe::KillSession(transport_, config_, access_token_, cancel_);
  Log("sign_out");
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
  auto assets = pe::FetchWindowsAssets(transport_, config_, token, cancel_);
  pe::LibraryRecordsResult records;
  if (assets.status == pe::ApiStatus::kOk) records = pe::FetchLibraryRecords(transport_, config_, token, cancel_);
  Log(std::string("library assets=") + ApiName(assets.status) + " count=" + std::to_string(assets.assets.size()) +
      " records=" + ApiName(records.status) + " count=" + std::to_string(records.records.size()));
  if (assets.status == pe::ApiStatus::kUnauthorized || records.status == pe::ApiStatus::kUnauthorized) {
    ZeroizeSecret(access_token_);  // the next call refreshes
    ZeroizeSecret(token);
    return done("Epic refused the library request. Refresh to try again.");
  }
  if (assets.status != pe::ApiStatus::kOk || records.status != pe::ApiStatus::kOk) {
    ZeroizeSecret(token);
    return done("Epic can't be reached. Your saved games are shown.");
  }
  const auto selected = SelectGameAssets(assets.assets, records.records);
  std::map<std::string, LibraryGame> before;
  for (auto& game : known_) before[game.catalog_item_id] = game;
  std::vector<LibraryGame> items;
  const std::int64_t now = Now();
  std::size_t fetched = 0, kept = 0, failed = 0, unanswered = 0, asked = 0;
  for (std::size_t i = 0; i < selected.size(); ++i) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (stop_) return;
    }
    const auto& asset = selected[i];
    const auto old = before.find(asset.catalog_item_id);
    const bool fresh = old != before.end() && now >= old->second.fetched_at &&
                       now - old->second.fetched_at < kCatalogRefreshSeconds;
    if (fresh) {
      items.push_back(old->second);
      ++kept;
    } else {
      ++asked;
      auto catalog = pe::FetchCatalogItem(transport_, config_, asset.namespace_id, asset.catalog_item_id, token, "US",
                                          "en-US", cancel_);
      unanswered = catalog.http_status == 0 ? unanswered + 1 : 0;
      if (catalog.status == pe::ApiStatus::kOk) {
        LibraryGame game;
        game.catalog_item_id = asset.catalog_item_id;
        game.namespace_id = asset.namespace_id;
        game.app_name = asset.app_name;
        game.title = catalog.item.title.empty() ? asset.app_name : catalog.item.title;
        game.cover_url = catalog.item.cover_url;
        game.hero_url = catalog.item.hero_url;
        game.fetched_at = now;
        if (catalog.item.namespace_id.empty()) catalog.item.namespace_id = asset.namespace_id;
        game.hidden = !IsVisibleGame(catalog.item);
        items.push_back(std::move(game));
        ++fetched;
      } else if (catalog.status == pe::ApiStatus::kNotFound) {
        // no catalog entry: nothing to list
      } else {
        ++failed;
        if (old != before.end()) items.push_back(old->second);
        if (unanswered >= kMaxUnanswered) break;
      }
    }
    // the first read shows games as they arrive; a later one keeps the saved list until it is done (a part of it
    // would hide the games not reached yet)
    if (before.empty() && (i + 1) % kCatalogBatch == 0) {
      auto shown = Shown(items);
      Publish([&](AccountView& view) { view.games = std::move(shown); });
    }
  }
  ZeroizeSecret(token);
  Log("library selected=" + std::to_string(selected.size()) + " asked=" + std::to_string(asked) +
      " fetched=" + std::to_string(fetched) + " kept=" + std::to_string(kept) + " failed=" + std::to_string(failed));
  // a read cut short keeps the saved games it didn't reach
  if (failed && unanswered >= kMaxUnanswered) {
    for (const auto& entry : before) {
      const std::string& id = entry.first;
      if (std::none_of(items.begin(), items.end(), [&](const LibraryGame& g) { return g.catalog_item_id == id; }))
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
    else if (view.message.rfind("Some games", 0) == 0 || view.message.rfind("Epic", 0) == 0) view.message.clear();
  });
}

}  // namespace orbisdesk::epic
