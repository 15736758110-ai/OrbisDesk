// SPDX-License-Identifier: GPL-3.0-or-later
// The Steam client title (ORBS00001) from S4 on (docs/STEAM_S4.md): S3's sign-in, then the user's
// library as a list to install from. native/steam/steam_s3.cpp stays as S3 was accepted.
// The user signs in on the console, scanning the code with the Steam app on their phone, or (SQUARE on
// the QR screen) with the account name and password typed on the on-screen keyboard: the password goes
// to Steam encrypted with Steam's key and is wiped at once; it is never saved or logged. Steps, each
// logged as a PWSTEAM line:
//   1. clock, CA bundle and the network (as S2);
//   2. the screen and the pad (native/steam/steam_ui.c);
//   3. once per console, a notice that this is an unofficial client the user accepts with X;
//   4. a saved session (native/steam/steam_session.cpp) is restored: kept as is while its access
//      token lasts, renewed through the CM otherwise; a revoked one is deleted;
//   5. without one, Playden's AuthClient signs in by QR code, or by account name and password with
//      Steam Guard's approval or code (IAuthenticationService); the session is saved sealed, by the
//      user's choice ("stay signed in");
//   6. the owned games (GetOwnedGames), the account's licenses (CM) and the PICS app info of each game.
//      The list goes to a file of its own, never to the log;
//   7. the games with Windows content as a list (up and down, X installs, O exits, triangle signs out);
//      an install (native/steam/steam_install.cpp) shows its plan, waits for X, then its progress
//      (O pauses it) and its outcome.
// The log carries event names, counts and Steam's error codes only: no account name, Steam ID,
// token, sign-in link or game. A line holding any of this run's secrets is withheld whole.
// Host: steam_client; buttons from stdin ("x", "o", "t", "u", "d").
#include <errno.h>
#include <ctype.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>

#include <strings.h>
#include <dirent.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <functional>
#include <thread>
#include <vector>

#include <mbedtls/x509_crt.h>
#include <mbedtls/sha256.h>

#include "../hw_install_key.h"  // issue 386: steam_layouts.inc.cpp names an install of a shared launcher
#include "steam/backend/app_info.h"
#include "steam/backend/auth_client.h"
#include "steam/backend/cloud_sync.h"
#include "steam/backend/cm_client.h"
#include "steam/backend/family_groups.h"
#include "steam/backend/http_client.h"
#include "steam/backend/json.h"
#include "steam/backend/library_client.h"
#include "steam/backend/native_network.h"
#include "steam/backend/ws_client.h"
#include "steam_install.h"
#include "../../platform/ps4/pw_trace.h"  // alpha-1: the trace switch (weak: on when not linked into OrbisDesk)
#include "steam_session.h"
#include "steam_emu.h"
#include "steam_shortcut.h"
#include "steam_known_games.h"
#include "steam_storage.h"
#include "steam_nonsteam.h"
#include "steam_bp.h"
#include "steam_family_library.h"
#include "steam_covers.h"
#include "steam_draw.h"
#include "steam_ui.h"
#include "steam_valve_client.h"
#include "steam_valve_host.h"
#include "rockstar_support.h"
#include "runtime/phone_relay.h"
#include "runtime/publisher_stage.h"

#if defined(STEAM_UI_HOSTED)
// Inside OrbisDesk's title: the same data as the standalone title (session, library, games), the CA
// bundle and gbe_fork's DLLs from the Wine prefix (C:\orbis\steam), which the title's upload carries.
#include <orbis/libkernel.h>
#define STEAM_LOG "/data/orbisdesk/steam-client.txt"
#define STEAM_LOG_PREVIOUS "/data/orbisdesk/steam-client.prev.txt"
#define CA_BUNDLE "/data/wine-prefix/drive_c/orbis/steam/cacert.pem"
#define DATA_DIR "/data/orbisdesk/steam"
#define LIBRARY_FILE "/data/orbisdesk/steam-library.txt"
#define GAMES_DIR "/data/orbisdesk/steam-games"
// The Epic Games Store (native/epic): only inside OrbisDesk, where its games can be added to the library
#define EPIC_STORE 1
#define EPIC_DIR "/data/orbisdesk/epic"
// GOG (native/gog): the same, beside Epic
#define GOG_STORE 1
#define GOG_DIR "/data/orbisdesk/gog"
#elif !defined(STEAM_HOST)
#include <orbis/Sysmodule.h>
#include <orbis/libkernel.h>
#include "../../platform/ps4/pw_brand.h"
#define STEAM_LOG "/data/orbisdesk/steam-client.txt"
#define STEAM_LOG_PREVIOUS "/data/orbisdesk/steam-client.prev.txt"
#define CA_BUNDLE "/app0/assets/misc/cacert.pem"
#define DATA_DIR "/data/orbisdesk/steam"
#define LIBRARY_FILE "/data/orbisdesk/steam-library.txt"
#define GAMES_DIR "/data/orbisdesk/steam-games"
#else
#ifdef ORBISDESK_EPIC  // host checks of the Epic glue
#define EPIC_STORE 1
#define EPIC_DIR "epic-data"
#endif
#ifdef ORBISDESK_GOG  // host checks of the GOG glue
#define GOG_STORE 1
#define GOG_DIR "gog-data"
#endif
#define STEAM_LOG "steam-client.txt"
#define STEAM_LOG_PREVIOUS "steam-client.prev.txt"
#define CA_BUNDLE "cacert.pem"
#define DATA_DIR "steam-data"
#define LIBRARY_FILE "steam-library.txt"
#define GAMES_DIR "steam-games"
#endif
#ifdef STEAM_UI_HOSTED
#define CLIENT_VERSION "hosted"
#else
#define CLIENT_VERSION "S4"
#endif
#ifdef EPIC_STORE
#include "epic_account.h"
#include "epic_install.h"
#include "epic_launch.h"
#include "epic_details.h"
#include "platform/secret.h"
#endif
#ifdef GOG_STORE
#include "gog_account.h"
#include "gog_details.h"
#include "gog_install.h"
#include "gog_redist.h"
#include "gog_signin.h"
#include "platform/secret.h"
#endif

namespace steam = playden::steam;
namespace {

int log_fd = -1;
std::mutex secrets_mutex;
std::vector<std::string> secrets;  // this run's account name and tokens: no log line may hold them
constexpr char kValveClientFolder[] = "/data/orbisdesk/steam-client/client";

void Secret(const std::string& value) {
  if (value.size() < 3) return;
  std::lock_guard<std::mutex> lock(secrets_mutex);
  secrets.push_back(value);
}

void ForgetSecrets() {
  std::lock_guard<std::mutex> lock(secrets_mutex);
  for (auto& value : secrets) steam::ZeroizeSecret(value);
  secrets.clear();
}

// Diagnostic lines (navigation, timings, counts): only with OrbisDesk's traces (platform/ps4/pw_trace.h).
// Actions, outcomes and failures keep note().
#define trace_note(...) \
  do { \
    if (pw_trace_on()) note(__VA_ARGS__); \
  } while (0)

void note(const char* format, ...) {
  char line[1024];
  va_list ap;
  va_start(ap, format);
  int n = vsnprintf(line, sizeof(line) - 1, format, ap);
  va_end(ap);
  if (n < 0) return;
  if (n > static_cast<int>(sizeof(line)) - 2) n = sizeof(line) - 2;
  line[n] = 0;
  {
    std::lock_guard<std::mutex> lock(secrets_mutex);
    for (const auto& value : secrets)
      if (strstr(line, value.c_str())) {
        n = snprintf(line, sizeof(line), "PWSTEAM line withheld: it held account data");
        break;
      }
  }
  line[n++] = '\n';
  line[n] = 0;
#ifdef STEAM_HOST
  fputs(line, stdout);
  fflush(stdout);
#else
  sceKernelDebugOutText(0, line);
#endif
  if (log_fd >= 0) {
    write(log_fd, line, static_cast<size_t>(n));
    // alpha-1: every line reaches storage before the next step, except the install's periodic progress
    // without traces (pw_trace.h): it repeats while chunks are written, and write() alone survives a crash
    static const char progress[] = "PWSTEAM install progress ";
    if (pw_trace_on() || strncmp(line, progress, sizeof(progress) - 1)) fsync(log_fd);
  }
}

bool ReadAll(const std::string& path, std::string* out, int* error) {
  const int fd = open(path.c_str(), O_RDONLY);
  if (fd < 0) {
    *error = errno;
    return false;
  }
  // on the heap: callers include threads with a small stack (Big Picture's download thread reads the ColdClient
  // settings here after an install, in FinishInstall)
  std::vector<char> buffer(65536);
  for (;;) {
    const ssize_t got = read(fd, buffer.data(), buffer.size());
    if (got < 0 && errno == EINTR) continue;
    if (got < 0) {
      *error = errno;
      close(fd);
      return false;
    }
    if (got == 0) break;
    out->append(buffer.data(), static_cast<size_t>(got));
  }
  close(fd);
  return true;
}

bool WriteText(const std::string& path, const std::string& text, mode_t mode) {
  const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, mode);
  if (fd < 0) return false;
  const bool ok = write(fd, text.data(), text.size()) == static_cast<ssize_t>(text.size()) && fsync(fd) == 0;
  close(fd);
  return ok;
}

bool RandomHex(std::size_t bytes, std::string* out) {
  std::vector<std::uint8_t> raw(bytes);
  const int fd = open("/dev/urandom", O_RDONLY);
  if (fd < 0) return false;
  std::size_t done = 0;
  while (done < bytes) {
    const ssize_t got = read(fd, raw.data() + done, bytes - done);
    if (got <= 0) {
      close(fd);
      return false;
    }
    done += static_cast<std::size_t>(got);
  }
  close(fd);
  static const char digits[] = "0123456789abcdef";
  for (const auto b : raw) {
    out->push_back(digits[b >> 4]);
    out->push_back(digits[b & 15]);
  }
  return true;
}

std::uint64_t NowMs() {
  timespec now{};
  clock_gettime(CLOCK_REALTIME, &now);
  return static_cast<std::uint64_t>(now.tv_sec) * 1000 + static_cast<std::uint64_t>(now.tv_nsec) / 1'000'000;
}

bool ClockCheck() {
  const auto steady_start = std::chrono::steady_clock::now();
  const std::uint64_t wall_start = NowMs();
  usleep(300'000);
  const auto steady_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - steady_start).count();
  const std::uint64_t wall_ms = NowMs() - wall_start;
  const bool ok = steady_ms >= 250 && steady_ms <= 2000;
  note("PWSTEAM clock steady_ms=%lld wall_ms=%llu ok=%d", static_cast<long long>(steady_ms),
       static_cast<unsigned long long>(wall_ms), ok);
  return ok;
}

const char* AuthErrorName(steam::AuthError error) {
  switch (error) {
    case steam::AuthError::kNone: return "none";
    case steam::AuthError::kCanceled: return "canceled";
    case steam::AuthError::kExpired: return "expired";
    case steam::AuthError::kRejected: return "rejected";
    case steam::AuthError::kNetwork: return "network";
    case steam::AuthError::kProtocol: return "protocol";
    case steam::AuthError::kCredentialsRevoked: return "credentials_revoked";
    case steam::AuthError::kPersistence: return "persistence";
    case steam::AuthError::kNoSession: return "no_session";
    case steam::AuthError::kInvalidPassword: return "invalid_password";
    case steam::AuthError::kRateLimited: return "rate_limited";
    case steam::AuthError::kSignInRefused: return "sign_in_refused";
    case steam::AuthError::kSignInTimedOut: return "sign_in_timed_out";
  }
  return "unknown";
}

const char* LibraryErrorName(steam::LibraryError error) {
  switch (error) {
    case steam::LibraryError::kNone: return "none";
    case steam::LibraryError::kCanceled: return "canceled";
    case steam::LibraryError::kNetwork: return "network";
    case steam::LibraryError::kProtocol: return "protocol";
    case steam::LibraryError::kCredentialsRevoked: return "credentials_revoked";
    case steam::LibraryError::kNoSession: return "no_session";
    case steam::LibraryError::kPersistence: return "persistence";
  }
  return "unknown";
}

// The pages. native/hw_text.h letters A-Z, 0-9 and : - . / %, and steam_ui.c's accented capitals: no
// commas or question marks; anything else is a blank. What follows PAGE_FOOTER (the page's status and
// its buttons) stays in a band at the bottom of the screen, wherever the text above ends; WARN_LINE
// starts a line drawn in amber.
#define PAGE_FOOTER "\n\x02"
#define WARN_LINE "\x03"
constexpr char kNoticePage[] =
    "BEFORE YOU SIGN IN TO STEAM\n"
    "THIS IS AN UNOFFICIAL CLIENT. IT IS NOT MADE OR APPROVED BY VALVE.\n"
    "USING IT WITH YOUR ACCOUNT MAY GO AGAINST THE STEAM SUBSCRIBER AGREEMENT. VALVE MAY LIMIT OR "
    "SUSPEND THE ACCOUNT. YOU USE IT AT YOUR OWN RISK.\n"
    "YOU SIGN IN WITH A QR CODE AND THE STEAM APP ON YOUR PHONE. OR WITH YOUR ACCOUNT NAME AND PASSWORD: "
    "THE PASSWORD GOES TO STEAM ENCRYPTED AND IS NEVER SAVED.\n"
    "THE SESSION IS KEPT ENCRYPTED ON THIS CONSOLE. ANYONE WHO COPIES THE FOLDER /DATA/ORBISDESK/STEAM "
    "CAN USE IT. TRIANGLE IN THE LIBRARY SIGNS OUT AND DELETES IT."
    PAGE_FOOTER "X: ACCEPT     O: EXIT";
