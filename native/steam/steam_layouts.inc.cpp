// SPDX-License-Identifier: GPL-3.0-or-later
// Included by steam_bigpicture.inc.cpp before PlayGame. Issue 278: a game's Steam Input community layout, fetched
// once at Play for KEY MAPPING's READ FROM STEAM (R1, native/hw_overlay.c map_steam).
//
// Steam keeps community controller layouts as Workshop files of its "Steam Controller Configs" app (241100),
// each tagged with the game it is for (a key-value tag app=<game's app id>). Steam's own client lists them with
// PublishedFile.QueryFiles over its signed-in CM session, as here: matching file type 15 (controller bindings),
// ranked by vote. QueryFiles answers with the files' ids only (06.05 on the console: result and id); their
// details come from the Web API's public ISteamRemoteStorage/GetPublishedFileDetails (no key). Each file_url is the layout itself, a text KeyValues file. The first of the top
// kLayoutCandidates that gives keyboard keys (steam_input_padmap.h, the overlay's converter) is saved as
// C:\orbis\steam-layouts\<exe name, lower case>.vdf; a layout made of gamepad bindings only gives none. A game with
// no such layout gets <exe>.none and is asked again after kLayoutRetryDays. Issue 386: a shared launcher's (DOSBox.exe)
// files are its install's, <exe>@<install> (native/hw_install_key.h); an install without its own app or layout reads
// the launcher's, and KEY MAPPING's STEAM APP can clear the one it shows.
// A game that reads the pad as XInput itself (native/hw_pad.c marks its EXE <exe>.xinput there after half a
// minute of game mode) is never asked for one: a layout's keys and mouse would only take its own controller
// support away (Titan Quest, 06.57).
#include "steam_input_padmap.h"
// steam/backend/json.h: included by steam_client.cpp at its top (this file is inside its namespace)

