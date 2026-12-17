// SPDX-License-Identifier: GPL-3.0-or-later
// The Epic Games Store in Big Picture (only with EPIC_STORE: inside OrbisDesk). Included by
// native/steam/steam_bigpicture.inc.cpp, in steam_client.cpp's anonymous namespace, after the non-Steam screens.
//
// Settings > Epic Games account signs in with a device code: a QR code and a short code the player enters at
// epicgames.com/activate, on a phone or in the console's browser. The account's games then join the library under
// Library > Epic Games, with their Epic covers. A game's page installs it into its own Epic Games folder on the chosen
// drive (native/epic/epic_install.h), as a download under Downloads; once installed, the page plays it with Epic's
// sign-in arguments (native/epic/epic_launch.h).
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

// The ownership token file a game that needs one reads (-epicovt=), beside the Epic account's data. It lives only while
// the game runs: Play deletes it when the game ends, and OrbisDesk when it starts, in case it went down with the game.
constexpr char kEpicOwnershipTokenFile[] = "launch.ovt";

void StartEpic(Shell& shell) {
  if (!InOrbisDesk() || epic_account) return;
  oe::Account::Options options;
  options.dir = EPIC_DIR;
  options.transport = playden::epic::ClientTransport(shell.context.ca);
  options.log = [](const std::string& line) { note("%s", line.c_str()); };
  options.changed = [] { steam_ui_poke(); };
  epic_account = new oe::Account(std::move(options));
  const std::string ovt_file = std::string(EPIC_DIR) + "/" + kEpicOwnershipTokenFile;
  const bool left = unlink(ovt_file.c_str()) == 0;
  epic_account->Start();
  note("PWEPIC start ownership_token_removed=%d", left);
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
                 "browser and enter it. Your Epic games show under Library \xe2\x80\xba Epic Games. Install one from its "
                 "page, then play it from there.";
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
                    (view.message.empty() ? "" : "\n\n" + view.message);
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

// ---- installs (stage 2): native/epic/epic_install.h ----

// A game's folder on `storage`: its Epic folder, beside the drive's Steam folder
std::string EpicRootOn(const orbisdesk::GameStorage& storage, const std::string& catalog_item_id) {
  return oe::EpicGameRoot(storage.external ? storage.mount : std::string(), catalog_item_id);
}

// The drive holding the game's install (`installed`: a finished one with its record; else one started and stopped).
// Empty when there is none on the drives present.
std::string EpicFindRoot(Shell& shell, const Game& game, bool installed, orbisdesk::GameStorage* where) {
  if (!shell.drives_loaded) LoadDrives(shell);
  for (const auto& storage : shell.drives) {
    const std::string root = EpicRootOn(storage, game.epic_id);
    const bool found = installed ? oe::ReadInstallRecord(root).has_value()
                                 : orbisdesk::PathExists(root) && !oe::ReadInstallRecord(root).has_value();
    if (!found) continue;
    if (where) *where = storage;
    return root;
  }
  return "";
}

void EpicGameInfo(Shell& shell, const Game& game, GameInfo* info) {
  orbisdesk::GameStorage storage;
  const std::string root = EpicFindRoot(shell, game, true, &storage);
  if (root.empty()) {
    info->paused = !DownloadingApp(game.app) && !EpicFindRoot(shell, game, false, nullptr).empty();
    return;
  }
  info->installed = true;
  info->external = storage.external;
  info->library = storage.library;
  info->drive_short = DriveShort(storage);
  info->drive_name = DriveName(storage);
  const std::string windows = orbisdesk::StorageWindowsPath(root, "");
  info->letter = windows.size() >= 2 ? windows.substr(0, 2) : "";
  if (const auto record = oe::ReadInstallRecord(root)) info->bytes = record->install_bytes;
}

// Chunks an Epic download fetches at once: Settings > Download connections, kept with Steam's settings
// (download-workers.txt, written by the Steam client's Settings tab). Without it, or with a value it doesn't offer,
// the installer's default.
int EpicDownloadWorkers() {
  static const int kChoices[] = {2, 4, 6, 8, 12, 16};
  std::string text;
  int error = 0;
  if (!ReadAll(std::string(DATA_DIR) + "/download-workers.txt", &text, &error)) return oe::InstallHooks{}.parallel;
  const int value = std::atoi(text.c_str());
  for (const int choice : kChoices)
    if (choice == value) return value;
  return oe::InstallHooks{}.parallel;
}

// Installs (or resumes) the game into `root` in the background, under Downloads; one download at a time (the caller
// checked none runs).
void StartEpicInstall(Shell& shell, const Game& game, const orbisdesk::GameStorage& storage, const std::string& root) {
  download = std::make_unique<Download>();
  Download* d = download.get();
  d->epic = true;
  d->app = game.app;
  d->name = game.name;
  d->root = root;
  d->storage = storage;
  d->drive = DriveShort(storage);
  oe::InstallJob job;
  job.catalog_item_id = game.epic_id;
  job.title = game.name;
  job.root = root;
  // Settings > Steam language picks the language for Epic too: a build whose install tags name its languages gets
  // only that language's files (epic/language_tags.h); one with other tags, or none, installs every file as before.
  job.language = SteamLanguage();
  const std::string ca = shell.context.ca;
  d->work = [d, job, ca] {
    oe::InstallHooks hooks;
    hooks.make_transport = [ca] { return playden::epic::ClientTransport(ca); };
    hooks.free_bytes = [](const std::string& path) -> std::uint64_t {
      const auto free = orbisdesk::MeasureFreeSpace(path);
      return free.ok ? free.bytes : std::numeric_limits<std::uint64_t>::max();  // unmeasured: no check, as Steam's
    };
    hooks.log = [](const std::string& line) { note("%s", line.c_str()); };
    hooks.parallel = EpicDownloadWorkers();
    d->progress.phase = 0;
    const auto outcome = oe::RunInstall(*epic_account, job, hooks, d->cancel, [d](std::uint64_t done, std::uint64_t total) {
      d->progress.total_bytes = total;
      d->progress.done_bytes = done;
      d->progress.fetched_bytes = done;
      d->progress.phase = 1;
    });
    using E = oe::InstallOutcome::Error;
    d->result.ok = outcome.error == E::kNone;
    d->result.canceled = outcome.error == E::kCanceled;
    d->result.failure = oe::InstallErrorText(outcome.error);
    if (d->result.ok)
      d->page = "INSTALLED\n" + Upper(job.title) + "\nTHE GAME IS ON " + d->drive + " (" + Size(outcome.record.install_bytes) +
                ").\nPLAY IT FROM ITS PAGE.";
    else if (!d->result.canceled)
      d->page = "NOT INSTALLED\n" + Upper(job.title) + "\n" + Upper(d->result.failure);
    d->done = true;
    steam_ui_poke();
  };
  pthread_attr_t attributes;
  pthread_attr_init(&attributes);
  pthread_attr_setstacksize(&attributes, 2 << 20);  // as StartDownload's
  d->threaded = pthread_create(&d->runner, &attributes, DownloadThread, d) == 0;
  pthread_attr_destroy(&attributes);
  note("PWEPIC install queued threaded=%d external=%d", d->threaded, storage.external);
  if (!d->threaded) {
    d->result.failure = "the download thread could not be started";
    d->done = true;
  }
}

// One download at a time: says so when another runs. True when the game's download can start.
bool EpicCanDownload(const Game& game) {
  if (!epic_account) return false;
  if (!DownloadRunning()) return true;
  StorageMessage("DOWNLOADS\n" + game.name + "\n" + Upper(download->name) +
                 " IS DOWNLOADING NOW. INSTALL THIS GAME ONCE IT HAS FINISHED.");
  return false;
}

// Install: the default drive when one is set and present, else the picker (the same choice as Steam's games).
void EpicInstall(Shell& shell, const Game& game) {
  if (!EpicCanDownload(game)) return;
  orbisdesk::GameStorage storage;
  const bool preset = DefaultInstallStorage(&storage);
  bool make_default = false;
  if (!preset && !ChooseStorage("INSTALL\n" + game.name, "", &storage, 0, true, &make_default)) return;
  if (make_default) SaveDefaultStorageId(storage.id);
  note("PWEPIC install chosen default_used=%d external=%d", preset, storage.external);
  StartEpicInstall(shell, game, storage, EpicRootOn(storage, game.epic_id));
}

// Goes on with a stopped install, on the drive it was started on.
void EpicResume(Shell& shell, const Game& game) {
  if (!EpicCanDownload(game)) return;
  orbisdesk::GameStorage storage;
  const std::string root = EpicFindRoot(shell, game, false, &storage);
  if (root.empty()) return EpicInstall(shell, game);
  StartEpicInstall(shell, game, storage, root);
}

// Deletes the game's folder (or a stopped install's), after asking.
void EpicDelete(Shell& shell, const Game& game, const std::string& root, bool installed) {
  if (!Confirm("EPIC GAMES", installed ? "Uninstall " + game.name + "?" : "Delete the download of " + game.name + "?",
               installed ? "The game's files are deleted from this drive. It stays in your Epic library, so you can "
                           "install it again."
                         : "What was downloaded so far is deleted. Installing the game later starts from the beginning.",
               installed ? "UNINSTALL" : "DELETE", "KEEP IT", true, 1))
    return;
  Splash(installed ? "EPIC GAMES: UNINSTALLING" : "EPIC GAMES: DELETING THE DOWNLOAD");
  const auto removed = orbisdesk::RemoveGameFolder(root, note, nullptr);
  note("PWEPIC uninstall installed=%d ok=%d files=%llu failures=%llu", installed, removed.ok,
       static_cast<unsigned long long>(removed.files), static_cast<unsigned long long>(removed.failures));
  if (!removed.ok)
    StorageMessage("EPIC GAMES\n" + game.name + "\nSOME FILES COULD NOT BE DELETED. TRY AGAIN, OR CHECK THE DRIVE.");
  RefreshGame(shell, game);
}

// Starts the installed game's program (its install record's launch program, folder and arguments) and waits until it
// ends, as Play does for a Steam game. Epic's sign-in arguments go after the game's own (epic_launch.h): a one-time
// code asked from Epic now, which the game's Epic Online Services redeem. Without Epic, a game that can run offline may
// start without them.
// Writes the token through a temporary file, owner-only, so the game never reads half of it.
bool WriteOwnershipToken(const std::string& path, const std::string& token) {
  const std::string temp = path + ".tmp";
  const int fd = open(temp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd < 0) return false;
  std::size_t written = 0;
  while (written < token.size()) {
    const ssize_t n = write(fd, token.data() + written, token.size() - written);
    if (n <= 0) break;
    written += static_cast<std::size_t>(n);
  }
  const bool ok = written == token.size() && fsync(fd) == 0;
  close(fd);
  if (!ok || rename(temp.c_str(), path.c_str()) != 0) {
    unlink(temp.c_str());
    return false;
  }
  return true;
}

bool EpicPlay(Shell& shell, const Game& game) {
  orbisdesk::GameStorage storage;
  const std::string root = EpicFindRoot(shell, game, true, &storage);
  auto record = root.empty() ? std::nullopt : oe::ReadInstallRecord(root);
  if (!record) {
    StorageMessage("PLAY\n" + game.name + "\nTHE GAME IS NOT ON A DRIVE THAT IS CONNECTED NOW.");
    return false;
  }
  std::string exe = record->launch_exe;
  std::replace(exe.begin(), exe.end(), '\\', '/');
  while (!exe.empty() && exe.front() == '/') exe.erase(0, 1);
  if (exe.empty() || exe.find("..") != std::string::npos || !orbisdesk::PathExists(root + "/" + exe)) {
    note("PWEPIC play no_program record_exe=%d", !record->launch_exe.empty());
    StorageMessage("PLAY\n" + game.name + "\nTHE GAME'S PROGRAM IS MISSING. UNINSTALL IT AND INSTALL IT AGAIN.");
    return false;
  }
  std::string folder = record->launch_working_dir;
  std::replace(folder.begin(), folder.end(), '\\', '/');
  while (!folder.empty() && folder.front() == '/') folder.erase(0, 1);
  if (folder.find("..") != std::string::npos) folder.clear();
  if (folder.empty()) {
    const auto slash = exe.rfind('/');
    folder = slash == std::string::npos ? "" : exe.substr(0, slash);
  }
  orbisdesk::LaunchEntry entry;
  entry.ok = true;
  entry.image = orbisdesk::StorageWindowsPath(root, exe);
  entry.directory = orbisdesk::StorageWindowsPath(root, folder);
  entry.arguments = record->launch_arguments;
  Splash("SIGNING IN TO EPIC");
  const std::atomic<bool> no_cancel{false};
  const std::string ovt_file = std::string(EPIC_DIR) + "/" + kEpicOwnershipTokenFile;
  unlink(ovt_file.c_str());  // a token a previous start left (OrbisDesk closed while the game ran)
  oe::LaunchSignIn sign_in = oe::PrepareSignIn(*epic_account, *record, playden::epic::ClientTransport(shell.context.ca),
                                               orbisdesk::StorageWindowsPath(EPIC_DIR, kEpicOwnershipTokenFile),
                                               no_cancel, [](const std::string& line) { note("%s", line.c_str()); });
  const bool signed_in = sign_in.status == oe::LaunchSignIn::Status::kOk;
  if (signed_in && record->ownership_token && !WriteOwnershipToken(ovt_file, sign_in.ownership_token)) {
    note("PWEPIC play ownership_token write=0 errno=%d", errno);
    StorageMessage("PLAY\n" + game.name + "\nORBISDESK COULD NOT SAVE THIS GAME'S EPIC OWNERSHIP TOKEN. TRY AGAIN.");
    return false;
  }
  if (sign_in.ownership_failed || (!signed_in && record->ownership_token)) {
    StorageMessage("PLAY\n" + game.name + "\n" +
                   (sign_in.status == oe::LaunchSignIn::Status::kSignedOut
                        ? std::string("YOU ARE SIGNED OUT OF EPIC GAMES. SIGN IN UNDER SETTINGS \xe2\x80\xba EPIC GAMES ACCOUNT.")
                        : std::string("EPIC DID NOT GIVE THIS GAME ITS OWNERSHIP TOKEN.")) +
                   " THIS GAME NEEDS EPIC ONLINE TO START.");
    note("PWEPIC play canceled sign_in=%s ownership_token=1", oe::LaunchSignInName(sign_in.status));
    return false;
  }
  if (sign_in.learned_deployment) note("PWEPIC play record deployment saved=%d", oe::WriteInstallRecord(root, *record));
  if (signed_in) {
    entry.arguments += (entry.arguments.empty() ? "" : " ") + sign_in.arguments;
  } else {
    const std::string why = sign_in.status == oe::LaunchSignIn::Status::kSignedOut
                                ? "You are signed out of Epic Games. Sign in under Settings \xe2\x80\xba Epic Games account."
                                : "Epic did not answer, so the game can't sign in to Epic.";
    if (!record->can_run_offline) {
      StorageMessage("PLAY\n" + game.name + "\n" + Upper(why) + " THIS GAME NEEDS EPIC TO START.");
      note("PWEPIC play canceled sign_in=%s can_run_offline=0", oe::LaunchSignInName(sign_in.status));
      return false;
    }
    if (!Confirm("EPIC GAMES", game.name, why + " Start it without Epic? A game that uses Epic online may close at once.",
                 "START", "CANCEL", true, 1)) {
      note("PWEPIC play canceled sign_in=%s", oe::LaunchSignInName(sign_in.status));
      return false;
    }
  }
  // Explorer's launch request holds 1023 characters of command line (platform/ps4/pw_shell_open.h): the quoted
  // program, a space and the arguments. Longer, the game would start with its sign-in arguments cut off.
  if (entry.image.size() + 3 + entry.arguments.size() > 1000) {
    playden::platform::ZeroizeSecret(entry.arguments);
    if (record->ownership_token) unlink(ovt_file.c_str());
    note("PWEPIC play canceled command_chars=%zu", entry.image.size() + 3 + entry.arguments.size());
    StorageMessage("PLAY\n" + game.name + "\nTHE GAME'S COMMAND LINE IS TOO LONG FOR ORBISDESK TO START IT.");
    return false;
  }
  note("PWEPIC play start image=%s sign_in=%s deployment=%d can_run_offline=%d ownership_token=%d", entry.image.c_str(),
       oe::LaunchSignInName(sign_in.status), !record->deployment_id.empty(), record->can_run_offline,
       record->ownership_token);
  const auto outcome = LaunchAndWait(shell, game, entry);
  playden::platform::ZeroizeSecret(entry.arguments);
  if (record->ownership_token) unlink(ovt_file.c_str());  // the game has read it; it goes as soon as the game ends
  note("PWEPIC play end started=%d ended=%d seconds=%lld state=%d value=%u", outcome.started, outcome.ended,
       static_cast<long long>(outcome.seconds), outcome.state, outcome.value);
  return outcome.ended;
}

// An Epic game's page: play it, install it, follow or stop its download, go on with a stopped one, or uninstall it.
void EpicGameScreen(Shell& shell, const Game& game) {
  int focus = 0;
  std::vector<std::string> shown;  // the buttons last drawn: when they change, focus goes back to the first
  for (;;) {
    RefreshGame(shell, game);
    const auto& info = shell.info[game.app];
    const bool downloading = DownloadingApp(game.app);
    bp::MessageView page;
    page.label = "EPIC GAMES";
    page.title = game.name;
    std::vector<std::string> actions;
    if (downloading) {
      page.text = "Downloading to " + download->drive + ". Follow it under Downloads; you can keep using OrbisDesk.";
      page.permille = download->Permille();
      actions = {"STOP DOWNLOAD", "BACK"};
    } else if (info.installed) {
      page.text = "Installed on " + info.drive_name + (info.bytes ? " (" + Size(info.bytes) + ")" : std::string()) +
                  ".";
      actions = {"PLAY", "UNINSTALL", "BACK"};
    } else if (info.paused) {
      page.text = "The download was stopped. Go on downloads only what is missing.";
      actions = {"GO ON", "DELETE DOWNLOAD", "BACK"};
    } else {
      page.text = "In your Epic Games library. Install downloads the game's Windows version into its own Epic Games "
                  "folder on the drive you choose.";
      actions = {"INSTALL", "BACK"};
    }
    if (actions != shown || focus >= static_cast<int>(actions.size())) focus = 0;
    shown = actions;
    page.buttons = actions;
    page.focus = focus;
    page.hints = {{bp::kCross, "", actions[static_cast<std::size_t>(focus)]}, {bp::kNoButton, bp::kLeftRight, "CHOOSE"},
                  {bp::kCircle, "", "BACK"}};
    Present([&](bp::Painter& p) { bp::DrawMessage(p, page); });
    const int count = static_cast<int>(actions.size());
    const unsigned keys = STEAM_UI_CROSS | STEAM_UI_CIRCLE | STEAM_UI_LEFT | STEAM_UI_RIGHT;
    // while it downloads the page is drawn again every second (its progress bar); else it waits for a button
    const unsigned button = downloading ? steam_ui_wait_for(keys, 1000) : steam_ui_wait(keys);
    if (button == STEAM_UI_LEFT) focus = (focus + count - 1) % count;
    else if (button == STEAM_UI_RIGHT) focus = (focus + 1) % count;
    else if (button == STEAM_UI_CIRCLE) return;
    else if (button == STEAM_UI_CROSS) {
      const std::string& action = actions[static_cast<std::size_t>(focus)];
      if (action == "BACK") return;
      if (action == "PLAY") {
        EpicPlay(shell, game);
      } else if (action == "INSTALL") {
        EpicInstall(shell, game);
        if (DownloadingApp(game.app)) return;  // under Downloads now
      } else if (action == "GO ON") {
        EpicResume(shell, game);
        if (DownloadingApp(game.app)) return;
      } else if (action == "STOP DOWNLOAD") {
        if (DownloadingApp(game.app)) download->cancel = true;
        return;
      } else if (action == "UNINSTALL") {
        orbisdesk::GameStorage storage;
        const std::string root = EpicFindRoot(shell, game, true, &storage);
        if (!root.empty()) EpicDelete(shell, game, root, true);
      } else if (action == "DELETE DOWNLOAD") {
        const std::string root = EpicFindRoot(shell, game, false, nullptr);
        if (!root.empty()) EpicDelete(shell, game, root, false);
      }
    }
  }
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
void EpicGameInfo(Shell&, const Game&, GameInfo*) {}
void EpicResume(Shell&, const Game&) {}

#endif