constexpr char kQrPage[] =
    "SIGN IN TO STEAM\n"
    "ON YOUR PHONE OPEN THE STEAM APP: STEAM GUARD - SCAN A QR CODE.\n"
    "SCAN THIS CODE AND CONFIRM THE SIGN-IN ON THE PHONE.\n"
    "THE CODE RENEWS ITSELF WHILE THIS SCREEN IS OPEN.\n"
    "NO PHONE AT HAND: SQUARE SIGNS IN WITH THE ACCOUNT NAME AND PASSWORD."
    PAGE_FOOTER "O: CANCEL     SQUARE: ACCOUNT NAME AND PASSWORD";

enum Outcome { kPass = 0, kFail = 1, kDeclined = 3 };

// Shows `text` with "X: RETRY  O: EXIT"; true for X.
bool AskRetry(const std::string& text) {
  steam_ui_show((text + PAGE_FOOTER "X: RETRY     O: EXIT").c_str(), nullptr);
  return steam_ui_wait(STEAM_UI_CROSS | STEAM_UI_CIRCLE) == STEAM_UI_CROSS;
}

struct Context {
  std::string ca;
  std::string data;
  std::unique_ptr<steam::HttpClient> http;
  std::unique_ptr<steam::CmClient> cm;
  std::unique_ptr<steam::AuthClient> auth;
};

// The device seed CmClient's logon derives its machine fields from: one per console, so Steam sees
// the same device each run. Not account data.
bool DeviceSeed(const std::string& dir, std::string* seed) {
  int error = 0;
  const std::string path = dir + "/device-seed";
  if (ReadAll(path, seed, &error) && seed->size() == 32) return true;
  seed->clear();
  return RandomHex(16, seed) && WriteText(path, *seed, 0600);
}

steam::AuthResult Renew(steam::CmClient& cm, const playden::StoredSession& session, const std::atomic<bool>& cancel) {
  auto renewal = cm.RenewAccessToken(session, cancel);
  note("PWSTEAM renew error=%s rotated=%d", steam::CmErrorName(renewal.error), renewal.refresh_token ? 1 : 0);
  if (!renewal.ok()) {
    switch (renewal.error) {
      case steam::CmError::kCanceled: return {steam::AuthError::kCanceled, std::nullopt};
      case steam::CmError::kNetwork:
      case steam::CmError::kTimeout: return {steam::AuthError::kNetwork, std::nullopt};
      case steam::CmError::kRejected: return {steam::AuthError::kRejected, std::nullopt};
      default: return {steam::AuthError::kProtocol, std::nullopt};
    }
  }
  playden::StoredSession renewed = session;
  renewed.access_token = std::move(renewal.access_token);
  if (renewal.refresh_token) renewed.refresh_token = std::move(*renewal.refresh_token);
  return {steam::AuthError::kNone, std::move(renewed)};
}

// A saved session, restored (and saved again when a token changed). None: sign in by QR.
std::optional<playden::StoredSession> Restore(Context& context, const orbisdesk::SessionFile& file) {
  playden::StoredSession saved;
  const auto loaded = file.Load(&saved);
  note("PWSTEAM session load=%s", orbisdesk::SessionFileErrorName(loaded));
  if (loaded == orbisdesk::SessionFileError::kMissing) return std::nullopt;
  if (loaded != orbisdesk::SessionFileError::kNone) {
    file.Clear();
    note("PWSTEAM session cleared reason=%s", orbisdesk::SessionFileErrorName(loaded));
    return std::nullopt;
  }
  Secret(saved.account_name);
  Secret(saved.refresh_token);
  Secret(saved.access_token);
  for (;;) {
    // ORBISDESK above: the client also opens for Epic and GOG games (2026-12-17)
    steam_ui_show("ORBISDESK\nRESTORING THE SAVED LAUNCHERS SESSIONS...", nullptr);
    const std::atomic<bool> cancel{false};
    auto restored = context.auth->Restore(saved, cancel);
    note("PWSTEAM session restore error=%s", AuthErrorName(restored.error));
    if (restored.error == steam::AuthError::kNone && restored.session) {
      auto& session = *restored.session;
      Secret(session.refresh_token);
      Secret(session.access_token);
      if (session.refresh_token != saved.refresh_token || session.access_token != saved.access_token)
        note("PWSTEAM session save=%s", orbisdesk::SessionFileErrorName(file.Save(session)));
      steam::ZeroizeSecret(saved.refresh_token);
      steam::ZeroizeSecret(saved.access_token);
      return std::move(session);
    }
    if (restored.error == steam::AuthError::kCredentialsRevoked) {
      // Steam ended the session (or its refresh token ran out): a new sign-in
      file.Clear();
      note("PWSTEAM session cleared reason=credentials_revoked");
      steam::ZeroizeSecret(saved.refresh_token);
      steam::ZeroizeSecret(saved.access_token);
      return std::nullopt;
    }
    // network, refusal or protocol: the saved session stays; the user retries or leaves
    if (!AskRetry(std::string("COULD NOT RESTORE THE SESSION\nERROR: ") + AuthErrorName(restored.error) +
                  "\nTHE SAVED SESSION IS STILL ON THE CONSOLE.")) {
      steam::ZeroizeSecret(saved.refresh_token);
      steam::ZeroizeSecret(saved.access_token);
      return std::nullopt;
    }
  }
}

// The on-screen keyboard of the non-Steam game screens (steam_nonsteam_ui.inc.cpp, included further down).
bool Keyboard(const std::string& field, const bp::Cover& cover, std::string* text, std::size_t most,
              bool secret = false, const char* label = nullptr);

// The keyboard's cover beside the sign-in fields: Steam's placeholder.
bp::Cover SignInCover() {
  bp::Cover cover;
  cover.name = "Steam";
  return cover;
}

// Steam Guard's page for `prompt`, and whether X types a code on it.
std::string GuardPage(const steam::GuardPrompt& prompt, bool* typed) {
  using Kind = steam::GuardPromptKind;
  std::string domain = prompt.email_domain;
  for (auto& c : domain) c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
  const std::string at = domain.empty() ? "" : " AT " + domain;
  const Kind code_kind = prompt.kind == Kind::kApproval ? prompt.code_kind : prompt.kind;
  *typed = prompt.kind != Kind::kApproval || prompt.code_allowed;
  std::string text = "STEAM GUARD\n";
  if (prompt.code_rejected) text += WARN_LINE "STEAM DID NOT ACCEPT THAT CODE.\n";
  if (prompt.kind == Kind::kApproval)
    text += domain.empty() || (prompt.code_allowed && code_kind == Kind::kEmailCode)
                ? "APPROVE THE SIGN-IN IN THE STEAM APP ON YOUR PHONE.\n"
                : "APPROVE THE SIGN-IN FROM THE EMAIL STEAM SENT TO YOUR ADDRESS" + at + ".\n";
  if (*typed)
    text += code_kind == Kind::kEmailCode
                ? std::string(prompt.kind == Kind::kApproval ? "OR " : "") + "TYPE THE CODE STEAM EMAILED TO YOUR ADDRESS" + at + "."
                : std::string(prompt.kind == Kind::kApproval ? "OR " : "") + "TYPE THE CODE THE STEAM APP SHOWS UNDER STEAM GUARD.";
  return text + PAGE_FOOTER + (*typed ? "X: TYPE THE CODE     O: CANCEL" : "O: CANCEL");
}

// A sign-in with the account name and password (Steam Guard's approval or code after them). `account`
// keeps the name for another try. None when the user goes back to the QR code; `retry` when they chose
// to try the password again.
std::optional<playden::StoredSession> PasswordSignIn(Context& context, std::string* account, bool* retry) {
  static const char kLabel[] = "SIGN IN TO STEAM";
  *retry = false;
  std::string password;
  if (!Keyboard("ACCOUNT NAME", SignInCover(), account, 64, false, kLabel) || account->empty()) return std::nullopt;
  Secret(*account);
  if (!Keyboard("PASSWORD", SignInCover(), &password, 128, true, kLabel) || password.empty()) {
    steam::ZeroizeSecret(password);
    return std::nullopt;
  }
  steam_ui_show("SIGN IN TO STEAM\nSIGNING IN..." PAGE_FOOTER "O: CANCEL", nullptr);
  steam::Credentials credentials{*account, std::move(password)};
  steam::ZeroizeSecret(password);
  // the sign-in runs on its own thread (it waits on Steam); this one draws Steam Guard's pages and
  // takes the code from the keyboard
  std::mutex mutex;
  std::optional<steam::GuardPrompt> prompt;
  std::optional<std::string> code;
  int prompts = 0;
  std::atomic<bool> cancel{false}, done{false};
  steam::AuthResult result;
  const auto started = NowMs();
  std::thread worker([&] {
    result = context.auth->AuthenticateCredentials(
        credentials, cancel,
        [&](const steam::GuardPrompt& shown) {
          {
            std::lock_guard<std::mutex> lock(mutex);
            prompt = shown;
            ++prompts;
          }
          note("PWSTEAM guard prompt kind=%d code=%d rejected=%d", static_cast<int>(shown.kind),
               shown.kind != steam::GuardPromptKind::kApproval || shown.code_allowed, shown.code_rejected);
          steam_ui_poke();
        },
        [&]() -> std::optional<std::string> {
          std::lock_guard<std::mutex> lock(mutex);
          auto typed = std::move(code);
          code.reset();
          return typed;
        });
    done.store(true);
    steam_ui_poke();
  });
  int drawn = 0;
  bool typed = false;
  while (!done.load()) {
    std::optional<steam::GuardPrompt> current;
    int count;
    {
      std::lock_guard<std::mutex> lock(mutex);
      current = prompt;
      count = prompts;
    }
    if (count != drawn && current && !cancel.load()) {
      steam_ui_show(GuardPage(*current, &typed).c_str(), nullptr);
      drawn = count;
    }
    const unsigned button = steam_ui_wait_for(STEAM_UI_CIRCLE | STEAM_UI_CROSS, 250);
    if (button == STEAM_UI_CIRCLE && !cancel.load()) {
      cancel.store(true);
      steam_ui_show("SIGN IN TO STEAM\nCANCELING...", nullptr);
    } else if (button == STEAM_UI_CROSS && current && typed && !cancel.load()) {
      std::string entered;
      if (Keyboard("STEAM GUARD CODE", SignInCover(), &entered, 16, false, kLabel)) {
        std::string clean;
        for (const char c : entered)
          if (!isspace(static_cast<unsigned char>(c))) clean += static_cast<char>(toupper(static_cast<unsigned char>(c)));
        if (!clean.empty()) {
          std::lock_guard<std::mutex> lock(mutex);
          code = std::move(clean);
        }
        steam::ZeroizeSecret(clean);
      }
      steam::ZeroizeSecret(entered);
      drawn = -1;  // the keyboard covered the page
    }
  }
  worker.join();
  if (code) steam::ZeroizeSecret(*code);
  note("PWSTEAM password result=%s prompts=%d ms=%llu", AuthErrorName(result.error), prompts,
       static_cast<unsigned long long>(NowMs() - started));
  if (result.error == steam::AuthError::kNone && result.session) return std::move(result.session);
  if (result.error == steam::AuthError::kCanceled) return std::nullopt;
  std::string why;
  switch (result.error) {
    case steam::AuthError::kInvalidPassword: why = "STEAM DID NOT ACCEPT THAT ACCOUNT NAME AND PASSWORD."; break;
    case steam::AuthError::kRateLimited: why = "TOO MANY SIGN-IN ATTEMPTS. WAIT A WHILE BEFORE THE NEXT ONE."; break;
    case steam::AuthError::kSignInTimedOut: why = "THE SIGN-IN WAS NOT CONFIRMED IN TIME."; break;
    case steam::AuthError::kSignInRefused: why = "STEAM REFUSED THIS SIGN-IN. THE QR CODE MAY STILL WORK."; break;
    default: why = std::string("STEAM DID NOT COMPLETE THE SIGN-IN.\nERROR: ") + AuthErrorName(result.error);
  }
  steam_ui_show(("SIGN IN TO STEAM\n" + why + PAGE_FOOTER "X: TRY AGAIN     O: BACK TO THE QR CODE").c_str(), nullptr);
  *retry = steam_ui_wait(STEAM_UI_CROSS | STEAM_UI_CIRCLE) == STEAM_UI_CROSS;
  return std::nullopt;
}