namespace {

#ifndef STEAM_LAYOUT_DIR  // a host test points it elsewhere
#define STEAM_LAYOUT_DIR "/data/wine-prefix/drive_c/orbis/steam-layouts"
#endif
constexpr char kLayoutDir[] = STEAM_LAYOUT_DIR;
constexpr std::uint32_t kLayoutAppClear = 0xffffffffu;  // OverlayLayoutApp's `set`: clear it
constexpr std::uint32_t kControllerConfigsApp = 241100;
constexpr std::uint32_t kMatchingControllerBindings = 15;  // k_PFI_MatchingFileType_ControllerBindings
constexpr int kLayoutCandidates = 5;
constexpr int kLayoutRetryDays = 3;
constexpr std::uint32_t kLayoutQueryMs = 8000;
// All of one fetch, query and downloads: Play waits for it before the game starts; R1 runs on its own thread
constexpr std::uint32_t kLayoutPlayBudgetMs = 15000;
constexpr std::uint32_t kLayoutOverlayBudgetMs = 45000;

struct LayoutFile {
  std::uint64_t id = 0;
  std::uint64_t size = 0;
  std::string url, title;
};

std::string LayoutName(const std::string& exe_windows) {
  char key[HW_INSTALL_KEY_MAX];
  hw_install_key(exe_windows.c_str(), key, sizeof(key));
  std::string base = key;
  for (auto& c : base) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
  return base;
}
// Issue 386: the launcher's own name for an install's ("dosbox.exe@gog-1207658730" -> "dosbox.exe"); "" for others
std::string LayoutShared(const std::string& name) {
  char shared[HW_INSTALL_KEY_MAX];
  return hw_install_shared_of(name.c_str(), shared, sizeof(shared)) ? std::string(shared) : std::string();
}

// Printable ASCII only, for a log line (titles are written by Steam users)
std::string LogSafe(const std::string& text) {
  std::string out;
  for (const unsigned char c : text)
    if (out.size() < 80) out += c >= 0x20 && c < 0x7f && c != '"' ? static_cast<char>(c) : '?';
  return out;
}

// CPublishedFile_QueryFiles_Request (steammessages_publishedfile.steamclient.proto)
std::vector<std::uint8_t> LayoutQuery(std::uint32_t app) {
  steam::proto::Writer kv;
  kv.AddString(1, "app");
  kv.AddString(2, std::to_string(app));
  steam::proto::Writer query;
  query.AddVarint(1, 0);  // query_type: k_PublishedFileQueryType_RankedByVote
  query.AddVarint(2, 1);  // page
  query.AddVarint(3, kLayoutCandidates);  // numperpage
  query.AddVarint(5, kControllerConfigsApp);  // appid: the consumer app
  query.AddVarint(12, kMatchingControllerBindings);  // filetype
  query.AddMessage(34, kv);  // required_kv_tags
  return query.ok() ? query.bytes() : std::vector<std::uint8_t>();
}

// CPublishedFile_QueryFiles_Response: total (1), publishedfiledetails (2): publishedfileid (2, a varint on the
// console's 06.05 run; fixed64 taken too), file_size (8), file_url (10), title (16) when Steam includes them
std::vector<LayoutFile> LayoutResults(const std::vector<std::uint8_t>& reply, std::uint32_t* total) {
  std::vector<LayoutFile> files;
  steam::proto::Reader reader(reply);
  steam::proto::Field field;
  while (reader.Next(&field)) {
    if (field.number == 1 && field.wire_type == steam::proto::WireType::kVarint) *total = static_cast<std::uint32_t>(field.value);
    if (field.number != 2 || field.wire_type != steam::proto::WireType::kLengthDelimited) continue;
    steam::proto::Reader details;
    if (!reader.Submessage(field, &details)) break;
    LayoutFile file;
    steam::proto::Field item;
    while (details.Next(&item)) {
      if (item.number == 2 && (item.wire_type == steam::proto::WireType::kFixed64 ||
                                item.wire_type == steam::proto::WireType::kVarint)) file.id = item.value;
      else if (item.number == 8 && item.wire_type == steam::proto::WireType::kVarint) file.size = item.value;
      else if (item.number == 10 && item.wire_type == steam::proto::WireType::kLengthDelimited) file.url = item.AsString();
      else if (item.number == 16 && item.wire_type == steam::proto::WireType::kLengthDelimited) file.title = item.AsString();
    }
    files.push_back(std::move(file));
  }
  return files;
}

std::uint64_t JsonNumber(const steam::json::Value* value) {
  if (!value) return 0;
  if (value->is_number()) return value->AsUint64().value_or(0);
  return value->is_string() ? std::strtoull(value->text().c_str(), nullptr, 10) : 0;
}

// GetPublishedFileDetails' form body for `files`' ids, and its reply's url, size and title by id
std::string LayoutDetailsForm(const std::vector<LayoutFile>& files) {
  std::string form = "itemcount=" + std::to_string(files.size());
  for (std::size_t i = 0; i < files.size(); ++i)
    form += "&publishedfileids%5B" + std::to_string(i) + "%5D=" + std::to_string(files[i].id);
  return form;
}
int LayoutDetails(const std::string& body, std::vector<LayoutFile>* files) {
  const auto root = steam::json::Parse(body);
  const auto* response = root ? root->Find("response") : nullptr;
  const auto* list = response ? response->Find("publishedfiledetails") : nullptr;
  if (!list || !list->is_array()) return -1;
  int filled = 0;
  for (const auto& item : list->array()) {
    const std::uint64_t id = JsonNumber(item.Find("publishedfileid"));
    const auto* url = item.Find("file_url");
    if (!id || JsonNumber(item.Find("result")) != 1 || !url || !url->is_string()) continue;
    for (auto& file : *files) {
      if (file.id != id) continue;
      file.url = url->text();
      file.size = JsonNumber(item.Find("file_size"));
      if (const auto* title = item.Find("title"); title && title->is_string()) file.title = title->text();
      ++filled;
    }
  }
  return filled;
}

bool LayoutRecentlyMissing(const std::string& marker) {
  struct stat st;
  return stat(marker.c_str(), &st) == 0 && time(nullptr) - st.st_mtime < kLayoutRetryDays * 86400;
}

std::string LayoutPath(const std::string& name, const char* suffix) { return std::string(kLayoutDir) + "/" + name + suffix; }

}  // namespace

