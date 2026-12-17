// SPDX-License-Identifier: GPL-3.0-or-later
// The Epic Games Store in Big Picture (only with EPIC_STORE: inside OrbisDesk). Included by
// native/steam/steam_bigpicture.inc.cpp, in steam_client.cpp's anonymous namespace, after the non-Steam screens.
//
// Settings > Epic Games account signs in with a device code: a QR code and a short code the player enters at
// epicgames.com/activate, on a phone or in the console's browser. The account's games then join the library under
// Library > Epic Games, with their Epic covers. Installing and playing them comes later: a game's page says so.
//
// The account itself (native/epic/epic_account.cpp) works on its own thread; the shell only reads its View() between
// screens (TakeEpic) and joins its games to the library there, where nothing holds a reference into the list.
#ifdef EPIC_STORE

namespace oe = orbisdesk::epic;

oe::Account* epic_account = nullptr;  // made once and kept for the title's life: its thread may still be in a request
std::uint64_t epic_seen = 0;          // the account view merged into the library
std::vector<oe::LibraryGame> epic_games;

// the covers: one thread at a time, joined when Big Picture closes
std::thread epic_cover_thread;
std::atomic<bool> epic_covers_done{true}, epic_covers_cancel{false};
bool epic_covers_pending = false;

std::uint32_t EpicAppId(const std::string& catalog_item_id) {
  std::uint32_t hash = 2166136261u;  // FNV-1a
  for (const char c : catalog_item_id) hash = (hash ^ static_cast<std::uint8_t>(c)) * 16777619u;
  return 0x40000000u | (hash & 0x3fffffffu);
}

bool EpicAvailable() { return epic_account != nullptr; }

bool EpicListShown() {
  if (!epic_account) return false;
  const auto view = epic_account->View();
  return view.state == oe::AccountState::kSignedIn || !epic_games.empty();
}

void StartEpic(Shell& shell) {
  if (!InOrbisDesk() || epic_account) return;
  oe::Account::Options options;
  options.dir = EPIC_DIR;
  options.transport = playden::epic::ClientTransport(shell.context.ca);
  options.log = [](const std::string& line) { note("%s", line.c_str()); };
  options.changed = [] { steam_ui_poke(); };
  epic_account = new oe::Account(std::move(options));
  epic_account->Start();
  note("PWEPIC start");
}

// Epic's games joined to the library (any already there are replaced), by name. Only where nothing holds a reference
// into the list.
void MergeEpic(Library* library) {
  auto& games = library->games;
  games.erase(std::remove_if(games.begin(), games.end(), [](const Game& g) { return g.epic; }), games.end());
  for (const auto& epic : epic_games) {
    Game game;
    game.app = EpicAppId(epic.catalog_item_id);
    game.name = epic.title;
    game.epic = true;
    game.epic_id = epic.catalog_item_id;
    game.epic_cover = epic.cover_url;
    games.push_back(std::move(game));
  }
  std::stable_sort(games.begin(), games.end(),
                   [](const Game& a, const Game& b) { return strcasecmp(a.name.c_str(), b.name.c_str()) < 0; });
}