// A sign-in by QR code, or (SQUARE) by account name and password. None when the user cancels or gives up.
std::optional<playden::StoredSession> SignIn(Context& context) {
  std::string account;  // the password sign-in's, kept for another try
  for (;;) {
    std::atomic<bool> cancel{false}, done{false}, password{false};
    // O cancels, SQUARE leaves for the password sign-in: the UI thread latches the press, this one turns
    // it into the sign-in's cancel flag
    std::thread watcher([&] {
      while (!done.load()) {
        const unsigned pressed = steam_ui_take();
        if (pressed & STEAM_UI_SQUARE) password.store(true);
        if (pressed & (STEAM_UI_CIRCLE | STEAM_UI_SQUARE)) cancel.store(true);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
      }
    });
    steam_ui_started();  // network and session checked: the sign-in is the client's own screen
    steam_ui_show("SIGN IN TO STEAM\nASKING STEAM FOR A CODE..." PAGE_FOOTER "O: CANCEL     SQUARE: ACCOUNT NAME AND PASSWORD",
                  nullptr);
    int codes = 0;
    const auto started = NowMs();
    auto result = context.auth->AuthenticateQr(cancel, [&codes](const std::string& challenge) {
      // the link is the sign-in: on the screen only
      const int shown = steam_ui_show(kQrPage, challenge.c_str());
      note("PWSTEAM qr code=%d shown=%d", ++codes, shown == 0);
    });
    done.store(true);
    watcher.join();
    note("PWSTEAM qr result=%s codes=%d ms=%llu password=%d", AuthErrorName(result.error), codes,
         static_cast<unsigned long long>(NowMs() - started), password.load() ? 1 : 0);
    if (result.error == steam::AuthError::kNone && result.session) return std::move(result.session);
    if (password.load()) {
      bool retry = true;
      while (retry) {
        if (auto session = PasswordSignIn(context, &account, &retry)) return session;
      }
      continue;  // back to the QR code
    }
    if (result.error == steam::AuthError::kCanceled) return std::nullopt;
    const std::string why = result.error == steam::AuthError::kExpired
                                ? "THE CODE EXPIRED BEFORE THE SIGN-IN WAS CONFIRMED."
                                : std::string("STEAM DID NOT COMPLETE THE SIGN-IN.\nERROR: ") + AuthErrorName(result.error);
    if (!AskRetry("SIGN IN TO STEAM\n" + why)) return std::nullopt;
  }
}

struct Game {
  std::uint32_t app = 0;
  std::string name;
  steam::AppInfo info;
  std::uint64_t windows_bytes = 0;  // the Windows depots with a public manifest, before selection
  bool family_shared = false;
  bool non_steam = false;            // added from the console (steam_nonsteam.h): `ns` holds it
  orbisdesk::NonSteamGame ns;
  // An Epic Games Store game (native/epic, epic_ui.inc.cpp): listed under Epic Games, not installable yet. `app` is
  // EpicAppId(epic_id), outside Steam's IDs and the non-Steam ones.
  bool epic = false;
  std::string epic_id;     // the catalog item ID
  std::string epic_cover;  // its portrait art on an Epic image host, or empty
  // A GOG game (native/gog, gog_ui.inc.cpp): listed under GOG. `app` is GogAppId(gog_id), beside Epic's range.
  bool gog = false;
  std::uint64_t gog_id = 0;  // the product ID
  std::string gog_cover;     // its portrait art on GOG's image host, or empty
};

struct Library {
  steam::LibraryError error = steam::LibraryError::kProtocol;
  std::size_t owned = 0, described = 0;
  std::vector<Game> games;  // the ones with a Windows depot, by name
  steam::AcquisitionResult licenses;
};

#include "steam_library_cache.inc.cpp"
#define LIBRARY_CACHE DATA_DIR "/library-cache.bin"
#define NONSTEAM_FILE DATA_DIR "/non-steam-games.txt"

// The non-Steam games of the list joined to Steam's (any of them already there are replaced), by name.
// Reallocates the games: only where nothing holds a reference into them.
void MergeNonSteam(Library* library) {
  auto& games = library->games;
  games.erase(std::remove_if(games.begin(), games.end(), [](const Game& g) { return g.non_steam; }), games.end());
  for (auto& ns : orbisdesk::LoadNonSteamGames(NONSTEAM_FILE)) {
    Game game;
    game.app = ns.id;
    game.name = ns.name;
    game.non_steam = true;
    game.ns = std::move(ns);
    games.push_back(std::move(game));
  }
  std::stable_sort(games.begin(), games.end(),
                   [](const Game& a, const Game& b) { return strcasecmp(a.name.c_str(), b.name.c_str()) < 0; });
}

// PICS app info of `apps` as Steam sent it, in batches of kMaxAppInfoBatch; `failed` counts the
// batches that ended in an error.
std::map<std::uint32_t, std::string> FetchBuffers(Context& context, const playden::StoredSession& session,
                                                  const std::vector<std::uint32_t>& apps, std::size_t* unanswered,
                                                  const std::atomic<bool>& cancel, std::size_t* failed = nullptr) {
  std::map<std::uint32_t, std::string> buffers;
  for (std::size_t first = 0; first < apps.size() && !cancel; first += steam::kMaxAppInfoBatch) {
    const std::vector<std::uint32_t> batch(apps.begin() + first,
                                           apps.begin() + std::min(apps.size(), first + steam::kMaxAppInfoBatch));
    auto info = context.cm->FetchAppInfo(session, batch, cancel);
    if (unanswered) *unanswered += info.unanswered.size();
    if (!info.ok()) {
      note("PWSTEAM pics batch=%zu error=%s", first / steam::kMaxAppInfoBatch, steam::CmErrorName(info.error));
      if (failed) ++*failed;
    }
    for (const auto app : batch) {
      const auto buffer = info.buffers.find(app);
      if (buffer != info.buffers.end()) buffers.emplace(app, std::move(buffer->second));
    }
  }
  return buffers;
}

// PICS app info of `apps`, parsed.
std::map<std::uint32_t, steam::AppInfo> FetchInfos(Context& context, const playden::StoredSession& session,
                                                   const std::vector<std::uint32_t>& apps, std::size_t* unanswered) {
  std::map<std::uint32_t, steam::AppInfo> infos;
  const std::atomic<bool> cancel{false};
  for (auto& [app, buffer] : FetchBuffers(context, session, apps, unanswered, cancel))
    if (auto parsed = steam::ParseAppInfo(app, buffer)) infos.emplace(app, std::move(*parsed));
  return infos;
}

// The library from what Steam sent (a load, or the cache of the last one). `write`: the list goes to
// LIBRARY_FILE (0600): app, Windows depots, their bytes, name.
Library BuildLibrary(const LibraryCache& raw, bool write) {
  Library library;
  library.error = steam::LibraryError::kNone;
  library.owned = raw.owned;
  library.licenses = raw.licenses;
  std::map<std::uint32_t, steam::AppInfo> infos;
  for (const auto& [app, buffer] : raw.buffers)
    if (auto parsed = steam::ParseAppInfo(app, buffer)) infos.emplace(app, std::move(*parsed));
  std::vector<std::uint32_t> apps = raw.apps;
  apps.insert(apps.end(), raw.family_apps.begin(), raw.family_apps.end());
  std::sort(apps.begin(), apps.end());
  apps.erase(std::unique(apps.begin(), apps.end()), apps.end());
  library.described = infos.size();
  std::string text = "# app\twindows_depots\twindows_bytes\tname\n";
  for (const auto app : apps) {
    Game game;
    game.app = app;
    game.family_shared = std::binary_search(raw.family_apps.begin(), raw.family_apps.end(), app);
    std::size_t depots = 0;
    const auto found = infos.find(app);
    if (found != infos.end()) {
      game.info = std::move(found->second);
      game.name = game.info.name;
      for (const auto& depot : game.info.depots)
        if (steam::OsListMatchesWindows(depot.os_list) && depot.manifest_gid) {
          ++depots;
          game.windows_bytes += depot.size;
        }
    }
    for (auto& c : game.name)
      if (c == '\t' || c == '\n' || c == '\r' || c == STEAM_UI_MARK) c = ' ';
    text += std::to_string(app) + "\t" + std::to_string(depots) + "\t" + std::to_string(game.windows_bytes) + "\t" +
            game.name + "\n";
    if (depots) library.games.push_back(std::move(game));
  }
  std::sort(library.games.begin(), library.games.end(),
            [](const Game& a, const Game& b) { return strcasecmp(a.name.c_str(), b.name.c_str()) < 0; });
  if (write) {
    const bool wrote = WriteText(LIBRARY_FILE, text, 0600);
    if (!wrote || pw_trace_on()) note("PWSTEAM library file=%s write=%d", LIBRARY_FILE, wrote);
  }
  return library;
}

// The owned games (GetOwnedGames), the account's licenses (CM) and each game's PICS app info.
// `complete`: everything answered (no failed step, not canceled), so the result may replace the cache.
Library LoadLibrary(Context& context, const playden::StoredSession& session, const std::atomic<bool>& cancel,
                    LibraryCache* raw, bool* complete) {
  *complete = false;
  Library library;
  steam::LibraryClient client(context.ca);
  const auto owned = client.Fetch(session, cancel);
  library.error = owned.error;
  library.owned = owned.games.size();
  note("PWSTEAM library owned error=%s games=%zu", LibraryErrorName(owned.error), owned.games.size());
  if (owned.error != steam::LibraryError::kNone) return library;

  raw->owned = owned.games.size();
  raw->licenses = context.cm->FetchAcquisitionDates(session, cancel);
  const auto& licenses = raw->licenses;
  note("PWSTEAM library licenses error=%s apps=%zu depots=%zu shared=%zu skipped_packages=%u",
       steam::CmErrorName(licenses.error), licenses.owned_apps.size(), licenses.owned_depots.size(),
       licenses.shared_apps.size(), licenses.skipped_packages);

  for (const auto& game : owned.games)
    if (const auto app = game.id.steam_app()) raw->apps.push_back(*app);
  std::optional<steam::FamilyProbe> family_probe;
  if (licenses.ok() && !licenses.shared_apps.empty()) {
    const steam::FamilyPerform perform = [&](const steam::HttpRequest& request, const std::atomic<bool>& stop) {
      return context.http->Perform(request, stop);
    };
    const steam::FamilyLog quiet_log = [](const std::string&) {};
    family_probe = steam::ProbeFamily(session, perform, quiet_log, cancel);
    if (family_probe->library) {
      const auto owned_apps = orbisdesk::PersonallyOwnedApps(licenses.owned_apps, licenses.shared_apps, raw->apps);
      std::size_t license_matches = 0, already_owned = 0, excluded = 0, non_game = 0;
      for (const auto& app : family_probe->library->apps) {
        license_matches += licenses.shared_apps.count(app.appid) != 0;
        already_owned += owned_apps.count(app.appid) != 0;
        excluded += app.exclude_reason != 0;
        non_game += app.app_type != playden::steam::kFamilyAppTypeGame &&
                    app.app_type != playden::steam::kFamilyAppTypeDemo;
      }
      const auto family_apps = orbisdesk::FamilyGameApps(licenses.shared_apps, owned_apps, &*family_probe->library);
      raw->family_apps.assign(family_apps.begin(), family_apps.end());
      note("PWSTEAM family filter license_matches=%zu already_owned=%zu excluded=%zu non_game=%zu",
           license_matches, already_owned, excluded, non_game);
    }
    const char* family_status = family_probe->outcome == steam::FamilyProbe::Outcome::kGroup
                                    ? (family_probe->library ? "ok" : "failed")
                                : family_probe->outcome == steam::FamilyProbe::Outcome::kNoGroup ? "no_group"
                                : family_probe->outcome == steam::FamilyProbe::Outcome::kCanceled ? "canceled"
                                                                                                  : "failed";
    note("PWSTEAM family status=%s listed=%zu entitled=%zu", family_status,
         family_probe->library ? family_probe->library->apps.size() : 0, raw->family_apps.size());
  }
  std::vector<std::uint32_t> pics_apps = raw->apps;
  pics_apps.insert(pics_apps.end(), raw->family_apps.begin(), raw->family_apps.end());
  std::sort(pics_apps.begin(), pics_apps.end());
  pics_apps.erase(std::unique(pics_apps.begin(), pics_apps.end()), pics_apps.end());
  std::size_t unanswered = 0, failed = 0;
  raw->buffers = FetchBuffers(context, session, pics_apps, &unanswered, cancel, &failed);
  library = BuildLibrary(*raw, !cancel);
  note("PWSTEAM library pics described=%zu unanswered=%zu windows=%zu", library.described, unanswered,
       library.games.size());
  const bool family_complete = !family_probe || family_probe->outcome == steam::FamilyProbe::Outcome::kNoGroup ||
                               (family_probe->outcome == steam::FamilyProbe::Outcome::kGroup && family_probe->library);
  *complete = licenses.ok() && failed == 0 && family_complete && !cancel;
  return library;
}

// ---- the library shown from the cache while Steam is asked again (2026-11-25) ----
// One background load; the shell takes its result when it is complete. Installs wait for it (they
// plan with the account's current licenses and share the CM client), and anything that ends the
// client cancels and joins it first, so the thread never outlives what it uses.
struct LibraryRefresh {
  Context* context = nullptr;
  const playden::StoredSession* session = nullptr;
  std::atomic<bool> cancel{false}, done{false};
  bool complete = false, joined = false, threaded = false;
  Library result;
  LibraryCache raw;
  pthread_t thread{};
  long long ms = 0;
};
std::unique_ptr<LibraryRefresh> library_refresh;