// Whether the program reads the pad as XInput itself (native/hw_pad.c xinput_game_mark)
// The program's XInput mark: its EXE's, also for an install of a shared launcher (reading XInput is the program's,
// whichever game it runs). "odxinput 1": hw_pad.c found it reading XInput. "odxinput 0 user": KEY MAPPING's STEAM APP
// was set for it, so its layouts are wanted after all; hw_pad.c never writes over an existing mark.
std::string LayoutXinputPath(const std::string& name) {
  const std::string shared = LayoutShared(name);
  return LayoutPath(shared.empty() ? name : shared, ".xinput");
}
bool LayoutXinputGame(const std::string& name) {
  std::string text;
  int error = 0;
  return ReadAll(LayoutXinputPath(name), &text, &error) && text.rfind("odxinput 1", 0) == 0;
}

// Whether Play should look for the program's layout: not an XInput game, none saved, none beside the EXE, none missed
// lately.
bool SteamLayoutWanted(const std::string& exe_windows) {
  const std::string name = LayoutName(exe_windows);
  if (name.empty()) return false;
  if (LayoutXinputGame(name)) {
    note("PWSTEAM layout skip exe=%s reason=xinput-game", name.c_str());
    return false;
  }
  const std::string folder = orbisdesk::WindowsToUnix(orbisdesk::WindowsFolder(exe_windows));
  return !orbisdesk::PathExists(LayoutPath(name, ".vdf")) &&
         (folder.empty() || !orbisdesk::PathExists(folder + "/steam_input.vdf")) &&
         !LayoutRecentlyMissing(LayoutPath(name, ".none"));
}

// steam_nonsteam_ui.inc.cpp: the store's app for a game's name, as the cover screen's search finds it
std::uint32_t StoreAppByName(const std::string& ca, const std::string& name, const std::string& program, bool named);
// steam_client.cpp, below: the console's network, started once
bool GuardedNetworkStart(int* signal_caught);

// <exe>.app beside the layout: "<app id> <play|search|user>", the app its layout was asked for. "user": KEY MAPPING's
// STEAM APP (L1), which Play then asks for instead of the game's own or the one its name found. Issue 386: an install
// without one reads its launcher's.
std::uint32_t LayoutApp(const std::string& name, std::string* source) {
  std::string text;
  int error = 0;
  if (!ReadAll(LayoutPath(name, ".app"), &text, &error)) {
    const std::string shared = LayoutShared(name);
    return shared.empty() ? 0 : LayoutApp(shared, source);
  }
  char kind[16] = "";
  unsigned long app = 0;
  if (sscanf(text.c_str(), "%lu %15s", &app, kind) < 1 || app == 0 || app > 0x7fffffffUL) return 0;
  if (source) *source = kind;
  return static_cast<std::uint32_t>(app);
}
bool SaveLayoutApp(const std::string& name, std::uint32_t app, const char* source) {
  mkdir(kLayoutDir, 0755);
  return WriteText(LayoutPath(name, ".app"), std::to_string(app) + " " + source + "\n", 0644);
}
std::uint32_t UserLayoutApp(const std::string& exe_windows) {
  std::string source;
  const std::uint32_t app = LayoutApp(LayoutName(exe_windows), &source);
  return source == "user" ? app : 0;
}

// One fetch at a time: Play's and KEY MAPPING's R1 (another thread) share the layout folder
std::mutex layout_fetch_lock;

