// SPDX-License-Identifier: GPL-3.0-or-later
// GOG's sign-in from a phone (gog_signin.h). The two routes follow Playden's web service (playden-ps5 9658855
// src/web/service.cpp, GPL-3.0-or-later): GET /gog serves the page with GOG's login address filled in, and
// POST /api/gog/sign-in takes {"token","address"} with the X-Playden-Action: gog-sign-in header.
#include "gog_signin.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

#include "gog/auth.h"
#include "platform/secret.h"
#include "steam/backend/json.h"
#include "web/gog_relay.h"
#include "web/http.h"
#include "web/router.h"
#include "web/server.h"

namespace orbisdesk::gog {
namespace {

namespace web = playden::web;
namespace json = playden::steam::json;
using playden::platform::ZeroizeSecret;

// tools/build-steam-hosted.py makes it from native/gog/playden/web/page/gog.html: constexpr char kGogPage[]
#include "web/gog_page.inc"

constexpr std::size_t kMaxSignInBody = 4096;  // {"token":…,"address":…}: a few hundred bytes in practice
constexpr char kAuthPlaceholder[] = "%%GOG_AUTH_URL%%";
// How long a post waits for the account to trade its code (the token call, then the user call: 20 s each at most).
constexpr auto kExchangeWait = std::chrono::seconds(50);
const std::vector<std::pair<std::string, std::string>> kNoStore = {{"Cache-Control", "no-store"}};

std::string AttributeEscaped(std::string_view text) {
  std::string out;
  for (const char c : text) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '"': out += "&quot;"; break;
      case '\'': out += "&#39;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      default: out += c;
    }
  }
  return out;
}

// Overwrites every string a parsed body held (the pasted address and the token) before it is freed.
void WipeStrings(const json::Value& value) {
  if (value.is_string()) ZeroizeSecret(const_cast<std::string&>(value.text()));
  for (const auto& item : value.array()) WipeStrings(item);
  for (const auto& entry : value.object()) WipeStrings(entry.second);
}

// Waits for the account to finish trading the code SubmitCode took.
web::GogExchangeAnswer AwaitExchange(Account& account) {
  const auto deadline = std::chrono::steady_clock::now() + kExchangeWait;
  for (;;) {
    const auto view = account.View();
    if (view.state == AccountState::kSignedIn) return {web::GogExchangeAnswer::Kind::kSignedIn, view.username};
    if (view.state == AccountState::kWaiting) return {web::GogExchangeAnswer::Kind::kFailed, ""};
    if (view.state != AccountState::kExchanging) return {web::GogExchangeAnswer::Kind::kStale, ""};
    if (std::chrono::steady_clock::now() >= deadline) return {web::GogExchangeAnswer::Kind::kTimeout, ""};
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
}

}  // namespace

std::string LocalAddress() {
  // a UDP socket "connected" to a public address sends nothing, but takes the address its route would use
  const int fd = socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0) return "";
  sockaddr_in remote{};
  remote.sin_family = AF_INET;
  remote.sin_port = htons(53);
  remote.sin_addr.s_addr = htonl(0x08080808);
  sockaddr_in local{};
  socklen_t size = sizeof(local);
  const bool ok = connect(fd, reinterpret_cast<sockaddr*>(&remote), sizeof(remote)) == 0 &&
                  getsockname(fd, reinterpret_cast<sockaddr*>(&local), &size) == 0 && local.sin_addr.s_addr != 0;
  close(fd);
  if (!ok) return "";
  char text[INET_ADDRSTRLEN] = {};
  return inet_ntop(AF_INET, &local.sin_addr, text, sizeof(text)) ? text : "";
}

struct SignInPage::State {
  Account& account;
  std::function<void(const std::string&)> log;
  std::unique_ptr<web::GogRelay> relay;
  web::Router router;
  web::Server server;
  std::string address;
  std::uint64_t request = 0;
  mutable std::mutex mutex;
  bool open = false;

  State(Account& a, std::function<void(const std::string&)> l) : account(a), log(std::move(l)) {}
  void Log(const std::string& line) const {
    if (log) log("PWGOG " + line);
  }
};