void RunLibraryRefresh(LibraryRefresh* r) {
  const auto start = std::chrono::steady_clock::now();
  r->result = LoadLibrary(*r->context, *r->session, r->cancel, &r->raw, &r->complete);
  if (r->complete && !r->cancel) {
    const bool wrote = WriteLibraryCache(LIBRARY_CACHE, r->raw, r->session->steam_id);
    if (!wrote || pw_trace_on()) note("PWSTEAM library cache write=%d", wrote);
  }
  r->ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
  r->done = true;
  steam_ui_poke();
}

void* LibraryRefreshThread(void* argument) {
  RunLibraryRefresh(static_cast<LibraryRefresh*>(argument));
  return nullptr;
}

void StartLibraryRefresh(Context& context, const playden::StoredSession& session) {
  library_refresh = std::make_unique<LibraryRefresh>();
  LibraryRefresh* r = library_refresh.get();
  r->context = &context;
  r->session = &session;
  pthread_attr_t attributes;
  pthread_attr_init(&attributes);
  pthread_attr_setstacksize(&attributes, 2 << 20);
  r->threaded = pthread_create(&r->thread, &attributes, LibraryRefreshThread, r) == 0;
  pthread_attr_destroy(&attributes);
  trace_note("PWSTEAM library refresh start threaded=%d", r->threaded);
  // no thread: the cached list stays, and the next install loads it in front of the user
}

// Waits for the background load (`cancel`: asks it to stop first). True when its result is complete.
bool JoinLibraryRefresh(bool cancel) {
  LibraryRefresh* r = library_refresh.get();
  if (!r) return false;
  if (!r->joined) {
    if (cancel) r->cancel = true;
    if (r->threaded) pthread_join(r->thread, nullptr);
    else if (!cancel) RunLibraryRefresh(r);
    r->joined = true;
    trace_note("PWSTEAM library refresh end complete=%d canceled=%d ms=%lld", r->complete && !r->cancel, r->cancel.load(),
         r->ms);
  }
  return r->complete && !r->cancel;
}

// The licenses an install plans with: the background load's when it came back complete.
const steam::AcquisitionResult& CurrentLicenses(const Library& library) {
  if (library_refresh && library_refresh->joined && library_refresh->complete && !library_refresh->cancel)
    return library_refresh->result.licenses;
  return library.licenses;
}

const steam::AppInfo& CurrentInfo(const Game& game) {
  if (library_refresh && library_refresh->joined && library_refresh->complete && !library_refresh->cancel)
    for (const auto& fresh : library_refresh->result.games)
      if (fresh.app == game.app) return fresh.info;
  return game.info;
}

std::string GameRoot(std::uint32_t app) { return orbisdesk::FindGameRoot(app); }
// in the game's folder: the content language of the install under way, for a paused one to resume in
constexpr char kLanguageFile[] = ".orbisdesk-language.txt";

// The Steam language: what a new install asks for, as Steam's own setting does. Steam's API language
// codes (partner.steamgames.com/doc/store/localization/languages); a game that doesn't carry it gets
// English, else its first language (Playden's SelectDepots).
const std::vector<std::string> kSteamLanguages = {
    "english", "spanish", "latam", "french", "german", "italian", "portuguese", "brazilian", "russian", "polish",
    "dutch", "swedish", "danish", "norwegian", "finnish", "czech", "hungarian", "romanian", "bulgarian", "greek",
    "turkish", "ukrainian", "arabic", "thai", "vietnamese", "indonesian", "japanese", "koreana", "schinese", "tchinese"};
constexpr char kSteamLanguageFile[] = DATA_DIR "/steam-language.txt";

std::string SteamLanguage() {
  std::string text;
  int error = 0;
  if (!ReadAll(kSteamLanguageFile, &text, &error)) return "english";
  while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
  return std::find(kSteamLanguages.begin(), kSteamLanguages.end(), text) != kSteamLanguages.end() ? text : "english";
}

// Settings > Download connections: chunks a Steam or Epic download fetches at once. The console's TCP connections
// each carry little from a far CDN, so more of them make a download faster, up to what the line and the drive take.
// Epic's installer reads the same file (native/epic/epic_ui.inc.cpp).
const std::vector<int> kDownloadWorkerChoices = {2, 4, 6, 8, 12, 16};
constexpr char kDownloadWorkersFile[] = DATA_DIR "/download-workers.txt";

int DownloadWorkers() {
  std::string text;
  int error = 0;
  if (!ReadAll(kDownloadWorkersFile, &text, &error)) return orbisdesk::kDefaultDownloadWorkers;
  const int value = std::atoi(text.c_str());
  return std::find(kDownloadWorkerChoices.begin(), kDownloadWorkerChoices.end(), value) != kDownloadWorkerChoices.end()
             ? value
             : orbisdesk::kDefaultDownloadWorkers;
}

std::string Size(std::uint64_t bytes) {
  char text[32];
  if (bytes >= (1ull << 30)) snprintf(text, sizeof(text), "%.1f GB", static_cast<double>(bytes) / (1ull << 30));
  else snprintf(text, sizeof(text), "%llu MB", static_cast<unsigned long long>((bytes + (1ull << 20) - 1) >> 20));
  return text;
}

struct Installs {
  int ok = 0, failed = 0, paused = 0;
};

std::string Upper(std::string text) {
  for (auto& c : text)
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
  return text;
}

// A Steam language code as the user reads it: the language's own name, as Steam's language page gives
// it (UTF-8; steam_ui draws its marks), where steam_ui's Latin letters can show it, else its English
// name. Logs keep the code.
std::string LanguageName(const std::string& code) {
  static const std::pair<const char*, const char*> kNames[] = {
      {"english", "ENGLISH"},
      {"spanish", "ESPAÑOL - ESPAÑA"},
      {"latam", "ESPAÑOL - LATINOAMÉRICA"},
      {"french", "FRANÇAIS"},
      {"german", "DEUTSCH"},
      {"italian", "ITALIANO"},
      {"portuguese", "PORTUGUÊS - PORTUGAL"},
      {"brazilian", "PORTUGUÊS - BRASIL"},
      {"polish", "POLSKI"},
      {"dutch", "NEDERLANDS"},
      {"swedish", "SVENSKA"},
      {"danish", "DANSK"},
      {"norwegian", "NORSK"},
      {"finnish", "SUOMI"},
      {"czech", "ČEŠTINA"},
      {"hungarian", "MAGYAR"},
      {"romanian", "ROMÂNĂ"},
      {"turkish", "TÜRKÇE"},
      {"indonesian", "BAHASA INDONESIA"},
      // scripts steam_ui has no letters for: the English name
      {"russian", "RUSSIAN"},
      {"bulgarian", "BULGARIAN"},
      {"greek", "GREEK"},
      {"ukrainian", "UKRAINIAN"},
      {"arabic", "ARABIC"},
      {"thai", "THAI"},
      {"vietnamese", "VIETNAMESE"},
      {"japanese", "JAPANESE"},
      {"koreana", "KOREAN"},
      {"schinese", "SIMPLIFIED CHINESE"},
      {"tchinese", "TRADITIONAL CHINESE"},
  };
  const std::string key = code.empty() ? "english" : code;
  for (const auto& [name_code, name] : kNames)
    if (key == name_code) return name;
  return Upper(key);  // a code Steam added later
}

// A list of languages: up and down choose, X takes one, O goes back (empty). `heading`: the page's
// lines above the list; `action`: what X does.
std::string ChooseLanguage(const std::string& heading, const std::vector<std::string>& languages,
                           const std::string& current, const char* action) {
  std::size_t selected = 0;
  for (std::size_t i = 0; i < languages.size(); ++i)
    if (languages[i] == current) selected = i;
  constexpr std::size_t kRows = 9;  // fits under a heading of four lines, above the footer band at 720 lines
  for (;;) {
    std::string page = heading;
    std::size_t first = selected >= kRows / 2 ? selected - kRows / 2 : 0;
    if (languages.size() > kRows) first = std::min(first, languages.size() - kRows);
    else first = 0;
    for (std::size_t i = first; i < languages.size() && i < first + kRows; ++i)
      page += (i == selected ? std::string(1, STEAM_UI_MARK) : std::string()) + LanguageName(languages[i]) +
              (languages[i] == current ? " - NOW" : "") + "\n";
    page += std::string(PAGE_FOOTER) + std::to_string(selected + 1) + " OF " + std::to_string(languages.size()) +
            "\nUP AND DOWN: CHOOSE   X: " + action + "   O: BACK";
    steam_ui_show(page.c_str(), nullptr);
    const unsigned button = steam_ui_wait(STEAM_UI_UP | STEAM_UI_DOWN | STEAM_UI_CROSS | STEAM_UI_CIRCLE);
    if (button == STEAM_UI_UP && selected > 0) --selected;
    else if (button == STEAM_UI_DOWN && selected + 1 < languages.size()) ++selected;
    else if (button == STEAM_UI_CROSS) return languages[selected];
    else if (button == STEAM_UI_CIRCLE) return std::string();
  }
}

// One game: its DLC's app info, the depot plan, the user's go-ahead, the install with its progress
// on screen (O pauses it), and what came of it. `language`: Steam's name of the content language to
// install; empty keeps an installed game's (its record's), or English for a new one. With
// `choose_language` the user picks one of the game's languages first: its depots are fetched and the
// verification puts the chosen language's files in place of the old one's.
#include "steam_bigpicture_state.inc.cpp"
// a SteamStub game's launch plan for its shortcut, and whether a game's launch mode uses the ColdClient loader
// (steam_bigpicture.inc.cpp)
bool RefreshLaunchPlan(std::uint32_t app);
bool ShortcutThroughLauncher(std::uint32_t app, const std::string& root);
#include "steam_storage_ui.inc.cpp"

// What came of an install, as its result page says it (without the footer): the shortcuts S5 makes, the
// emulator turned back on. Runs where the install ran (Big Picture's download thread, or the page's own).
std::string SteamStubInstallLines(const Game& game, const std::string& root);  // steam_bigpicture.inc.cpp

std::string FinishInstall(const Game& game, const orbisdesk::InstallPlan& plan, const std::string& root,
                          const orbisdesk::GameStorage& storage, const orbisdesk::InstallResult& result, bool emulator) {
  std::string page;
  if (result.ok) {
    if(!orbisdesk::RememberGameStorage(game.app,storage,true))note("PWSTEAM storage installed location_save=0");
    // Valve's library list only when its client is downloaded (Online mode); Play in Online registers again
    std::string registration_error;
    const bool valve_client=orbisdesk::PathExists(std::string(kValveClientFolder)+"/steamapps");
    const bool valve_registered=!valve_client||orbisdesk::RegisterValveSteamGame(
        root,kValveClientFolder,orbisdesk::StorageWindowsPath(kValveClientFolder,""),&registration_error,note);
    note("PWSTEAM install valve_registration app=%u client=%d ok=%d reason=%s",game.app,valve_client,valve_registered,
         valve_registered?"none":registration_error.c_str());
    // SteamStub, found in the installed executables (the check before the download is gone, PR 295): its own page,
    // and Valve Steam (Online) as the game's mode when nobody chose one, before the shortcuts below follow the mode
    page = std::string(result.steamstub ? "INSTALLED - STEAMSTUB DRM\n" : "INSTALLED\n") + game.name + "\n";
    if (result.steamstub) page += SteamStubInstallLines(game, root);
    page += "FILES: " + std::to_string(result.verified) + " VERIFIED - " + Size(result.bytes) + "\n";
    if(!valve_registered)
      page += WARN_LINE "VALVE STEAM COULD NOT REGISTER THIS INSTALL YET: " + Upper(registration_error) + ".\n";
    if (orbisdesk::RegistrySeedState(root) == "pending")
      page += "TITLE REGISTRY SEED: IT WILL BE APPLIED ON THIS GAME'S FIRST START.\n";
    // the program Play starts: the chosen one when there is one (EXECUTABLE, or a known game's, written by this install:
    // Skyrim SE's SkyrimSE.exe over Steam's SkyrimSELauncher.exe), with Steam's entry beside it
    const auto chosen = orbisdesk::ReadLaunchOverride(root);
    if (chosen.set && strcasecmp(chosen.program.c_str(), plan.executable.c_str()) != 0) {
      orbisdesk::LaunchCheck check;
      const int fd = open((root + "/" + chosen.program).c_str(), O_RDONLY);
      if (fd >= 0) {
        orbisdesk::ParsePe([fd](std::uint8_t* data, std::size_t size, std::uint64_t offset) {
          return pread(fd, data, size, static_cast<off_t>(offset)) == static_cast<ssize_t>(size);
        }, &check);
        close(fd);
      }
      page += "EXECUTABLE: " + chosen.program + " - " + (check.pe && !check.arch.empty() ? check.arch : "NOT READ") +
              (plan.executable.empty() ? std::string() : " (STEAM'S ENTRY: " + plan.executable + ")") + "\n";
    } else if (!plan.executable.empty()) {
      page += "EXECUTABLE: " + plan.executable + " - " + (result.arch.empty() ? "NOT READ" : result.arch) + "\n";
    } else {
      page += "STEAM GIVES NO WINDOWS EXECUTABLE.\n";
    }
    page += std::string("USES STEAM API: ") + (result.steam_api ? "YES" : "NO") + "\n";
    if (plan.languages.size() > 1) page += "LANGUAGE: " + LanguageName(plan.language) + "\n";
    // S5: a launcher in OrbisDesk's Explorer (Desktop and Start menu - Programs - Steam)
    const auto shortcut =
        orbisdesk::WriteGameShortcuts(game.app, game.name, result, root, plan.language, "", ShortcutThroughLauncher(game.app, root));
    note("PWSTEAM shortcut prefix=%d desktop=%d start=%d launcher=%d skipped=%s language_args=%s", shortcut.prefix,
         !shortcut.desktop.empty(), !shortcut.start.empty(), shortcut.launcher, shortcut.skipped.c_str(),
         shortcut.language_arguments.empty() ? "none" : shortcut.language_arguments.c_str());
    RefreshLaunchPlan(game.app);  // a SteamStub game's shortcut starts what its plan says
    if (!shortcut.desktop.empty() || !shortcut.start.empty())
      page += "IN ORBISDESK: A SHORTCUT ON THE DESKTOP AND IN START - PROGRAMS - STEAM.\n";
    else if (!shortcut.prefix)
      page += "ORBISDESK IS NOT INSTALLED ON THIS CONSOLE: NO SHORTCUT WAS MADE.\n";
    else if (shortcut.skipped == "steamstub")
      page += WARN_LINE "NO SHORTCUT WAS MADE: STEAMSTUB NEEDS VALVE STEAM (ONLINE). CHOOSING IT IN LAUNCH MODE MAKES "
              "THE SHORTCUTS.\n";
    else
      page += WARN_LINE "NO SHORTCUT WAS MADE IN ORBISDESK: " + Upper(shortcut.skipped) + ".\n";
    if (emulator) {
      std::string failure;
      const bool on = orbisdesk::EnableEmulator(root, game.app, result.steam_api_paths, plan.language, note, &failure);
      // its configs.user.ini is written again, with the language just installed
      page += on ? "STEAM API EMULATOR: TURNED BACK ON, IN " + LanguageName(plan.language.empty() ? "english" : plan.language) + ".\n"
                 : "STEAM API EMULATOR: " + failure + "\n";
    } else if (result.steam_api && !result.steamstub) {
      // not for SteamStub: the emulator does not get past it, the page above says Online
      page += "TO PLAY WITHOUT STEAM: OPEN IT FROM THE LIST AND TURN ON THE STEAM API EMULATOR.\n";
    }
  } else {
    page = std::string(result.canceled ? "PAUSED\n" : "NOT INSTALLED\n") + game.name + "\n" + result.failure + "\n";
  }
  return page;
}