// Epic's covers the art folder doesn't have yet, on a thread: each one asked at the size a cover is drawn at
// (Epic's image service resizes), decoded and saved as <app>.cov, else marked <app>.nocover.
void StartEpicCovers(Shell& shell) {
  if (!epic_covers_done.load()) {
    epic_covers_pending = true;  // TakeEpic starts it again when this one ends
    return;
  }
  if (epic_cover_thread.joinable()) epic_cover_thread.join();
  epic_covers_pending = false;
  std::vector<std::pair<std::uint32_t, std::string>> wanted;
  for (const auto& game : epic_games) {
    if (game.cover_url.empty()) continue;
    const std::uint32_t app = EpicAppId(game.catalog_item_id);
    const std::string base = std::string(kArtDir) + "/" + std::to_string(app);
    if (orbisdesk::PathExists(base + ".cov") || orbisdesk::PathExists(base + ".nocover")) continue;
    wanted.push_back({app, game.cover_url});
  }
  if (wanted.empty()) return;
  epic_covers_done = false;
  epic_covers_cancel = false;
  orbisdesk::Covers* covers = &shell.covers;
  const std::string ca = shell.context.ca;
  epic_cover_thread = std::thread([wanted, covers, ca] {
    mkdir(kArtDir, 0755);
    steam::HttpClient http(ca);
    int saved = 0, failed = 0;
    for (const auto& [app, url] : wanted) {
      if (epic_covers_cancel.load()) break;
      std::vector<std::uint8_t> body;
      const std::string sized = url + (url.find('?') == std::string::npos ? "?" : "&") + "h=432&resize=1&w=288";
      const long status = FetchUrl(http, sized, &body, 4 << 20);
      const std::string base = std::string(kArtDir) + "/" + std::to_string(app);
      std::vector<std::uint32_t> pixels;
      if (status == 200 && orbisdesk::Covers::Decode(body.data(), body.size(), &pixels) &&
          orbisdesk::Covers::Save(base + ".cov", pixels)) {
        ++saved;
        covers->Forget(app);
        steam_ui_poke();
      } else {
        ++failed;
        if (status == 404) WriteText(base + ".nocover", "", 0644);  // a network failure is asked again next time
      }
    }
    note("PWEPIC covers asked=%zu saved=%d failed=%d", wanted.size(), saved, failed);
    epic_covers_done = true;
    steam_ui_poke();
  });
}

void StopEpicCovers() {
  epic_covers_cancel = true;
  if (epic_cover_thread.joinable()) epic_cover_thread.join();
  epic_covers_done = true;
}

bool SameEpicGames(const std::vector<oe::LibraryGame>& a, const std::vector<oe::LibraryGame>& b) {
  if (a.size() != b.size()) return false;
  for (std::size_t i = 0; i < a.size(); ++i)
    if (a[i].catalog_item_id != b[i].catalog_item_id || a[i].title != b[i].title || a[i].cover_url != b[i].cover_url)
      return false;
  return true;
}

// Between screens: the account's games joined to the library when they changed.
void TakeEpic(Shell& shell) {
  if (!epic_account) return;
  if (epic_covers_pending && epic_covers_done.load()) StartEpicCovers(shell);
  const auto view = epic_account->View();
  if (view.version == epic_seen) return;
  epic_seen = view.version;
  if (SameEpicGames(view.games, epic_games)) return;
  epic_games = view.games;
  MergeEpic(&shell.library);
  shell.info.clear();
  Refresh(shell);
  StartEpicCovers(shell);
  trace_note("PWEPIC library merged games=%zu", epic_games.size());
}

// Library's Triangle on the Epic Games view
void EpicRefresh() {
  if (epic_account) epic_account->Refresh();
}

// The Library subtitle's part for Epic: its count, and whether it is being read
std::string EpicSubtitle() {
  if (!epic_account) return "";
  const auto view = epic_account->View();
  std::string text;
  if (!epic_games.empty()) text = " \xc2\xb7 " + std::to_string(epic_games.size()) + " EPIC";
  if (view.state == oe::AccountState::kSignedIn && view.loading) text += " \xc2\xb7 ASKING EPIC...";
  return text;
}

// Settings' Epic Games account row: its value, and its explanation
std::string EpicSettingValue() {
  if (!epic_account) return "NOT AVAILABLE";
  const auto view = epic_account->View();
  switch (view.state) {
    case oe::AccountState::kStarting: return "CHECKING...";
    case oe::AccountState::kSignedOut: return "SIGN IN";
    case oe::AccountState::kAsking:
    case oe::AccountState::kCode: return "SIGNING IN...";
    case oe::AccountState::kSignedIn: return view.display_name.empty() ? "SIGNED IN" : view.display_name;
  }
  return "";
}