// The query, the files' details and the downloads, with the caller's clients: true when a layout was saved.
// Bounded by kLayoutQueryMs for the query, and by `budget_ms` for all of it: each HTTP request gets at most what is
// left (and at most its usual 10 s), and no request starts with less than a second left.
bool LayoutFetch(steam::CmClient& cm, steam::HttpClient& http, const playden::StoredSession& session, std::uint32_t app,
                 const std::string& name, int* found, std::uint32_t budget_ms) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(budget_ms);
  const auto left_ms = [&]() -> std::uint32_t {
    const auto left =
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
    return left >= 1000 ? static_cast<std::uint32_t>(std::min<long long>(left, 10'000)) : 0;
  };
  const std::string path = LayoutPath(name, ".vdf");
  const auto body = LayoutQuery(app);
  std::vector<std::uint8_t> reply;
  int eresult = 0;
  const std::atomic<bool> cancel{false};
  const steam::CmError error = body.empty() ? steam::CmError::kProtocol
      : cm.WithServiceSession(session, kLayoutQueryMs, cancel, [&](const steam::CmClient::ServiceCall& call, std::uint64_t) {
          return call("PublishedFile.QueryFiles#1", body, &reply, &eresult);
        });
  std::uint32_t total = 0;
  auto files = error == steam::CmError::kNone ? LayoutResults(reply, &total) : std::vector<LayoutFile>();
  note("PWSTEAM layout query app=%u exe=%s cm=%s eresult=%d reply=%zu total=%u results=%zu", app, name.c_str(),
       steam::CmErrorName(error), eresult, reply.size(), total, files.size());
  if (found) *found = error == steam::CmError::kNone ? static_cast<int>(total) : -1;
  files.erase(std::remove_if(files.begin(), files.end(), [](const LayoutFile& f) { return !f.id; }), files.end());
  if (!files.empty() && left_ms() &&
      std::any_of(files.begin(), files.end(), [](const LayoutFile& f) { return f.url.empty(); })) {
    const std::string form = LayoutDetailsForm(files);
    steam::HttpRequest request;
    request.timeout_ms = left_ms();
    request.method = steam::HttpMethod::kPost;
    request.url = "https://api.steampowered.com/ISteamRemoteStorage/GetPublishedFileDetails/v1/";
    request.headers = {{"Content-Type", "application/x-www-form-urlencoded"}};
    request.body.assign(form.begin(), form.end());
    const std::atomic<bool> stop{false};
    const auto response = http.Perform(request, stop);
    const int filled = response.ok() && response.status_code == 200
        ? LayoutDetails(std::string(response.body.begin(), response.body.end()), &files) : -1;
    note("PWSTEAM layout details app=%u ids=%zu http=%ld error=%s filled=%d", app, files.size(), response.status_code,
         steam::HttpErrorName(response.error), filled);
  }
  bool saved = false;
  for (std::size_t i = 0; i < files.size() && !saved; ++i) {
    const auto& file = files[i];
    if (file.url.empty() || file.size > SIP_MAX_BYTES) {
      note("PWSTEAM layout skip app=%u file=%llu size=%llu url=%d", app, static_cast<unsigned long long>(file.id),
           static_cast<unsigned long long>(file.size), !file.url.empty());
      continue;
    }
    if (!left_ms()) {
      note("PWSTEAM layout out_of_time app=%u rank=%zu budget_ms=%u", app, i + 1, budget_ms);
      break;
    }
    steam::HttpRequest request;
    request.timeout_ms = left_ms();
    request.url = file.url;
    request.max_response_bytes = SIP_MAX_BYTES;
    request.allow_plain_http = true;  // older Workshop URLs are http://; the converter bounds what it reads
    const std::atomic<bool> stop{false};
    const auto response = http.Perform(request, stop);
    const std::string text(response.body.begin(), response.body.end());
    char padmap[4096];
    struct sip_result result;
    std::memset(&result, 0, sizeof(result));
    const int mapped = response.ok() && response.status_code == 200
        ? sip_convert(text.data(), text.size(), padmap, sizeof(padmap), &result) : 0;
    if (mapped > 0) {
      const std::string temporary = path + ".tmp";
      saved = WriteText(temporary, text, 0644) && rename(temporary.c_str(), path.c_str()) == 0;
      if (!saved) unlink(temporary.c_str());
    }
    note("PWSTEAM layout file app=%u rank=%zu file=%llu http=%ld error=%s bytes=%zu mapped=%d skipped=%d saved=%d "
         "title=\"%s\"", app, i + 1, static_cast<unsigned long long>(file.id), response.status_code,
         steam::HttpErrorName(response.error), text.size(), mapped, result.skipped, saved, LogSafe(file.title).c_str());
  }
  return saved;
}

long long LayoutMs(std::chrono::steady_clock::time_point started) {
  return static_cast<long long>(
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count());
}

// At Play, before the game starts: Big Picture's thread, with its CM and HTTP clients. Nothing here stops a launch.
// `app` 0: no store app was found for it (a non-Steam game); marked missing, so Play doesn't search each time.
// KEY MAPPING's STEAM APP, when the user set one, is asked for instead.
void FetchSteamLayout(Shell& shell, std::uint32_t app, const std::string& exe_windows) {
  if ((app & 0x80000000u) || !shell.context.cm || !shell.context.http || !SteamLayoutWanted(exe_windows)) return;
  const std::lock_guard<std::mutex> one(layout_fetch_lock);
  const std::string name = LayoutName(exe_windows), marker = LayoutPath(name, ".none");
  mkdir(kLayoutDir, 0755);
  std::string source;
  if (const std::uint32_t saved_app = LayoutApp(name, &source); source == "user") app = saved_app;
  else if (app) SaveLayoutApp(name, app, "play");
  if (!app) {
    note("PWSTEAM layout end app=0 exe=%s saved=0 reason=no-store-app", name.c_str());
    WriteText(marker, std::to_string(time(nullptr)) + "\n", 0644);
    return;
  }
  Splash("LOOKING FOR A CONTROLLER LAYOUT");
  const auto started = std::chrono::steady_clock::now();
  const bool saved =
      LayoutFetch(*shell.context.cm, *shell.context.http, shell.session, app, name, nullptr, kLayoutPlayBudgetMs);
  if (saved) unlink(marker.c_str());
  else WriteText(marker, std::to_string(time(nullptr)) + "\n", 0644);
  note("PWSTEAM layout end app=%u exe=%s saved=%d ms=%lld", app, name.c_str(), saved, LayoutMs(started));
}

// KEY MAPPING (native/hw_overlay.c), on its own thread, with Big Picture closed or open: the program's layout asked
// for at once, from the Desktop too. Its own CM client, set up as Run() sets the client's, signed in with the
// saved session (never a sign-in page: without one it says so). The app: KEY MAPPING's STEAM APP, else the one
// Play used, else a store search on the program's folder name. 1: saved; 0: Steam has none that gives keys;
// -1: it could not ask. `message`: a short reason for the toast.
int OverlayLayoutFetch(const std::string& exe_windows, char* message, std::size_t size) {
  const auto say = [&](int code, const char* text) {
    snprintf(message, size, "%s", text);
    return code;
  };
  const std::unique_lock<std::mutex> one(layout_fetch_lock, std::try_to_lock);
  if (!one.owns_lock()) return say(-1, "busy");
  const std::string name = LayoutName(exe_windows);
  if (name.empty()) return say(-1, "no-program");
  if (LayoutXinputGame(name)) {
    note("PWSTEAM layout overlay exe=%s saved=0 reason=xinput-game", name.c_str());
    return say(0, "xinput");
  }
  if (orbisdesk::PathExists(LayoutPath(name, ".vdf"))) return say(1, "saved");
  const auto started = std::chrono::steady_clock::now();
  std::string ca;
  int error = 0;
  if (!ReadAll(CA_BUNDLE, &ca, &error) || ca.empty()) return say(-1, "no-ca");
  int net_signal = 0;
  if (!GuardedNetworkStart(&net_signal)) return say(-1, "no-network");
  std::string source;
  std::uint32_t app = LayoutApp(name, &source);
  if (!app) {
    // the program's folder, as the cover search takes a game without a typed name
    app = StoreAppByName(ca, "", exe_windows, false);
    if (app) SaveLayoutApp(name, app, "search");
    source = "search";
  }
  if (!app) {
    note("PWSTEAM layout overlay exe=%s app=0 saved=0 reason=no-store-app ms=%lld", name.c_str(), LayoutMs(started));
    return say(0, "no-app");
  }
  playden::StoredSession session;
  const orbisdesk::SessionFile file(DATA_DIR);
  if (file.Load(&session) != orbisdesk::SessionFileError::kNone) {
    note("PWSTEAM layout overlay exe=%s app=%u saved=0 reason=signed-out", name.c_str(), app);
    return say(-1, "signed-out");
  }
  std::string seed;
  if (!DeviceSeed(DATA_DIR, &seed)) {
    steam::ZeroizeSecret(session.refresh_token);
    steam::ZeroizeSecret(session.access_token);
    return say(-1, "no-device");
  }
  steam::HttpClient http(ca);
  steam::CmClientHooks hooks;
  hooks.app_info = [&http](const steam::HttpRequest& request, const std::atomic<bool>& c) { return http.Perform(request, c); };
  hooks.directory = [&http](const steam::HttpRequest& request, const std::atomic<bool>& c) { return http.Perform(request, c); };
  hooks.transport = [ca]() -> std::unique_ptr<steam::MessageTransport> { return std::make_unique<steam::WebSocketClient>(ca); };
  hooks.unix_now = [] { return static_cast<std::uint64_t>(time(nullptr)); };
  hooks.deadline_ms = 60'000;
  bool saved = false;
  int found = -1;
  {
    steam::CmClient cm(hooks, steam::MakeDeviceIdentity(seed));
    steam::ZeroizeSecret(seed);
    saved = LayoutFetch(cm, http, session, app, name, &found, kLayoutOverlayBudgetMs);
  }
  steam::ZeroizeSecret(session.refresh_token);
  steam::ZeroizeSecret(session.access_token);
  if (saved) unlink(LayoutPath(name, ".none").c_str());
  note("PWSTEAM layout overlay exe=%s app=%u source=%s saved=%d found=%d ms=%lld", name.c_str(), app, source.c_str(), saved,
       found, LayoutMs(started));
  if (saved) return say(1, "saved");
  return found < 0 ? say(-1, "steam-failed") : say(0, "none-with-keys");
}

// KEY MAPPING's STEAM APP: the program's app (0: none known); with `set` nonzero, that app as the user's, its saved
// layout and missing mark dropped so the next fetch asks for it. Issue 386: `set` kLayoutAppClear removes the app
// shown, with its layout and mark: the install's own, else its launcher's. The Steam client wrote these files (0644,
// which the console's FTP server cannot remove); Play then asks for the game's own app, or the one its name finds.
std::uint32_t OverlayLayoutApp(const std::string& exe_windows, std::uint32_t set) {
  const std::string name = LayoutName(exe_windows);
  if (name.empty()) return 0;
  if (set == kLayoutAppClear) {
    const std::lock_guard<std::mutex> one(layout_fetch_lock);
    const std::string shared = LayoutShared(name);
    const std::string owner = orbisdesk::PathExists(LayoutPath(name, ".app")) || shared.empty() ? name : shared;
    const std::uint32_t before = LayoutApp(owner, nullptr);
    int removed = 0;
    for (const char* suffix : {".app", ".vdf", ".none"}) removed += unlink(LayoutPath(owner, suffix).c_str()) == 0;
    note("PWSTEAM layout app cleared exe=%s file=%s before=%u removed=%d", name.c_str(), owner.c_str(), before, removed);
    return LayoutApp(name, nullptr);
  }
  if (set) {
    const std::lock_guard<std::mutex> one(layout_fetch_lock);
    std::string source;
    const std::uint32_t before = LayoutApp(name, &source);
    if (!SaveLayoutApp(name, set, "user")) return before;
    if (before != set) unlink(LayoutPath(name, ".vdf").c_str());
    unlink(LayoutPath(name, ".none").c_str());
    // An app chosen for a game marked as reading XInput: the user wants its layouts (Prince of Persia polls XInput but
    // plays better with keys). The mark stays, turned off, so the pad doesn't write it again; the console's FTP server
    // can't remove it.
    const bool unmarked = LayoutXinputGame(name) && WriteText(LayoutXinputPath(name), "odxinput 0 user\n", 0644);
    note("PWSTEAM layout app exe=%s app=%u before=%u xinput_unmarked=%d", name.c_str(), set, before, unmarked);
  }
  return LayoutApp(name, nullptr);
}