void InstallGame(Context& context, const playden::StoredSession& session, const Library& library, const Game& game,
                 Installs* installs, const std::string& language, bool choose_language, bool queue_add = false,
                 const QueuedInstallOptions* queued = nullptr, bool* skipped = nullptr) {
  if (skipped) *skipped = false;
  if (queue_add && DownloadRunning()) {
    // The running download owns the shared CM client for as long as it runs (depot keys, CDN tokens, reconnects),
    // so a game added now is not planned here: only its destination is chosen. Its depots are planned when its
    // turn comes, with the connection free; a plan that fails then skips it (StartNextQueuedInstall).
    orbisdesk::GameStorage storage;
    std::string root = GameRoot(game.app);
    if (orbisdesk::PendingGameMove(game.app)) {
      StorageMessage("DOWNLOAD QUEUE\n" + game.name + " HAS A MOVE TO FINISH. OPEN IT AFTER THE DOWNLOAD ENDS.");
      return;
    }
    if (orbisdesk::KnownInstalledGame(game.app) || orbisdesk::PathExists(root + "/" + kLanguageFile)) {
      // installed or paused: it resumes in its own folder
      if (!orbisdesk::GameLocationAvailable(game.app) || !orbisdesk::StorageForGame(root, &storage)) {
        StorageMessage("STORAGE UNAVAILABLE\nRECONNECT THE DRIVE THAT HOLDS THIS GAME.");
        return;
      }
    } else {
      bool make_default = false;
      if (!DefaultInstallStorage(&storage) &&
          !ChooseStorage("ADD TO QUEUE\n" + game.name, "", &storage, game.windows_bytes, true, &make_default))
        return;
      if (make_default) SaveDefaultStorageId(storage.id);
      root = orbisdesk::StorageGameRoot(storage, game.app);
    }
    const auto space = orbisdesk::MeasureFreeSpace(root);
    steam_ui_show(("ADD TO DOWNLOAD QUEUE\n" + game.name + "\nINSTALL SIZE: " + Size(game.windows_bytes) +
                   "\nFREE ON SELECTED STORAGE: " + (space.ok ? Size(space.bytes) : std::string("COULD NOT BE MEASURED")) +
                   "\nFOLDER: " + root + "\nITS DEPOTS ARE CHOSEN WHEN ITS TURN COMES, AFTER " + download->name + "." +
                   (space.ok ? PAGE_FOOTER "X: ADD TO QUEUE     O: BACK" : PAGE_FOOTER "X: QUEUE ANYWAY     O: BACK"))
                      .c_str(),
                  nullptr);
    if (steam_ui_wait(STEAM_UI_CROSS | STEAM_UI_CIRCLE) != STEAM_UI_CROSS) return;
    // an empty language: the installed, paused or Steam language when it starts (InstallGame's own order).
    if (!QueueInstall(game.app, {storage.id, language, !space.ok})) {
      StorageMessage("DOWNLOAD QUEUE\nTHIS GAME IS ALREADY DOWNLOADING OR QUEUED, OR THE QUEUE IS FULL.");
      return;
    }
    StorageMessage("DOWNLOAD QUEUE\n" + game.name + " ADDED. IT STARTS AFTER THE GAMES BEFORE IT.");
    return;
  }
  if (DownloadRunning() && !queue_add) {
    // one install at a time: the running one shares the CM connection this one would plan with
    StorageMessage("ONE DOWNLOAD AT A TIME\n" + download->name +
                   " IS DOWNLOADING. PAUSE IT IN DOWNLOADS OR WAIT UNTIL IT ENDS.");
    return;
  }
  if (library_refresh && !library_refresh->joined) {
    steam_ui_show(("INSTALL\n" + game.name + "\nUPDATING THE LIBRARY...").c_str(), nullptr);
    JoinLibraryRefresh(false);
  }
  const steam::AcquisitionResult& licenses = CurrentLicenses(library);
  // the reload's app info when it has the game: a cached one can name a build Steam has replaced since
  const steam::AppInfo& current = CurrentInfo(game);
  steam_ui_show(("INSTALL\n" + game.name + "\nCHOOSING THE DEPOTS...").c_str(), nullptr);
  std::vector<steam::AppInfo> dlc_apps;
  {
    std::vector<std::uint32_t> wanted = current.dlc_app_ids;
    if (current.demo_of_app_id) wanted.push_back(current.demo_of_app_id);
    auto infos = FetchInfos(context, session, wanted, nullptr);
    for (auto& [app, info] : infos) {
      if (app == current.demo_of_app_id) steam::KeepDepotsDemoBorrows(current, &info);
      dlc_apps.push_back(std::move(info));
    }
  }
  // Counter-Strike (2026-11-24): the engine depots it shares with Half-Life install into its own folder
  steam::AppInfo info = current;
  std::set<std::uint32_t> adopted;
  if (const auto sources = orbisdesk::SharedDepotSources(info); !sources.empty())
    adopted = orbisdesk::AdoptSharedDepots(&info, FetchInfos(context, session, sources, nullptr), note);
  orbisdesk::InstallPlan plan;
  std::string root = GameRoot(game.app);
  orbisdesk::GameStorage storage;
  if (orbisdesk::PendingGameMove(game.app)) {
    // a queued run never opens the move's pages on its own: the game leaves the queue (StartNextQueuedInstall)
    if (queued) {
      if (skipped) *skipped = true;
      note("PWSTEAM install_queue skipped app=%u reason=pending-move", game.app);
      return;
    }
    MoveGame(game);
    return;
  }
  const bool known=orbisdesk::KnownInstalledGame(game.app);
  // installed or paused: it stays in its own folder, queued or not
  const bool has_folder = known || orbisdesk::PathExists(root + "/" + kLanguageFile);
  if (queued) {
    auto drives = orbisdesk::GameStorages();
    auto selected = std::find_if(drives.begin(), drives.end(), [&](const auto& drive) {
      return drive.id == queued->storage_id;
    });
    std::string storage_error;
    if (selected == drives.end() || !orbisdesk::PrepareGameStorage(&*selected, &storage_error)) {
      if (skipped) *skipped = true;
      note("PWSTEAM install_queue skipped app=%u reason=storage-unavailable", game.app);
      return;
    }
    storage = *selected;
    root = orbisdesk::StorageGameRoot(storage, game.app);
  } else if (queue_add && !has_folder) {
    // Resolve the Windows depot plan before asking where to put the game.
  } else if(has_folder){
    if(!orbisdesk::GameLocationAvailable(game.app)||!orbisdesk::StorageForGame(root,&storage)){StorageMessage("STORAGE UNAVAILABLE\nRECONNECT THE DRIVE THAT HOLDS THIS GAME.");return;}
  }else{
    // Big Picture: the default drive when one is set and present, else the picker
    const bool preset = DefaultInstallStorage(&storage);
    trace_note("PWSTEAM storage install default_used=%d", preset);
    bool make_default=false;
    if(!preset&&!ChooseStorage("INSTALL\n"+game.name,"",&storage,game.windows_bytes,true,&make_default))return;
    if(make_default)SaveDefaultStorageId(storage.id);root=orbisdesk::StorageGameRoot(storage,game.app);
  }
  orbisdesk::InstalledRecord record;
  const bool recorded = orbisdesk::ReadInstallRecord(root, &record);
  // what is on the console now; 01.08..01.14 installed only English
  const std::string installed_language = recorded ? (record.language.empty() ? "english" : record.language) : "";
  // an install that was paused or failed has no record (RunInstall removes it first): it resumes in the
  // language it was started in
  std::string pending_language;
  if (!recorded) {
    int error = 0;
    if (ReadAll(root + "/" + kLanguageFile, &pending_language, &error)) {
      while (!pending_language.empty() && (pending_language.back() == '\n' || pending_language.back() == '\r'))
        pending_language.pop_back();
      if (pending_language.size() > 32 || pending_language.find_first_not_of("abcdefghijklmnopqrstuvwxyz_") != std::string::npos)
        pending_language.clear();
    }
  }
  // a new install asks for the Steam language
  const std::string asked = !language.empty()           ? language
                            : !installed_language.empty() ? installed_language
                            : !pending_language.empty()   ? pending_language
                                                          : SteamLanguage();
  if (!pending_language.empty()) note("PWSTEAM plan resume_language=%s", pending_language.c_str());
  if (language.empty() && installed_language.empty() && pending_language.empty())
    note("PWSTEAM plan steam_language=%s", asked.c_str());
  if (!orbisdesk::PlanInstall(info, dlc_apps, licenses, asked, note, &plan, adopted)) {
    if (queue_add || queued) {
      if (skipped) *skipped = queued != nullptr;
      note("PWSTEAM install_queue skipped app=%u reason=no-plan failure=%s", game.app, plan.failure.c_str());
      if (queue_add) {
        steam_ui_show(("CANNOT QUEUE\n" + game.name + "\n" + plan.failure + PAGE_FOOTER "O: BACK").c_str(), nullptr);
        steam_ui_wait(STEAM_UI_CIRCLE);
      }
      return;
    }
    steam_ui_show(("CANNOT INSTALL\n" + game.name + "\n" + plan.failure + PAGE_FOOTER "O: BACK").c_str(), nullptr);
    steam_ui_wait(STEAM_UI_CIRCLE);
    return;
  }
  if (!asked.empty() && plan.language != asked) {
    // Playden fell back: the game's depots no longer carry the installed language
    note("PWSTEAM plan language_fallback asked=%s got=%s", asked.c_str(), plan.language.c_str());
  }
  if (choose_language) {
    note("PWSTEAM language page carried=%zu installed=%s", plan.languages.size(), installed_language.c_str());
    if (plan.languages.size() < 2) {
      steam_ui_show(("LANGUAGE\n" + game.name +
                     "\nSTEAM HAS NO LANGUAGE PACKS FOR THIS GAME: ITS FILES ARE THE SAME IN EVERY LANGUAGE. "
                     "IF IT HAS OTHER LANGUAGES THEY ARE CHOSEN INSIDE THE GAME." PAGE_FOOTER "O: BACK")
                        .c_str(),
                    nullptr);
      steam_ui_wait(STEAM_UI_CIRCLE);
      return;
    }
    const std::string chosen =
        ChooseLanguage("LANGUAGE\n" + game.name + "\nINSTALLED NOW: " + LanguageName(installed_language) + "\n", plan.languages,
                       installed_language, "INSTALL THIS LANGUAGE");
    if (chosen.empty()) return;
    note("PWSTEAM language chosen=%s installed=%s", chosen.c_str(), installed_language.c_str());
    steam_ui_show(("LANGUAGE\n" + game.name + "\nCHOOSING THE DEPOTS FOR " + LanguageName(chosen) + "...").c_str(), nullptr);
    plan = orbisdesk::InstallPlan();
    if (!orbisdesk::PlanInstall(info, dlc_apps, licenses, chosen, note, &plan, adopted)) {
      steam_ui_show(("CANNOT CHANGE THE LANGUAGE\n" + game.name + "\n" + plan.failure + PAGE_FOOTER "O: BACK").c_str(), nullptr);
      steam_ui_wait(STEAM_UI_CIRCLE);
      return;
    }
    if (plan.language != chosen) {
      note("PWSTEAM language unavailable chosen=%s got=%s", chosen.c_str(), plan.language.c_str());
      steam_ui_show(("CANNOT CHANGE THE LANGUAGE\n" + game.name + "\nSTEAM HAS NO " + LanguageName(chosen) +
                     " CONTENT FOR THIS GAME ON THIS ACCOUNT." PAGE_FOOTER "O: BACK")
                        .c_str(),
                    nullptr);
      steam_ui_wait(STEAM_UI_CIRCLE);
      return;
    }
  }
  if (queue_add && !has_folder) {
    bool make_default = false;
    if (!ChooseStorage("ADD TO QUEUE\n" + game.name, "", &storage, plan.install_bytes, true, &make_default)) return;
    if (make_default) SaveDefaultStorageId(storage.id);
    root = orbisdesk::StorageGameRoot(storage, game.app);
  }
  if(!orbisdesk::GameStorageAvailable(storage)) {
    if (skipped) *skipped = queued != nullptr;
    return;
  }
  const bool again = orbisdesk::Installed(root);
  const auto space = orbisdesk::MeasureFreeSpace(root);
  note("PWSTEAM plan space ok=%d free=%llu", space.ok, static_cast<unsigned long long>(space.bytes));
  // each attempt of the measurement on a line of its own (a getfsstat list can be long)
  for (std::size_t from = 0; from < space.detail.size();) {
    const auto bar = space.detail.find(" | ", from);
    const auto part = space.detail.substr(from, bar == std::string::npos ? std::string::npos : bar - from);
    for (std::size_t at = 0; at < part.size(); at += 900) note("PWSTEAM plan space %s", part.substr(at, 900).c_str());
    from = bar == std::string::npos ? space.detail.size() : bar + 3;
  }
  // appinfo may leave a depot's download size out (0): unknown, not nothing to download
  std::string page = (queue_add ? "ADD TO DOWNLOAD QUEUE\n" : "INSTALL\n") + game.name +
                     "\nINSTALLED SIZE: " + Size(plan.install_bytes) + "\nDOWNLOAD: " +
                     (plan.download_bytes ? "UP TO " + Size(plan.download_bytes) : std::string("NOT GIVEN BY STEAM")) +
                     "\nFREE ON SELECTED STORAGE: " +
                     (space.ok ? Size(space.bytes) : std::string("COULD NOT BE MEASURED")) + "\nFOLDER: " + root + "\n";
  if (!space.ok)
    page += WARN_LINE "CHECK THE FREE SPACE IN SETTINGS - STORAGE. IF THE CONSOLE FILLS UP THE INSTALL STOPS "
            "WITH A MESSAGE AND WHAT WAS DOWNLOADED STAYS.\n";
  if (plan.languages.size() > 1 || !installed_language.empty() || asked != plan.language) {
    page += "LANGUAGE: " + LanguageName(plan.language);
    if (!installed_language.empty() && installed_language != plan.language)
      page += " (INSTALLED NOW: " + LanguageName(installed_language) + ")";
    else if (asked != plan.language)
      page += " (" + LanguageName(asked) + " IS NOT OFFERED FOR THIS GAME)";
    if (installed_language.empty() && plan.languages.size() > 1) page += " - SQUARE ON THE INSTALLED GAME CHANGES IT";
    page += "\n";
  }
  if (again && installed_language != plan.language)
    page += "ALREADY INSTALLED: X DOWNLOADS THE FILES OF THE NEW LANGUAGE AND VERIFIES THE REST. "
            "FILES ONLY THE OLD LANGUAGE USED STAY IN THE FOLDER.\n";
  else if (again) page += "ALREADY INSTALLED: X VERIFIES IT AND DOWNLOADS ONLY WHAT IS MISSING OR CHANGED.\n";
  if (queue_add) page += space.ok ? PAGE_FOOTER "X: ADD TO QUEUE     O: BACK"
                                  : PAGE_FOOTER "X: QUEUE ANYWAY     O: BACK";
  else if (!queued) page += space.ok ? PAGE_FOOTER "X: INSTALL     O: BACK" : PAGE_FOOTER "X: INSTALL ANYWAY     O: BACK";
  if (!queued) {
    steam_ui_show(page.c_str(), nullptr);
    if (steam_ui_wait(STEAM_UI_CROSS | STEAM_UI_CIRCLE) != STEAM_UI_CROSS) return;
  }
  // without a measurement, X is the user's word that the space is there
  const bool unmeasured_ok = queued ? queued->unmeasured_ok : !space.ok;
  if (queue_add) {
    QueuedInstallOptions options{storage.id, plan.language, unmeasured_ok};
    if (!QueueInstall(game.app, options)) {
      StorageMessage("DOWNLOAD QUEUE\nTHIS GAME IS ALREADY DOWNLOADING OR QUEUED, OR THE QUEUE IS FULL.");
      return;
    }
    if (!DownloadRunning()) queued_install_auto_start = true;
    StorageMessage("DOWNLOAD QUEUE\n" + game.name + " ADDED. ITS INSTALL CHOICES ARE SAVED.");
    return;
  }
  if (!orbisdesk::GameStorageAvailable(storage) || !orbisdesk::RememberGameStorage(game.app, storage, false)) {
    if (queued) {
      if (skipped) *skipped = true;
      note("PWSTEAM install_queue skipped app=%u reason=storage-record-failed", game.app);
      return;
    }
    StorageMessage("STORAGE UNAVAILABLE\nCOULD NOT SAVE THE INSTALL LOCATION.");
    return;
  }
  note("PWSTEAM install start again=%d unmeasured_ok=%d language=%s installed_language=%s", again, unmeasured_ok,
       plan.language.c_str(), installed_language.c_str());
  // gbe_fork's DLL would fail the verification and be replaced by Steam's: the game's own DLLs go
  // back first, and the emulator is turned on again once the install passed
  const bool emulator = orbisdesk::EmulatorEnabled(root);
  if (emulator) {
    std::string failure;
    // A restore that fails must not block the verification that repairs it (hardware 2026-11-26: GTA IV's restore
    // failed and Verify refused for that reason): the verification puts Steam's DLLs back over gbe_fork's, and with
    // the record gone the emulator is put on again afterwards from the game's files as they are then.
    if (!orbisdesk::RestoreEmulator(root, note, &failure)) {
      const bool forgot = orbisdesk::ForgetEmulator(root);
      note("PWSTEAM install emu_restore_failed forgot=%d errno=%d", forgot, forgot ? 0 : errno);
      if (!forgot) {
        if (queued) {  // no page in a queued run: it leaves the queue (RunQueuedInstall)
          if (skipped) *skipped = true;
          return;
        }
        steam_ui_show(("CANNOT VERIFY\n" + game.name + "\n" + failure + PAGE_FOOTER "O: BACK").c_str(), nullptr);
        steam_ui_wait(STEAM_UI_CIRCLE);
        return;
      }
    }
  }

  mkdir(root.c_str(), 0777);  // RunInstall makes it too; the language file goes in first
  if (!WriteText(root + "/" + kLanguageFile, plan.language + "\n", 0644))
    note("PWSTEAM install language_file write=0 errno=%d", errno);
  if (background_installs) {
    // Big Picture: the download runs on while the screens stay usable (Downloads shows it)
    StartDownload(context, session, game, plan, root, storage, unmeasured_ok, again, emulator);
    return;
  }
  std::atomic<bool> cancel{false}, done{false};
  orbisdesk::InstallProgress progress;
  orbisdesk::InstallResult result;
  std::thread runner([&] {
    result = orbisdesk::RunInstall(context.ca, *context.cm, session, plan, root, cancel, unmeasured_ok, &progress, note,
                                   [storage]{return orbisdesk::GameStorageAvailable(storage);}, DownloadWorkers());
    done = true;
  });
  steam_ui_take();
  // what the last few seconds did: fetching from Steam, or only finding chunks already in place
  std::uint64_t window_fetched = 0;
  auto window_start = std::chrono::steady_clock::now();
  double rate = 0;  // bytes fetched per second over the last window
  bool fetching = false;
  while (!done.load()) {
    if (steam_ui_take() & STEAM_UI_CIRCLE) cancel = true;
    const auto total = progress.total_bytes.load(), placed = progress.done_bytes.load();
    const auto fetched = progress.fetched_bytes.load(), reused = progress.reused_bytes.load();
    const auto now = std::chrono::steady_clock::now();
    const auto window_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - window_start).count();
    if (window_ms >= 3000) {
      rate = static_cast<double>(fetched - window_fetched) * 1000.0 / static_cast<double>(window_ms);
      fetching = fetched != window_fetched;
      window_fetched = fetched;
      window_start = now;
    }
    std::string text = "INSTALLING\n" + game.name + "\n";
    if (cancel.load()) text += "PAUSING...\n";
    else if (progress.phase.load() == 0) text += "PREPARING...\n";
    else if (progress.phase.load() == 2) text += "CHECKING THE EXECUTABLE...\n";
    else {
      text += fetching ? "DOWNLOADING FROM STEAM\n" : "VERIFYING WHAT IS ALREADY ON THE CONSOLE\n";
      text += "PROGRESS: " + Size(placed) + " OF " + Size(total) + " - " + std::to_string(total ? placed * 100 / total : 0) +
              "%\n";
      text += "ALREADY THERE AND CORRECT: " + Size(reused) + "\n";
      text += "DOWNLOADED NOW: " + Size(fetched) + "\n";
      text += "FILES DONE: " + std::to_string(progress.files_done.load()) + " OF " +
              std::to_string(progress.files_total.load()) + "\n";
      if (fetching) text += "SPEED: " + Size(static_cast<std::uint64_t>(rate)) + "/S\n";
    }
    text += PAGE_FOOTER "O: PAUSE. WHAT WAS DOWNLOADED STAYS AND THE NEXT INSTALL RESUMES IT.";
    steam_ui_show(text.c_str(), nullptr);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
  }
  runner.join();
  page = FinishInstall(game, plan, root, storage, result, emulator);
  if (result.ok) ++installs->ok;
  else if (result.canceled) ++installs->paused;
  else ++installs->failed;
  page += PAGE_FOOTER "O: BACK TO THE LIBRARY";
  steam_ui_show(page.c_str(), nullptr);
  steam_ui_wait(STEAM_UI_CIRCLE);
}