SignInPage::SignInPage(Account& account, std::function<void(const std::string&)> log)
    : state_(std::make_unique<State>(account, std::move(log))) {
  auto& state = *state_;
  web::GogRelayConfig config;
  config.parse_code = [](std::string_view paste) { return playden::gog::CodeFromPaste(paste); };
  config.exchange = [&state](std::string code, std::uint64_t) {
    const bool taken = state.account.SubmitCode(code);
    ZeroizeSecret(code);
    if (!taken) return web::GogExchangeAnswer{web::GogExchangeAnswer::Kind::kStale, ""};
    return AwaitExchange(state.account);
  };
  config.log = [&state](const std::string& line) { state.Log(line); };
  state.relay = std::make_unique<web::GogRelay>(std::move(config));
  state.router.Exact("/gog", [](const web::Request&, const std::string&, web::Response& response) {
    std::string text(kGogPage);
    if (const auto at = text.find(kAuthPlaceholder); at != std::string::npos)
      text.replace(at, std::strlen(kAuthPlaceholder), AttributeEscaped(playden::gog::AuthorizeUrl()));
    response.Send(200, "text/html; charset=utf-8", text,
                  {{"Cache-Control", "no-store"}, {"Referrer-Policy", "no-referrer"}});
  });
  state.router.Post("/api/gog/sign-in", [&state](const web::Request& request, const std::string&,
                                                  web::Response& response) {
    if (web::HeaderValue(request, "x-playden-action") != std::optional<std::string>("gog-sign-in"))
      return web::SendError(response, 403, "Send X-Playden-Action: gog-sign-in to sign in to GOG.");
    if (!request.content_length) return web::SendError(response, 411, "Send the body's length.");
    if (*request.content_length > kMaxSignInBody) return web::SendError(response, 413, "The request is larger than 4 KB.");
    if (!request.read_body) return web::SendError(response, 400, "No body.");
    std::string body(static_cast<std::size_t>(*request.content_length), '\0');
    std::size_t done = 0;
    while (done < body.size()) {
      const auto count = request.read_body(body.data() + done, body.size() - done);
      if (count <= 0) {
        ZeroizeSecret(body);
        return web::SendError(response, 400, "The request didn't arrive whole.");
      }
      done += static_cast<std::size_t>(count);
    }
    json::Limits limits;
    limits.max_bytes = kMaxSignInBody;
    limits.max_depth = 4;
    limits.max_values = 16;
    limits.max_string_bytes = kMaxSignInBody;
    const auto parsed = json::Parse(body, limits);
    ZeroizeSecret(body);
    std::string token, address;
    if (parsed && parsed->is_object()) {
      const auto* token_value = parsed->Find("token");
      const auto* address_value = parsed->Find("address");
      if (token_value && token_value->is_string() && address_value && address_value->is_string()) {
        token = token_value->text();
        address = address_value->text();
      }
    }
    if (parsed) WipeStrings(*parsed);
    if (token.empty() || address.empty()) {
      ZeroizeSecret(token);
      ZeroizeSecret(address);
      return web::SendError(response, 400, "Send the sign-in token and the address.");
    }
    auto answer = state.relay->Submit(token, address, request.client);
    ZeroizeSecret(token);
    ZeroizeSecret(address);
    response.Send(answer.status, "application/json", answer.body, kNoStore);
    ZeroizeSecret(answer.body);
    if (answer.token) ZeroizeSecret(*answer.token);
  });
}

SignInPage::~SignInPage() { Close(); }

bool SignInPage::Open(std::string* why) {
  Close();
  auto& state = *state_;
  state.address = LocalAddress();
  if (state.address.empty()) {
    *why = "The console isn't on a network. Connect it, then try again.";
    state.Log("signin page result=no_address");
    return false;
  }
  web::ServerOptions options;
  options.workers = 2;
  options.log = [&state](const std::string& line) { state.Log("web " + line); };
  std::string error;
  if (!state.server.Start(options, [&state](const web::Request& request, web::Response& response) {
        state.router.Handle(request, response);
      }, &error)) {
    *why = "The sign-in page couldn't start on the console. Try again.";
    state.Log("signin page result=listen_failed");
    return false;
  }
  if (!state.relay->Open(++state.request)) {
    state.server.Stop();
    *why = "The sign-in page couldn't start on the console. Try again.";
    state.Log("signin page result=no_token");
    return false;
  }
  std::lock_guard<std::mutex> lock(state.mutex);
  state.open = true;
  state.Log("signin page result=open port=" + std::to_string(state.server.port()));
  return true;
}

void SignInPage::Close() {
  auto& state = *state_;
  {
    std::lock_guard<std::mutex> lock(state.mutex);
    if (!state.open) return;
    state.open = false;
  }
  state.relay->Close();
  state.server.Stop();
  state.Log("signin page result=closed");
}

bool SignInPage::open() const {
  std::lock_guard<std::mutex> lock(state_->mutex);
  return state_->open;
}

std::string SignInPage::Url() const {
  if (!open()) return "";
  auto token = state_->relay->Token();
  if (!token) return "";
  std::string url = "http://" + state_->address + ":" + std::to_string(state_->server.port()) + "/gog#" + *token;
  ZeroizeSecret(*token);
  return url;
}

bool SignInPage::Ended() const { return open() && (state_->relay->Expired() || state_->relay->Ended()); }

}  // namespace orbisdesk::gog