void EpicSettingText(bp::SettingsView* view) {
  view->lead = "Your Epic Games library, next to your Steam games.";
  view->detail = "Sign in with a code: scan it with your phone, or open epicgames.com/activate in the console's "
                 "browser and enter it. Your Epic games show under Library \xe2\x80\xba Epic Games. Installing and "
                 "playing them comes in a later version.";
  view->saved = "The sign-in is kept encrypted on the console in /data/orbisdesk/epic.";
}

std::string EpicCodePage(const oe::AccountView& view) {
  return "SIGN IN TO EPIC GAMES\n"
         "SCAN THIS CODE WITH YOUR PHONE, OR OPEN EPICGAMES.COM/ACTIVATE IN A BROWSER AND ENTER THE CODE:\n"
         "\x04" + view.user_code + "\n"
         "THEN SIGN IN TO EPIC AND ALLOW THE SIGN-IN. THIS SCREEN MOVES ON BY ITSELF." PAGE_FOOTER "O: CANCEL";
}

// Settings > Epic Games account: sign in, or refresh and sign out
void EpicAccountScreen(Shell& shell) {
  if (!epic_account) return;
  int focus = 0;
  std::string shown_code;
  for (;;) {
    const auto view = epic_account->View();
    unsigned button = 0;
    switch (view.state) {
      case oe::AccountState::kStarting:
        Splash("EPIC GAMES: CHECKING THE SAVED SIGN-IN");
        button = steam_ui_wait_for(STEAM_UI_CIRCLE, 500);
        if (button == STEAM_UI_CIRCLE) return;
        continue;
      case oe::AccountState::kAsking:
        steam_ui_show("SIGN IN TO EPIC GAMES\nASKING EPIC FOR A CODE..." PAGE_FOOTER "O: CANCEL", nullptr);
        button = steam_ui_wait_for(STEAM_UI_CIRCLE, 500);
        if (button == STEAM_UI_CIRCLE) epic_account->CancelSignIn();
        continue;
      case oe::AccountState::kCode:
        if (view.user_code != shown_code) {
          // the link holds the code: on the screen only, never in a log
          steam_ui_show(EpicCodePage(view).c_str(), view.verify_url.c_str());
          shown_code = view.user_code;
          note("PWEPIC code shown");
        }
        button = steam_ui_wait_for(STEAM_UI_CIRCLE, 1000);
        if (button == STEAM_UI_CIRCLE) {
          epic_account->CancelSignIn();
          shown_code.clear();
        }
        continue;
      case oe::AccountState::kSignedOut: {
        if (!view.fix_url.empty()) {
          // Epic approved the code but wants something accepted first (its terms, the privacy policy): its page
          const std::string text = "EPIC GAMES: ONE MORE STEP\n" + Upper(view.message) +
                                   "\nTHE CODE OPENS EPIC'S PAGE FOR IT. SIGN IN THERE WITH THE SAME ACCOUNT." PAGE_FOOTER
                                   "X: SIGN IN AGAIN   O: BACK";
          if (shown_code != view.fix_url) {  // once: the page is redrawn only when it changes
            steam_ui_show(text.c_str(), view.fix_url.c_str());
            shown_code = view.fix_url;
            note("PWEPIC corrective page shown");
          }
          button = steam_ui_wait_for(STEAM_UI_CROSS | STEAM_UI_CIRCLE, 1000);
          if (button == STEAM_UI_CIRCLE) return;
          if (button == STEAM_UI_CROSS) epic_account->SignIn();
          continue;
        }
        shown_code.clear();
        bp::MessageView page;
        page.label = "EPIC GAMES";
        page.title = "Sign in to Epic Games";
        page.text = (view.message.empty() ? std::string() : view.message + "\n\n") +
                    "Your Epic games join the library under Epic Games. You sign in with a code on your phone or in "
                    "the console's browser: OrbisDesk never sees your password. The sign-in is kept encrypted on "
                    "this console.";
        page.warn = !view.message.empty();
        page.buttons = {"SIGN IN", "BACK"};
        page.focus = focus;
        page.hints = {{bp::kCross, "", focus == 0 ? "SIGN IN" : "BACK"}, {bp::kNoButton, bp::kLeftRight, "CHOOSE"},
                      {bp::kCircle, "", "BACK"}};
        Present([&](bp::Painter& p) { bp::DrawMessage(p, page); });
        button = steam_ui_wait_for(STEAM_UI_CROSS | STEAM_UI_CIRCLE | STEAM_UI_LEFT | STEAM_UI_RIGHT, 1000);
        if (button == STEAM_UI_LEFT || button == STEAM_UI_RIGHT) focus = 1 - focus;
        else if (button == STEAM_UI_CIRCLE || (button == STEAM_UI_CROSS && focus == 1)) return;
        else if (button == STEAM_UI_CROSS) epic_account->SignIn();
        continue;
      }
      case oe::AccountState::kSignedIn: {
        bp::MessageView page;
        page.label = "EPIC GAMES";
        page.title = view.display_name.empty() ? "Signed in" : "Signed in as " + view.display_name;
        page.text = std::to_string(view.games.size()) + (view.games.size() == 1 ? " game" : " games") +
                    " under Library \xe2\x80\xba Epic Games." +
                    (view.loading ? " Asking Epic for your games..." : "") +
                    (view.message.empty() ? "" : "\n\n" + view.message) +
                    "\n\nInstalling and playing Epic games comes in a later version.";
        page.warn = !view.message.empty();
        page.buttons = {"REFRESH", "SIGN OUT", "BACK"};
        if (focus > 2) focus = 0;
        page.focus = focus;
        page.hints = {{bp::kCross, "", page.buttons[static_cast<std::size_t>(focus)]},
                      {bp::kNoButton, bp::kLeftRight, "CHOOSE"}, {bp::kCircle, "", "BACK"}};
        Present([&](bp::Painter& p) { bp::DrawMessage(p, page); });
        button = steam_ui_wait_for(STEAM_UI_CROSS | STEAM_UI_CIRCLE | STEAM_UI_LEFT | STEAM_UI_RIGHT, 1000);
        if (button == STEAM_UI_LEFT) focus = (focus + 2) % 3;
        else if (button == STEAM_UI_RIGHT) focus = (focus + 1) % 3;
        else if (button == STEAM_UI_CIRCLE || (button == STEAM_UI_CROSS && focus == 2)) return;
        else if (button == STEAM_UI_CROSS && focus == 0) epic_account->Refresh();
        else if (button == STEAM_UI_CROSS && focus == 1 &&
                 Confirm("EPIC GAMES", "Sign out of Epic Games?",
                         "The saved Epic sign-in and the list of your Epic games are deleted from this console.",
                         "SIGN OUT", "CANCEL", true, 1)) {
          epic_account->SignOut();
          focus = 0;
          Splash("EPIC GAMES: SIGNING OUT");
          for (int i = 0; i < 100 && epic_account->View().state == oe::AccountState::kSignedIn; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        (void)shell;
        continue;
      }
    }
  }
}

// An Epic game's page, until installing comes
void EpicGameScreen(Shell& shell, const Game& game) {
  (void)shell;
  bp::MessageView page;
  page.label = "EPIC GAMES";
  page.title = game.name;
  page.text = "This game is in your Epic Games library. Installing and playing Epic games comes in a later version "
              "of OrbisDesk.";
  page.buttons = {"OK"};
  page.hints = {{bp::kCross, "", "OK"}, {bp::kCircle, "", "BACK"}};
  Present([&](bp::Painter& p) { bp::DrawMessage(p, page); });
  steam_ui_wait(STEAM_UI_CROSS | STEAM_UI_CIRCLE);
}

#else  // no Epic store in this build

bool EpicAvailable() { return false; }
bool EpicListShown() { return false; }
std::string EpicSettingValue() { return ""; }
void EpicSettingText(bp::SettingsView*) {}
void StartEpic(Shell&) {}
void MergeEpic(Library*) {}
void TakeEpic(Shell&) {}
void StopEpicCovers() {}
void EpicRefresh() {}
std::string EpicSubtitle() { return ""; }
void EpicAccountScreen(Shell&) {}
void EpicGameScreen(Shell&, const Game&) {}

#endif