// TRIANGLE asks before signing out, the way OPTIONS asks before uninstalling: a stray press used to
// drop the saved session at once. Only X goes on; O keeps the session.
bool ConfirmSignOut() {
  note("PWSTEAM sign_out page");
  steam_ui_show("SIGN OUT\n" WARN_LINE "THIS DELETES THE SAVED STEAM SESSION FROM THIS CONSOLE. TO USE THE CLIENT AGAIN "
                "YOU HAVE TO SIGN IN AGAIN WITH THE STEAM APP.\n"
                "INSTALLED GAMES AND THEIR SHORTCUTS STAY."
                PAGE_FOOTER "X: SIGN OUT     O: STAY SIGNED IN",
                nullptr);
  const bool confirmed = steam_ui_wait(STEAM_UI_CROSS | STEAM_UI_CIRCLE) == STEAM_UI_CROSS;
  note("PWSTEAM sign_out %s", confirmed ? "confirmed" : "canceled");
  return confirmed;
}

// The removal's progress page (RemoveGameFolder calls it every few hundred files).
std::string uninstall_name;
void UninstallProgress(std::uint64_t files) {
  steam_ui_show(("UNINSTALLING\n" + uninstall_name + "\nFILES DELETED: " + std::to_string(files) + "\n").c_str(), nullptr);
}

// OPTIONS on an installed game's page: after the user confirms, its folder (with the install record)
// and the shortcuts S5 made go. True when the game is gone; a failure stays on screen with what is left.
bool UninstallGame(const Game& game, const orbisdesk::InstalledRecord& record) {
  const std::string root = GameRoot(game.app);
  note("PWSTEAM uninstall page app=%u", game.app);
  steam_ui_show(("UNINSTALL\n" + game.name + "\nSIZE: " + Size(record.bytes) + "\nFOLDER: " + root +
                 "\n" WARN_LINE "THIS DELETES THE WHOLE FOLDER AND THE SHORTCUTS OF THE GAME ON THE DESKTOP AND IN START. "
                 "IT CANNOT BE UNDONE: TO PLAY IT AGAIN IT HAS TO BE DOWNLOADED AGAIN.\n"
                 "SAVES THE GAME KEEPS IN ITS OWN FOLDER ARE DELETED TOO. SAVES IN THE DOCUMENTS OR APPDATA OF THE "
                 "ORBISDESK USER STAY."
                 PAGE_FOOTER "X: UNINSTALL     O: KEEP IT")
                    .c_str(),
                nullptr);
  if (steam_ui_wait(STEAM_UI_CROSS | STEAM_UI_CIRCLE) != STEAM_UI_CROSS) {
    note("PWSTEAM uninstall canceled");
    return false;
  }
  note("PWSTEAM uninstall confirmed bytes=%llu", static_cast<unsigned long long>(record.bytes));
  uninstall_name = game.name;
  UninstallProgress(0);
  const auto start = std::chrono::steady_clock::now();
  const auto removed = orbisdesk::RemoveGameFolder(root, note, UninstallProgress);
  const auto ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
  // the shortcuts only once the game is gone: a removal that stopped leaves the game installed and its
  // shortcuts in place, and OPTIONS can try again
  orbisdesk::ShortcutRemoval links;
  bool valve_library_removed=true;
  if (removed.ok) {
    if(orbisdesk::PathExists(std::string(kValveClientFolder)+"/steamapps"))
      valve_library_removed=orbisdesk::UnregisterValveSteamGame(record,root,kValveClientFolder);
    links = orbisdesk::RemoveGameShortcuts(game.app, game.name);
    orbisdesk::ForgetGameStorage(game.app);
  }
  note("PWSTEAM uninstall done ok=%d ms=%lld shortcuts_prefix=%d desktop=%s start=%s shortcut_errno=%d", removed.ok,
       static_cast<long long>(ms), links.prefix, removed.ok ? links.desktop.c_str() : "kept",
       removed.ok ? links.start.c_str() : "kept", links.error);
  if(removed.ok)note("PWSTEAM uninstall valve_library_removed=%d",valve_library_removed);
  std::string page;
  if (removed.ok) {
    page = "UNINSTALLED\n" + game.name + "\nDELETED: " + std::to_string(removed.files) + " FILES IN " +
           std::to_string(removed.folders + 1) + " FOLDERS.\n";
    if(!valve_library_removed)page+="\n" WARN_LINE "THE STEAM CLIENT'S INSTALLED-GAME ENTRY COULD NOT BE REMOVED.\n";
    const auto said = [](const std::string& where, const std::string& state) {
      if (state == "removed") return where + ": SHORTCUT DELETED.\n";
      if (state == "absent") return where + ": NO SHORTCUT.\n";
      if (state == "not_ours") return where + ": A SHORTCUT WITH THIS NAME POINTS ELSEWHERE AND WAS KEPT.\n";
      return std::string(WARN_LINE) + where + ": THE SHORTCUT COULD NOT BE DELETED.\n";
    };
    if (links.prefix) page += said("DESKTOP", links.desktop) + said("START - PROGRAMS - STEAM", links.start);
  } else {
    page = "NOT UNINSTALLED\n" + game.name + "\n" WARN_LINE + std::to_string(removed.failures) +
           (removed.failures == 1 ? " ITEM" : " ITEMS") + " COULD NOT BE DELETED. FIRST: " +
           (removed.first_failure.empty() ? std::string(".") : removed.first_failure) + " - ERROR " +
           std::to_string(removed.first_errno) + ".\n" + "DELETED BEFORE IT STOPPED: " + std::to_string(removed.files) +
           " FILES. THE GAME STAYS IN THE LIST AS INSTALLED AND ITS SHORTCUTS STAY: OPTIONS ON ITS PAGE TRIES AGAIN.\n";
  }
  steam_ui_show((page + PAGE_FOOTER "O: BACK TO THE LIBRARY").c_str(), nullptr);
  steam_ui_wait(STEAM_UI_CIRCLE);
  return removed.ok;
}

#include "steam_bigpicture.inc.cpp"

// A failure before the library, on screen until O: inside OrbisDesk the client would otherwise
// vanish back to the desktop without a word.
int StartFailed(const std::string& why) {
  steam_ui_started();  // a page of its own: the start ended, it didn't crash
  steam_ui_show(("STEAM COULD NOT START\n" + why + PAGE_FOOTER "O: EXIT").c_str(), nullptr);
  steam_ui_wait(STEAM_UI_CIRCLE);
  // a Big Picture start has no desktop behind the client: the desktop's start instead
  if (BigPictureBoot() && pw_hw_restart_mode) {
    note("PWSTEAM start_failed restart to=desktop");
    pw_hw_restart_mode("desktop");
  }
  return kFail;
}

// ---- the native network's start, guarded (hardware 2026-11-25/26) ----
// On the user's console every start of the client aborted inside Playden's InitializeNativeNetwork (libSceNet
// and the loopback preflight, patches 0003/0006): a libkernel abort in a Big Picture start, a SIGBUS in one opened
// from the desktop, the whole title down each time, a console restart didn't help. Patch 0007 logs each step;
// here a fatal signal on this thread during that start is turned into a failure page and the title stays up.
// Another thread's signal goes on to the handler that was there (Wine's, the title's crash handler).
const char* net_step = "none";
int net_step_value = 0;
extern "C" void orbisdesk_steam_net_step(const char* step, int value) {
  net_step = step ? step : "?";
  net_step_value = value;
  // each step fsynced only with traces; a failed start names the last one (start_failed)
  if (pw_trace_on()) note("PWSTEAM net step=%s value=%d", net_step, value);
}

// _setjmp/_longjmp, both the toolchain's static libc (musl), and the signal mask by hand: sigsetjmp resolves to
// libkernel's (FreeBSD jmp_buf) while siglongjmp resolves to musl's, and that pair jumped to rip=0 in 04.85
// (run-0192). pthread_sigmask is libkernel's, with the FreeBSD sigset_t of the overlay headers.
jmp_buf net_guard_jump;
pthread_t net_guard_thread;
volatile sig_atomic_t net_guard_armed = 0;
// A caught start leaves Playden's std::call_once flags in the network start mid-call: running it again in this
// title would wait on them for ever, so a later start fails at once with the first one's signal.
int net_guard_caught = 0;
const int kGuardedSignals[] = {SIGABRT, SIGBUS, SIGSEGV, SIGILL, SIGFPE};
struct sigaction net_guard_previous[sizeof(kGuardedSignals) / sizeof(kGuardedSignals[0])];

void NetGuardHandler(int sig, siginfo_t* info, void* context) {
  if (net_guard_armed && pthread_equal(pthread_self(), net_guard_thread)) {
    net_guard_armed = 0;
    _longjmp(net_guard_jump, sig);
  }
  for (std::size_t i = 0; i < sizeof(kGuardedSignals) / sizeof(kGuardedSignals[0]); ++i) {
    if (kGuardedSignals[i] != sig) continue;
    const struct sigaction& previous = net_guard_previous[i];
    if (previous.sa_flags & SA_SIGINFO) {
      if (previous.sa_sigaction) previous.sa_sigaction(sig, info, context);
      return;
    }
    if (previous.sa_handler == SIG_IGN) return;
    if (previous.sa_handler != SIG_DFL && previous.sa_handler) {
      previous.sa_handler(sig);
      return;
    }
    // the default action: put it back and let the signal do what it would have done
    sigaction(sig, &previous, nullptr);
    raise(sig);
    return;
  }
}

// InitializeNativeNetwork, with the fatal signals of this thread caught; *signal_caught: 0 or the signal.
bool GuardedNetworkStart(int* signal_caught) {
  *signal_caught = net_guard_caught;
  if (net_guard_caught) return false;
  sigset_t mask;
  pthread_sigmask(SIG_SETMASK, nullptr, &mask);
  struct sigaction guard;
  memset(&guard, 0, sizeof(guard));
  guard.sa_sigaction = NetGuardHandler;
  guard.sa_flags = SA_SIGINFO | SA_ONSTACK;
  sigemptyset(&guard.sa_mask);
  const std::size_t count = sizeof(kGuardedSignals) / sizeof(kGuardedSignals[0]);
  for (std::size_t i = 0; i < count; ++i) sigaction(kGuardedSignals[i], &guard, &net_guard_previous[i]);
  net_guard_thread = pthread_self();
  volatile bool net = false;
  const int sig = _setjmp(net_guard_jump);
  if (sig == 0) {
    net_guard_armed = 1;
    net = steam::internal::InitializeNativeNetwork();
  } else {
    // out of the handler by the jump: the caught signal is still blocked on this thread
    pthread_sigmask(SIG_SETMASK, &mask, nullptr);
    net_guard_caught = sig;
  }
  net_guard_armed = 0;
  for (std::size_t i = 0; i < count; ++i) sigaction(kGuardedSignals[i], &net_guard_previous[i], nullptr);
  *signal_caught = sig;
  return sig == 0 && net;
}

int Run() {
  // the screen first, so every later step can say what it is doing
  if (steam_ui_open(note)) return kFail;
  steam_ui_show("ORBISDESK\nSTARTING...", nullptr);  // it also opens for Epic and GOG games and shortcuts
  if (!ClockCheck()) return StartFailed("THE CONSOLE CLOCK DOES NOT RUN AS EXPECTED.");
  Context context;
  context.data = DATA_DIR;
  int error = 0;
  if (!ReadAll(CA_BUNDLE, &context.ca, &error) || context.ca.empty()) {
    note("PWSTEAM ca bundle=%s read failed errno=%d", CA_BUNDLE, error);
    return StartFailed("THE CERTIFICATE BUNDLE IS MISSING: " CA_BUNDLE);
  }
  {
    mbedtls_x509_crt roots;
    mbedtls_x509_crt_init(&roots);
    const int parsed = mbedtls_x509_crt_parse(&roots, reinterpret_cast<const unsigned char*>(context.ca.c_str()),
                                              context.ca.size() + 1);
    int count = 0;
    for (const mbedtls_x509_crt* c = &roots; c && c->raw.len; c = c->next) ++count;
    mbedtls_x509_crt_free(&roots);
    note("PWSTEAM ca bytes=%zu roots=%d parse_rc=%d", context.ca.size(), count, parsed);
    if (count == 0) return StartFailed("THE CERTIFICATE BUNDLE HAS NO USABLE ROOTS.");
  }
  int net_signal = 0;
  const bool net = GuardedNetworkStart(&net_signal);
  if (net_signal) {
    note("PWSTEAM net start_failed signal=%d step=%s value=%d", net_signal, net_step, net_step_value);
    return StartFailed("THE CONSOLE NETWORK FAILED WHILE STARTING (SIGNAL " + std::to_string(net_signal) + " AT " +
                       Upper(net_step) + "). STEAM STAYS CLOSED; ORBISDESK KEEPS RUNNING.");
  }
  note("PWSTEAM net init=%d", net);
  if (!net) return StartFailed("THE CONSOLE NETWORK COULD NOT BE USED.");

  // access() against open() on the data folder, which exists: S4 01.09 found access() failing for
  // every path, so existence is tested by opening (orbisdesk::PathExists)
  {
    errno = 0;
    const int access_rc = access(context.data.c_str(), F_OK);
    const int access_errno = access_rc ? errno : 0;
    note("PWSTEAM fs probe path=%s access=%d errno=%d open=%d", context.data.c_str(), access_rc, access_errno,
         orbisdesk::PathExists(context.data));
  }

  // 3: the notice, once per console
  const std::string accepted = context.data + "/notice-accepted";
  if (!orbisdesk::PathExists(accepted)) {
    steam_ui_show(kNoticePage, nullptr);
    const unsigned answer = steam_ui_wait(STEAM_UI_CROSS | STEAM_UI_CIRCLE);
    note("PWSTEAM notice answer=%s", answer == STEAM_UI_CROSS ? "accepted" : "declined");
    if (answer != STEAM_UI_CROSS) return kDeclined;
    note("PWSTEAM notice saved=%d", WriteText(accepted, std::to_string(time(nullptr)) + "\n", 0600));
  } else {
    note("PWSTEAM notice already_accepted=1");
  }

  std::string seed;
  if (!DeviceSeed(context.data, &seed)) {
    note("PWSTEAM device seed failed errno=%d", errno);
    return kFail;
  }
  steam::SetCmLog([](const std::string& line) {
    // license lines name packages, which is the library: counts only
    if (line.find("package=") != std::string::npos || line.find("_packages=") != std::string::npos) return;
    note("PWSTEAM cm %s", line.c_str());
  });
  context.http = std::make_unique<steam::HttpClient>(context.ca);
  if (InOrbisDesk() && ReleaseUpdateStatus().phase == ReleaseUpdatePhase::kIdle)
    StartReleaseUpdateJob(context.ca, false);  // begin during startup; Settings/top bar display the result later
  steam::CmClientHooks hooks;
  steam::HttpClient* http = context.http.get();
  hooks.app_info = [http](const steam::HttpRequest& request, const std::atomic<bool>& c) { return http->Perform(request, c); };
  hooks.directory = [http](const steam::HttpRequest& request, const std::atomic<bool>& c) { return http->Perform(request, c); };
  const std::string ca = context.ca;
  hooks.transport = [ca]() -> std::unique_ptr<steam::MessageTransport> {
    return std::make_unique<steam::WebSocketClient>(ca);
  };
  hooks.unix_now = [] { return static_cast<std::uint64_t>(time(nullptr)); };
  hooks.deadline_ms = 60'000;
  context.cm = std::make_unique<steam::CmClient>(hooks, steam::MakeDeviceIdentity(seed));
  steam::ZeroizeSecret(seed);
  context.auth = std::make_unique<steam::AuthClient>(context.ca);
  steam::CmClient* cm = context.cm.get();
  context.auth->SetCmRenewal([cm](const playden::StoredSession& session, const std::atomic<bool>& cancel) {
    return Renew(*cm, session, cancel);
  });
  context.auth->SetFailureReport([](const char* method, long http_status, int eresult) {
    note("PWSTEAM auth refused method=%s http=%ld eresult=%d", method, http_status, eresult);
  });
  context.auth->SetSignInReport([](long long persistence, std::uint64_t lifetime) {
    note("PWSTEAM auth signed_in persistence=%lld lifetime_s=%llu", persistence, static_cast<unsigned long long>(lifetime));
  });

  // 4-5: a saved session, else a sign-in
  const orbisdesk::SessionFile file(context.data);
  auto session = Restore(context, file);
  if (!session && online_opened_client) {
    // opened for an Online game's shortcut, tile or steam://run: no QR sign-in in its place, a page that says why
    note("PWSTEAM online request signed_in=0");
    steam_ui_started();
    steam_ui_show("STEAM ONLINE\nSTEAM IS NOT SIGNED IN ON THIS CONSOLE. OPEN STEAM IN ORBISDESK, SIGN IN, THEN START "
                  "THE GAME AGAIN." PAGE_FOOTER "O: BACK",
                  nullptr);
    steam_ui_wait(STEAM_UI_CIRCLE);
    FailOnlineRequest("");
    return kDeclined;
  }
  if (!session) {
    // no saved session (never signed in, signed out, or Steam revoked it): no library of a past one
    DeleteLibraryCache(LIBRARY_CACHE);
    if (BigPictureStartup()) {
      // OrbisDesk opened into Big Picture with nobody signed in: the desktop instead of a sign-in nobody asked
      // for (ClientRun restarts into it); Start's "Steam Big Picture" opens the sign-in from there
      note("PWSTEAM signin skipped reason=bigpicture_startup");
      return kDeclined;
    }
    session = SignIn(context);
    if (!session) {
      note("PWSTEAM signin none");
      return kDeclined;
    }
    Secret(session->account_name);
    Secret(session->refresh_token);
    Secret(session->access_token);
    note("PWSTEAM session save=%s", orbisdesk::SessionFileErrorName(file.Save(*session)));
  }
  note("PWSTEAM signed_in=1");

  // 6: the library, 7: the list and installs
  // the last load's list at once when this account has one, Steam asked again behind it
  Library library;
  if (auto cached = ReadLibraryCache(LIBRARY_CACHE, session->steam_id)) {
    library = BuildLibrary(*cached, false);
    trace_note("PWSTEAM library cache hit owned=%zu windows=%zu", library.owned, library.games.size());
    StartLibraryRefresh(context, *session);
  } else {
    trace_note("PWSTEAM library cache none account=%d", session->steam_id != 0);
    steam_ui_show("SIGNED IN\nLOADING THE LIBRARY...", nullptr);
    LibraryCache raw;
    bool complete = false;
    const std::atomic<bool> no_cancel{false};
    library = LoadLibrary(context, *session, no_cancel, &raw, &complete);
    if (complete) {
      const bool wrote = WriteLibraryCache(LIBRARY_CACHE, raw, session->steam_id);
      if (!wrote || pw_trace_on()) note("PWSTEAM library cache write=%d", wrote);
    }
  }
  Installs installs;
  bool sign_out = false;
  if (library.error == steam::LibraryError::kNone) {
    RefreshAllLaunchPlans(library);  // steam://run and the SteamStub shortcuts start what Play would
    sign_out = BigPictureShell(context, *session, library, &installs);
    // before the session and the library go: the background load must not outlive them
    JoinLibraryRefresh(true);
    library_refresh.reset();
  } else {
    steam_ui_started();
    steam_ui_show((std::string("COULD NOT LOAD THE LIBRARY\nERROR: ") + LibraryErrorName(library.error) +
                   PAGE_FOOTER "O: EXIT     TRIANGLE: SIGN OUT ON THIS CONSOLE").c_str(),
                  nullptr);
    sign_out = steam_ui_wait(STEAM_UI_CIRCLE | STEAM_UI_TRIANGLE) == STEAM_UI_TRIANGLE && ConfirmSignOut();
  }
  note("PWSTEAM installs ok=%d failed=%d paused=%d", installs.ok, installs.failed, installs.paused);
  if (sign_out) {
    StopSteamHostNow("sign_out");  // the host is signed in with this account: it goes with the session
    file.Clear();
    DeleteLibraryCache(LIBRARY_CACHE);
    note("PWSTEAM signed_out=1");
    steam_ui_show("SIGNED OUT\nTHE SAVED SESSION WAS DELETED FROM THIS CONSOLE.", nullptr);
    sleep(2);
  }
  steam::ZeroizeSecret(session->refresh_token);
  steam::ZeroizeSecret(session->access_token);
  return library.error == steam::LibraryError::kNone && !installs.failed ? kPass : kFail;
}

// One run of the client, from the log's first line to its last; the screen is closed at the end.
int ClientRun() {
  mkdir("/data/orbisdesk", 0777);
  mkdir(DATA_DIR, 0700);
  // the previous run's log is kept beside it (S4 01.10 overwrote the end of 01.09's install)
  rename(STEAM_LOG, STEAM_LOG_PREVIOUS);
  log_fd = open(STEAM_LOG, O_WRONLY | O_CREAT | O_TRUNC, 0666);
  note("PWSTEAM client " CLIENT_VERSION " start log=%s data=%s games=%s", STEAM_LOG, DATA_DIR, GAMES_DIR);
  // an Online Play's account handoff the host never read (the title ended while the host was starting)
  if (orbisdesk::steamhost::RemoveStaleHandoff(DATA_DIR)) note("PWSTEAM valve_host stale_handoff_removed=1");
#if !defined(STEAM_HOST) && !defined(STEAM_UI_HOSTED)
  note("PWSTEAM sysmodule_net rc=0x%08x", static_cast<unsigned>(sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NET)));
#endif
  const int rc = Run();
  note("PWSTEAM client " CLIENT_VERSION " result=%s", rc == kPass ? "pass" : rc == kDeclined ? "declined" : "fail");
#ifdef STEAM_UI_HOSTED
  // A Big Picture start's Explorer has no taskbar, Start or icons: a client that ends there (signed out, the
  // sign-in cancelled, the library not loaded) would leave an empty screen. The title restarts into the
  // desktop once instead; startup.ini keeps Big Picture for the next start.
  if (BigPictureBoot() && pw_hw_restart_mode) {
    if (DownloadRunning()) {
      Installs paused;
      PauseDownload(&paused);
    }
    JoinLibraryRefresh(true);
    Splash("OPENING THE DESKTOP");
    note("PWSTEAM bigpicture restart to=desktop after=client_end");
    const char* reply = pw_hw_restart_mode("desktop");
    note("PWSTEAM bigpicture restart failed reply=%s", reply ? reply : "(none)");
  }
#endif
  note("PWSTEAM client " CLIENT_VERSION " end");
  ForgetSecrets();
  steam_ui_close();
  if (log_fd >= 0) close(log_fd);
  log_fd = -1;
  return rc;
}

}  // namespace

#ifdef STEAM_UI_HOSTED
// OrbisDesk's side (native/hw_pad.c's "<steam-open>" request, from the Start menu's "Open Steam Client"
// or the Desktop link): the client on a thread of its own, the desktop back when it ends. Its answer
// goes back to the request: "opened", "busy" (already open) or "error <what>".
namespace {
std::atomic<bool> client_running{false};
bool root_mode = false;
void* ClientThread(void*) {
  ClientRun();
  // under the request lock: a request either finds the client running (and is answered by it, or here) or opens it
  std::lock_guard<std::mutex> hold(online_lock);
  client_running = false;
  online_opened_client = false;
  if (online_pending.token) {
    note("PWSTEAM online request app=%u dropped=1", online_pending.app);
    OnlineReply(online_pending.token, "failed Steam closed before the game could start.");
    online_pending = {};
  }
  // one taken and not answered (the client ended during its game): a tile's steam-open must not wait for ever
  if (const unsigned token = online_inflight.exchange(0)) OnlineReply(token, "failed");
  return nullptr;
}
}  // namespace

// OrbisDesk's ROOT mode (GoldHEN's jailbreak, native/wine_hardware.c W228): only logged here; the free
// space measurement tries the same calls either way. Weak, so the client links without it.
extern "C" int pw_hw_root_mode(void) __attribute__((weak));

namespace {
// the client's thread, once client_running was set: false when it could not start
bool StartClientThread() {
  root_mode = pw_hw_root_mode && pw_hw_root_mode();
  pthread_t thread;
  pthread_attr_t attributes;
  pthread_attr_init(&attributes);
  pthread_attr_setstacksize(&attributes, 2 << 20);
  pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
  const int rc = pthread_create(&thread, &attributes, ClientThread, nullptr);
  pthread_attr_destroy(&attributes);
  if (rc) client_running = false;
  return !rc;
}
}  // namespace

extern "C" const char* pw_hw_steam_open(void) {
  if (client_running.exchange(true)) {
    // Big Picture behind a game it started: the overlay's Steam entry (or Start) brings it back
    if (steam_ui_hidden()) {
      steam_ui_request_show();
      return "opened";
    }
    return "busy";
  }
  return StartClientThread() ? "opened" : "error thread";
}

// Issue 278: KEY MAPPING's R1 and STEAM APP (native/hw_overlay.c, weak there), steam_layouts.inc.cpp
extern "C" int pw_steam_layout_fetch(const char* exe_windows, char* message, size_t size) {
  if (!exe_windows || !message || !size) return -1;
  return OverlayLayoutFetch(exe_windows, message, size);
}
// `set` 0xffffffff (issue 386): clear it
extern "C" unsigned pw_steam_layout_app(const char* exe_windows, unsigned set) {
  return exe_windows ? OverlayLayoutApp(exe_windows, set == kLayoutAppClear ? set : set & 0x7fffffffu) : 0;
}

// 05.84: a launch mode the overlay's STEAM tab kept for a Steam game started from its tile or shortcut
// (native/hw_overlay.c when the game closes, native/wine_hardware.c's tile claim before it starts): applied here, as
// Triangle on its page would, while the client stays closed (claimed meanwhile, its pages only logged). With the client
// open it waits for the game's next Play there. 1 applied, 0 nothing to do (or the client is open), -1 failed.
extern "C" int pw_hw_steam_apply_pending(unsigned long app) {
  if (!app || app >= 0x80000000ul) return 0;
  Game game;
  game.app = static_cast<std::uint32_t>(app);
  game.name = LaunchModesName(game.app);
  if (game.name.empty()) return 0;  // the shortcuts are named after it: Big Picture applies it at Play
  if (client_running.exchange(true)) {
    steam_ui_poke();  // 05.87: Big Picture is open: its game page takes it at once (GameScreen)
    return 0;
  }
  steam_ui_quiet = 1;
  const int rc = ApplyPendingLaunchMode(game);
  steam_ui_quiet = 0;
  client_running = false;
  return rc;
}

// "<steam-online> <app> <token>" from C:\orbis\steam-open.exe (native/hw_pad.c): an Online game's shortcut, tile or
// steam://run. Kept for Big Picture (TakeOnlineRequest), which opens for it when it isn't open, or comes back over
// whatever it was behind. "accepted", then the answer in kOnlineReply; "busy" while another request waits.
extern "C" const char* pw_hw_steam_online(const char* request) {
  unsigned long app = 0, token = 0;
  if (!request || sscanf(request, "%lu %lu", &app, &token) != 2 || !app || app > 0xfffffffful || !token ||
      token > 0xfffffffful)
    return "error request";
  std::lock_guard<std::mutex> hold(online_lock);
  if (online_pending.token) return "busy";
  online_pending.app = static_cast<std::uint32_t>(app);
  online_pending.token = static_cast<unsigned>(token);
  if (!client_running.exchange(true)) {
    online_opened_client = true;
    if (!StartClientThread()) {
      online_pending = {};
      online_opened_client = false;
      return "error thread";
    }
  } else {
    steam_ui_request_show();  // a hidden client comes back; a shown one takes the request at its next turn
  }
  return "accepted";
}

// "<steam-online-end> <token>": the game steam-open started for this request has gone (or never started)
extern "C" const char* pw_hw_steam_online_end(const char* request) {
  unsigned long token = 0;
  if (!request || sscanf(request, "%lu", &token) != 1 || !token || token > 0xfffffffful) return "error request";
  online_ended = static_cast<unsigned>(token);
  steam_ui_poke();
  return "ok";
}

// Playden's native_network.cpp (patch 0003): Wine has already called sceNetInit in this title, so the
// second call's error is expected.
extern "C" bool orbisdesk_steam_net_shared(int rc) {
  note("PWSTEAM net sceNetInit rc=0x%08x shared=1 root=%d", static_cast<unsigned>(rc), root_mode);
  return true;
}
#else
// The standalone title owns libSceNet: a failing sceNetInit is a failure.
extern "C" bool orbisdesk_steam_net_shared(int rc) {
  note("PWSTEAM net sceNetInit rc=0x%08x shared=0", static_cast<unsigned>(rc));
  return false;
}

int main(int argc, char** argv) {
  (void)argc;
  (void)argv;
#ifndef STEAM_HOST
  pw_brand_prepare_state();
#endif
  return ClientRun();
}
#endif
