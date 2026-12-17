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
                 " IS DOWNLOADING NOW. ADD THIS GAME TO THE QUEUE, OR INSTALL IT ONCE THAT ONE HAS FINISHED.");
  return false;
}

bool EpicDetailsFor(Shell& shell, const Game& game, bool again, oe::GameDetails* out);  // below, with the page

// The download queue (steam_bigpicture_state.inc.cpp), as a Steam game joins it: by its app id, with every question
// asked now. A stopped download goes on in its own folder; otherwise the drive is the default one or the picker's.
// The page then shows what it takes and where it goes, and Cross queues it (QUEUE ANYWAY when the drive is short of
// space or can't be measured). Its turn starts it without asking anything (EpicRunQueued).
void EpicQueue(Shell& shell, const Game& game) {
  if (!epic_account) return;
  if (IsInstallQueued(game.app) || DownloadingApp(game.app)) {
    StorageMessage("DOWNLOAD QUEUE\n" + game.name + " IS ALREADY DOWNLOADING OR QUEUED.");
    return;
  }
  orbisdesk::GameStorage storage;
  std::string root = EpicFindRoot(shell, game, false, &storage);
  const bool stopped = !root.empty();
  if (!stopped) {
    bool make_default = false;
    if (!DefaultInstallStorage(&storage) &&
        !ChooseStorage("ADD TO QUEUE\n" + game.name, "", &storage, 0, true, &make_default))
      return;
    if (make_default) SaveDefaultStorageId(storage.id);
    root = EpicRootOn(storage, game.epic_id);
  }
  oe::GameDetails details;
  const bool sized = EpicDetailsFor(shell, game, false, &details) && details.status == oe::GameDetails::Status::kOk &&
                     !details.installer_only;
  const auto space = orbisdesk::MeasureFreeSpace(root);
  const bool short_of_space = space.ok && sized && space.bytes < details.install_bytes;
  const bool anyway = !space.ok || short_of_space;
  steam_ui_show(("ADD TO DOWNLOAD QUEUE\n" + game.name +
                 "\nDOWNLOAD SIZE: " + (sized ? Size(details.download_bytes) : std::string("NOT KNOWN YET")) +
                 "\nINSTALL SIZE: " + (sized ? Size(details.install_bytes) : std::string("NOT KNOWN YET")) +
                 "\nFREE ON SELECTED STORAGE: " + (space.ok ? Size(space.bytes) : std::string("COULD NOT BE MEASURED")) +
                 (short_of_space ? "\n" WARN_LINE "NOT ENOUGH SPACE FOR THE GAME ON THIS DRIVE." : "") +
                 "\nFOLDER: " + orbisdesk::StorageWindowsPath(root, "") +
                 (stopped ? "\nTHE STOPPED DOWNLOAD GOES ON THERE, DOWNLOADING ONLY WHAT IS MISSING." : "") +
                 "\nIT STARTS AFTER " + (DownloadRunning() ? Upper(download->name) : std::string("THE GAMES BEFORE IT")) +
                 ", WITHOUT ASKING ANYTHING." +
                 (anyway ? PAGE_FOOTER "X: QUEUE ANYWAY     O: BACK" : PAGE_FOOTER "X: ADD TO QUEUE     O: BACK"))
                    .c_str(),
                nullptr);
  if (steam_ui_wait(STEAM_UI_CROSS | STEAM_UI_CIRCLE) != STEAM_UI_CROSS) return;
  if (!QueueInstall(game.app, {storage.id, "", anyway})) {
    StorageMessage("DOWNLOAD QUEUE\nTHIS GAME IS ALREADY DOWNLOADING OR QUEUED, OR THE QUEUE IS FULL.");
    return;
  }
  note("PWEPIC queue added stopped=%d external=%d sized=%d anyway=%d", stopped, storage.external, sized, anyway);
  if (!DownloadRunning()) queued_install_auto_start = true;
  StorageMessage("DOWNLOAD QUEUE\n" + game.name + " ADDED. IT STARTS AFTER THE GAMES BEFORE IT.");
}

// A queued Epic game's turn (RunQueuedInstall): its stopped download's folder, or the drive it was queued with;
// nothing is asked. False when it can't start (signed out, the drive gone, installed meanwhile): the queue skips it.
bool EpicRunQueued(Shell& shell, const Game& game, const std::string& storage_id) {
  if (!epic_account || DownloadRunning()) return false;
  // before the folder is made: signed out, the install can't get a token and would leave it, read as a stopped
  // download. (A sign-in not yet confirmed at start, `offline`, still starts: the installer's token waits for it.)
  if (epic_account->View().state != oe::AccountState::kSignedIn) {
    note("PWEPIC queue skipped reason=signed-out");
    return false;
  }
  if (!EpicFindRoot(shell, game, true, nullptr).empty()) {
    note("PWEPIC queue skipped reason=installed");
    return false;
  }
  orbisdesk::GameStorage storage;
  std::string root = EpicFindRoot(shell, game, false, &storage);
  if (root.empty()) {
    auto drives = orbisdesk::GameStorages();
    const auto selected = std::find_if(drives.begin(), drives.end(),
                                       [&](const orbisdesk::GameStorage& drive) { return drive.id == storage_id; });
    std::string storage_error;
    if (selected == drives.end() || !orbisdesk::PrepareGameStorage(&*selected, &storage_error)) {
      note("PWEPIC queue skipped reason=storage-unavailable");
      return false;
    }
    storage = *selected;
    root = EpicRootOn(storage, game.epic_id);
  }
  note("PWEPIC queue start external=%d", storage.external);
  StartEpicInstall(shell, game, storage, root);
  return DownloadingApp(game.app);
}

// The queue's front is an Epic game the library doesn't hold yet because Epic's list is still being read at start:
// the queue waits for it rather than dropping it. Only while a list is coming: signed in with no saved list and no
// network, nothing comes this session, and waiting would hold every Steam game queued behind it.
bool EpicQueueWaiting(std::uint32_t app) {
  if (!epic_account || !(app & 0x40000000u)) return false;
  const auto view = epic_account->View();
  if (view.state == oe::AccountState::kStarting) return true;
  // read now, or read and not yet taken into the library (TakeEpic, between screens)
  return view.state == oe::AccountState::kSignedIn && epic_games.empty() && (view.loading || !view.games.empty());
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

// The Epic game PLAY runs now (0: none): an update stages its files meanwhile and puts them in place once it ends.
std::atomic<std::uint32_t> epic_playing_app{0};

// Updates the installed game at `root` to Epic's live build, as a download (oe::RunUpdate): only the files that changed
// are downloaded beside the game, then put in place. Started again it carries on: a stopped staging keeps what it got,
// and files left half put in place are finished first.
void StartEpicUpdate(Shell& shell, const Game& game, const orbisdesk::GameStorage& storage, const std::string& root) {
  if (!epic_account) return;
  if (DownloadRunning()) {  // not EpicCanDownload: its text is about installing
    StorageMessage("DOWNLOADS\n" + game.name + "\n" + Upper(download->name) +
                   " IS DOWNLOADING NOW. UPDATE THIS GAME ONCE IT HAS FINISHED.");
    return;
  }
  download = std::make_unique<Download>();
  Download* d = download.get();
  d->epic = true;
  d->epic_update = true;
  d->app = game.app;
  d->name = game.name;
  d->root = root;
  d->storage = storage;
  d->drive = DriveShort(storage);
  const std::string ca = shell.context.ca, title = game.name;
  const std::uint32_t app = game.app;
  d->work = [d, root, title, ca, app] {
    oe::InstallHooks hooks;
    hooks.make_transport = [ca] { return playden::epic::ClientTransport(ca); };
    hooks.free_bytes = [](const std::string& path) -> std::uint64_t {
      const auto free = orbisdesk::MeasureFreeSpace(path);
      return free.ok ? free.bytes : std::numeric_limits<std::uint64_t>::max();
    };
    hooks.log = [](const std::string& line) { note("%s", line.c_str()); };
    hooks.parallel = EpicDownloadWorkers();
    d->progress.phase = 0;
    const auto outcome = oe::RunUpdate(
        *epic_account, root, title, hooks, d->cancel,
        [d](std::uint64_t done, std::uint64_t total) {
          d->progress.total_bytes = total;
          d->progress.done_bytes = done;
          d->progress.fetched_bytes = done;
          d->progress.phase = 1;
        },
        [app] { return epic_playing_app.load() != app; });
    using E = oe::InstallOutcome::Error;
    d->result.ok = outcome.error == E::kNone;
    d->result.canceled = outcome.error == E::kCanceled && !outcome.waiting_for_game;
    d->result.failure = outcome.waiting_for_game ? "the game is running" : oe::InstallErrorText(outcome.error);
    if (d->result.ok)
      d->page = "UPDATED\n" + Upper(title) + "\nTHE GAME IS NOW AT BUILD " + Upper(outcome.record.build_version) + " (" +
                std::to_string(outcome.staged_files) + " FILES DOWNLOADED, " + std::to_string(outcome.deleted) +
                " REMOVED).";
    else if (outcome.waiting_for_game)
      d->page = "UPDATE READY\n" + Upper(title) +
                "\nTHE GAME WAS RUNNING. GO ON UPDATING (OR FINISH UPDATE) ON ITS PAGE PUTS THE NEW FILES IN PLACE, WITHOUT "
                "DOWNLOADING AGAIN.";
    else if (!d->result.canceled)
      d->page = "NOT UPDATED\n" + Upper(title) + "\n" + Upper(d->result.failure) +
                " THE GAME STAYS AS IT WAS; UPDATE GOES ON FROM WHAT WAS DOWNLOADED.";
    d->done = true;
    steam_ui_poke();
  };
  pthread_attr_t attributes;
  pthread_attr_init(&attributes);
  pthread_attr_setstacksize(&attributes, 2 << 20);
  d->threaded = pthread_create(&d->runner, &attributes, DownloadThread, d) == 0;
  pthread_attr_destroy(&attributes);
  note("PWEPIC update queued threaded=%d step=%s", d->threaded, oe::UpdateStepName(oe::PendingUpdate(root)));
  if (!d->threaded) {
    d->result.failure = "the download thread could not be started";
    d->done = true;
  }
}

// Deletes the game's folder (or a stopped install's), after asking.
void EpicDelete(Shell& shell, const Game& game, const std::string& root, bool installed) {
  if (!Confirm("EPIC GAMES", installed ? "Uninstall " + game.name + "?" : "Delete the download of " + game.name + "?",
               installed ? "The game's files are deleted from this drive. It stays in your Epic library, so you can "
                           "install it again."
                         : "What was downloaded so far is deleted. Installing the game later starts from the beginning.",
               installed ? "UNINSTALL" : "DELETE", "KEEP IT", true, 1))
    return;
  if (installed) {  // its shortcuts and PS4 tile go with it, as a Steam game's do
    const auto links = orbisdesk::RemoveStoreShortcuts(game.app, game.name, "Epic Games");
    note("PWEPIC uninstall shortcuts desktop=%s start=%s", links.desktop.c_str(), links.start.c_str());
    if (HomeTileMade(game.app)) HomeTileRemove(game, false);
  }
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

// The program Play starts. The one chosen with EXECUTABLE comes first: orbisdesk::LaunchOverride, kept in the game's
// folder as a Steam game's is, so it stays after restarts and goes with an uninstall. When that program is gone, or
// none was chosen, it is the manifest's. Paths are game-relative with '/' separators; `folder` is "" for the game's
// folder itself.
struct EpicProgram {
  std::string exe, folder, arguments;
  bool chosen = false, chosen_missing = false;
};
std::string EpicRelative(std::string path) {
  std::replace(path.begin(), path.end(), '\\', '/');
  while (!path.empty() && path.front() == '/') path.erase(0, 1);
  // a ".." folder would leave the game's folder; a name like "Game..exe" is fine
  for (std::size_t at = 0; at <= path.size();) {
    const std::size_t end = std::min(path.find('/', at), path.size());
    const std::string part = path.substr(at, end - at);
    if (part == "..") return std::string();
    at = end + 1;
  }
  if (path == ".") path.clear();
  return path;
}
std::string EpicFolderOf(const std::string& exe) {
  const auto slash = exe.rfind('/');
  return slash == std::string::npos ? "" : exe.substr(0, slash);
}
EpicProgram EpicLaunchProgram(const std::string& root, const oe::InstallRecord& record) {
  EpicProgram out;
  const auto chosen = orbisdesk::ReadLaunchOverride(root);
  if (chosen.set) {
    const std::string exe = EpicRelative(chosen.program);
    if (!exe.empty() && orbisdesk::PathExists(root + "/" + exe)) {
      out.exe = exe;
      out.folder = chosen.folder.empty() ? EpicFolderOf(exe) : EpicRelative(chosen.folder);
      out.arguments = chosen.arguments;
      out.chosen = true;
      return out;
    }
    out.chosen_missing = true;
  }
  out.exe = EpicRelative(record.launch_exe);
  out.folder = EpicRelative(record.launch_working_dir);
  if (out.folder.empty()) out.folder = EpicFolderOf(out.exe);
  out.arguments = record.launch_arguments;
  return out;
}

bool EpicPlay(Shell& shell, const Game& game) {
  orbisdesk::GameStorage storage;
  const std::string root = EpicFindRoot(shell, game, true, &storage);
  auto record = root.empty() ? std::nullopt : oe::ReadInstallRecord(root);
  if (!record) {
    StorageMessage("PLAY\n" + game.name + "\nTHE GAME IS NOT ON A DRIVE THAT IS CONNECTED NOW.");
    return false;
  }
  if (oe::PendingUpdate(root) == oe::UpdateStep::kApplying) {  // its files are half the old build's, half the new's
    StorageMessage("PLAY\n" + game.name + "\nAN UPDATE IS BEING PUT IN PLACE. FINISH UPDATE ON THE GAME'S PAGE FIRST.");
    return false;
  }
  const EpicProgram program = EpicLaunchProgram(root, *record);
  if (program.exe.empty() || !orbisdesk::PathExists(root + "/" + program.exe)) {
    note("PWEPIC play no_program record_exe=%d chosen_missing=%d", !record->launch_exe.empty(), program.chosen_missing);
    StorageMessage("PLAY\n" + game.name + "\nTHE GAME'S PROGRAM IS MISSING. UNINSTALL IT AND INSTALL IT AGAIN.");
    return false;
  }
  orbisdesk::LaunchEntry entry;
  entry.ok = true;
  entry.image = orbisdesk::StorageWindowsPath(root, program.exe);
  entry.directory = orbisdesk::StorageWindowsPath(root, program.folder);
  entry.arguments = program.arguments;  // Epic's sign-in arguments follow, for the chosen program too
  entry.chosen = program.chosen;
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
  epic_playing_app = game.app;
  const auto outcome = LaunchAndWait(shell, game, entry);
  epic_playing_app = 0;
  playden::platform::ZeroizeSecret(entry.arguments);
  if (record->ownership_token) unlink(ovt_file.c_str());  // the game has read it; it goes as soon as the game ends
  note("PWEPIC play end started=%d ended=%d seconds=%lld state=%d value=%u", outcome.started, outcome.ended,
       static_cast<long long>(outcome.seconds), outcome.state, outcome.value);
  return outcome.ended;
}

// An installed game's Desktop and Start shortcuts (2026-12-17): steam-open --store <app>
// (orbisdesk::WriteStoreShortcuts), which the title's client starts as PLAY does, with PLAY's program as their icon.
orbisdesk::ShortcutResult EpicShortcuts(std::uint32_t app, const std::string& name, const std::string& root) {
  const auto record = root.empty() ? std::nullopt : oe::ReadInstallRecord(root);
  std::string icon;
  if (record) {
    const EpicProgram program = EpicLaunchProgram(root, *record);
    if (!program.exe.empty()) icon = orbisdesk::StorageWindowsPath(root, program.exe);
  }
  return orbisdesk::WriteStoreShortcuts(app, name, "Epic Games", icon);
}

// Create shortcuts in Settings: skipped "not installed" when the game is on no connected drive
orbisdesk::ShortcutResult EpicShortcutsFor(Shell& shell, const Game& game) {
  const std::string root = EpicFindRoot(shell, game, true, nullptr);
  if (root.empty()) {
    orbisdesk::ShortcutResult none;
    none.prefix = true;
    none.skipped = "not installed";
    return none;
  }
  return EpicShortcuts(game.app, game.name, root);
}

// ---- an Epic game's details for its page ----
// What an install downloads and takes, the build, the program it starts and whether it needs Epic online, asked of
// Epic on a thread the first time a page opens (oe::FetchGameDetails) and kept for the title's life. An answer that
// failed is asked again the next time the page opens.
// One worker asks Epic, one game at a time, the page opened last first. A game's details mean its whole manifest (and
// each DLC's) downloaded and parsed: a large build's is tens of MB, and several asked at once beside an install ran
// the title's memory out (std::bad_alloc, the title gone). Pages paged past wait their turn, the oldest dropped.
struct EpicDetailsStore {
  struct Ask {
    std::string id, namespace_id, app_name;
  };
  std::mutex mutex;
  std::map<std::string, oe::GameDetails> answers;  // by catalog item ID
  std::set<std::string> asking;                    // waiting or being asked
  std::vector<Ask> waiting;                        // the newest last: the worker takes it first
  bool worker = false;
};
constexpr std::size_t kEpicDetailsWaiting = 3;
EpicDetailsStore* epic_details = new EpicDetailsStore;  // never freed: an asking thread may outlive every page

// Starts asking for `game` when it has no answer yet (or, `again`, a failed one); false while there is none to show.
bool EpicDetailsFor(Shell& shell, const Game& game, bool again, oe::GameDetails* out) {
  std::string namespace_id, app_name;
  for (const auto& known : epic_games)
    if (known.catalog_item_id == game.epic_id) namespace_id = known.namespace_id, app_name = known.app_name;
  std::lock_guard<std::mutex> lock(epic_details->mutex);
  const auto found = epic_details->answers.find(game.epic_id);
  const bool have = found != epic_details->answers.end();
  const bool settled = have && (found->second.status == oe::GameDetails::Status::kOk ||
                                found->second.status == oe::GameDetails::Status::kNotInstallable);
  if (have) *out = found->second;
  if (settled || (have && !again) || !epic_account || namespace_id.empty() || epic_details->asking.count(game.epic_id))
    return have;
  epic_details->asking.insert(game.epic_id);
  epic_details->waiting.push_back({game.epic_id, namespace_id, app_name});
  if (epic_details->waiting.size() > kEpicDetailsWaiting) {  // paged past: asked again when its page opens
    epic_details->asking.erase(epic_details->waiting.front().id);
    epic_details->waiting.erase(epic_details->waiting.begin());
  }
  if (epic_details->worker) return have;
  epic_details->worker = true;
  const std::string ca = shell.context.ca;
  oe::Account* account = epic_account;
  std::thread([account, ca] {
    static const std::atomic<bool> no_cancel{false};
    for (;;) {
      EpicDetailsStore::Ask ask;
      {
        std::lock_guard<std::mutex> next(epic_details->mutex);
        if (epic_details->waiting.empty()) {
          epic_details->worker = false;
          return;
        }
        ask = std::move(epic_details->waiting.back());
        epic_details->waiting.pop_back();
      }
      oe::GameDetails answer;
      try {
        answer = oe::FetchGameDetails(*account, ask.namespace_id, ask.id, ask.app_name, playden::epic::ClientTransport(ca),
                                      no_cancel, [](const std::string& line) { note("%s", line.c_str()); });
      } catch (const std::bad_alloc&) {  // the page says Epic did not answer; the title goes on
        answer = oe::GameDetails{};
        answer.status = oe::GameDetails::Status::kFailed;
        answer.why = "not enough memory";
        note("PWEPIC details result=out_of_memory");
      }
      {
        std::lock_guard<std::mutex> done(epic_details->mutex);
        epic_details->answers[ask.id] = std::move(answer);
        epic_details->asking.erase(ask.id);
      }
      steam_ui_poke();
    }
  }).detach();
  return have;
}

bool EpicDetailsAsking(const Game& game) {
  std::lock_guard<std::mutex> lock(epic_details->mutex);
  return epic_details->asking.count(game.epic_id) != 0;
}

// The DLC an install takes, as one fact: "2 · Dead Money, Honest Hearts (1.2 GB)".
std::string EpicDlcFact(const oe::GameDetails& details) {
  std::string names;
  std::uint64_t bytes = 0;
  for (const auto& d : details.dlc) {
    bytes += d.install_bytes;
    const std::string name = d.title.empty() ? "untitled" : d.title;
    if (names.size() + name.size() > 90) {
      names += names.empty() ? "" : ", \xe2\x80\xa6";
      break;
    }
    names += (names.empty() ? "" : ", ") + name;
  }
  return std::to_string(details.dlc.size()) + "  \xc2\xb7  " + names + " (" + Size(bytes) + ")";
}

// Epic has another build of the game, or of a DLC it holds, or a DLC it owns now that the install lacks.
bool EpicNewer(const oe::GameDetails& details, const oe::InstallRecord& record) {
  if (details.build_version != record.build_version) return true;
  if (details.dlc_failed) return false;
  for (const auto& live : details.dlc) {
    bool held = false;
    for (const auto& d : record.dlc)
      if (d.catalog_item_id == live.catalog_item_id) held = d.build_version == live.build_version;
    bool left_out = false;
    for (const auto& id : record.excluded_dlc) left_out = left_out || id == live.catalog_item_id;
    if (!held && !left_out) return true;
  }
  return false;
}

std::string EpicOnlineFact(bool can_run_offline, bool ownership_token) {
  if (ownership_token) return "Needed to start  \xc2\xb7  the game checks its ownership token";
  if (!can_run_offline) return "Needed to start";
  return "Signs in when online  \xc2\xb7  starts offline too";
}

// The page as Steam's games have it (GameViewFor): the cover, a status line, the facts and a note, its buttons in
// `actions`.
bp::GameView EpicGameView(Shell& shell, const Game& game, bool asking_again, std::vector<std::string>* actions) {
  bp::GameView view;
  view.frame = FrameFor(shell, bp::kLibrary);
  view.cover = CoverFor(shell, game);
  view.status_chip = "EPIC GAMES";
  const auto& info = shell.info[game.app];
  actions->clear();
  auto add = [&](const std::string& label, bool disabled = false) {
    view.buttons.push_back(label);
    view.disabled.push_back(disabled);
    actions->push_back(label);
  };
  oe::GameDetails details;
  const bool have = EpicDetailsFor(shell, game, asking_again, &details);
  const bool asking = EpicDetailsAsking(game);
  const bool sized = have && details.status == oe::GameDetails::Status::kOk && !details.installer_only;
  const std::string checking = asking ? "Asking Epic\xe2\x80\xa6" : "Epic did not answer";
  if (DownloadingApp(game.app)) {
    view.state = bp::kDownloading;
    download->Sample();
    const int permille = download->Permille();
    view.progress = permille;
    view.status = download->cancel.load() ? "STOPPING..."
                  : (download->epic_update ? "UPDATING \xc2\xb7 " : "DOWNLOADING \xc2\xb7 ") + Percent(permille);
    add(download->epic_update ? "STOP UPDATE" : "STOP DOWNLOAD", download->cancel.load());
    if (download->epic_update) {
      view.facts = {{"UPDATE TO", sized ? details.build_version : checking},
                    {"LOCATION", orbisdesk::StorageWindowsPath(download->root, "")}};
      view.note = "Only the files that changed are downloaded, beside the game; it stays playable until they go in "
                  "place. Stopping keeps what was downloaded.";
      return view;
    }
    view.facts = {{"DOWNLOAD SIZE", sized ? Size(details.download_bytes) : checking},
                  {"INSTALL SIZE", sized ? Size(details.install_bytes) : checking},
                  {"INSTALL TO", orbisdesk::StorageWindowsPath(download->root, "")}};
    view.note = "The download goes on while you use the rest of OrbisDesk. Follow it under Downloads; stopping keeps "
                "what was downloaded.";
    return view;
  }
  if (info.installed) {
    orbisdesk::GameStorage storage;
    const std::string root = EpicFindRoot(shell, game, true, &storage);
    const auto record = root.empty() ? std::nullopt : oe::ReadInstallRecord(root);
    view.state = bp::kInstalled;
    view.status = "INSTALLED ON " + Upper(info.drive_name.empty() ? "this console" : info.drive_name);
    view.cross_hint = true;
    const auto pending = root.empty() ? oe::UpdateStep::kNone : oe::PendingUpdate(root);
    const bool newer = record && sized && EpicNewer(details, *record);
    // an update runs in the one download slot: while another game downloads its buttons wait (StartEpicUpdate)
    const bool other_download = DownloadRunning();
    if (pending == oe::UpdateStep::kApplying) {
      view.status += "  \xc2\xb7  UPDATE HALF IN PLACE";
      add("FINISH UPDATE", other_download);
      add("PLAY", true);
    } else if (pending == oe::UpdateStep::kStaging) {
      view.status += "  \xc2\xb7  UPDATE STOPPED";
      add("PLAY", !record);
      add("GO ON UPDATING", other_download);
      add("DISCARD UPDATE");
    } else {
      if (newer) view.status += "  \xc2\xb7  UPDATE AVAILABLE";
      add("PLAY", !record);
      if (newer) add("UPDATE", other_download);
    }
    if (record && pending != oe::UpdateStep::kApplying) add("EXECUTABLE");
    // as a Steam game's page (2026-12-17): its PS4 tile here, UNINSTALL under OPTIONS, Circle goes back
    if (HomeTilesAvailable()) {
      const bool tile = HomeTileMade(game.app);
      add(tile ? "REMOVE PS4 TILE" : "ADD TO PS4 HOME", !tile && !record);
    }
    view.chip = info.drive_name.empty() ? "" : Upper(info.drive_name);
    view.facts.push_back({"SIZE", Size(record && record->install_bytes ? record->install_bytes : info.bytes)});
    view.facts.push_back({"LOCATION", orbisdesk::StorageWindowsPath(root, "")});
    const EpicProgram program = record ? EpicLaunchProgram(root, *record) : EpicProgram{};
    if (record) {
      view.facts.push_back({"STARTS", program.exe + (program.chosen ? "  \xc2\xb7  CHOSEN" : "")});
      view.facts.push_back({"VERSION", record->build_version +
                                           (sized && details.build_version != record->build_version
                                                ? "  \xc2\xb7  EPIC HAS " + details.build_version
                                                : std::string())});
      view.facts.push_back({"EPIC ONLINE", EpicOnlineFact(record->can_run_offline, record->ownership_token)});
      if (!record->dlc.empty() || (sized && !details.dlc.empty()))
        view.facts.push_back({"DLC", std::to_string(record->dlc.size()) + " installed" +
                                         (sized && details.dlc.size() > record->dlc.size()
                                              ? "  \xc2\xb7  " + std::to_string(details.dlc.size()) + " owned"
                                              : std::string())});
      if (pending == oe::UpdateStep::kApplying) {
        view.note = "An update was stopped while its files were going in place. Finish update completes it from what "
                    "was downloaded, without the network; the game can't be played until then.";
        view.note_warn = true;
      } else if (pending == oe::UpdateStep::kStaging) {
        view.note = "An update was stopped. Go on updating downloads only what is still missing; discard update deletes "
                    "what it downloaded. The game stays as it is meanwhile.";
      } else if (newer) {
        view.note = "Epic has a newer build. Update downloads only the files that changed, beside the game, and puts "
                    "them in place once the game isn't running.";
      } else if (program.chosen_missing) {
        view.note = "The program chosen with EXECUTABLE is not in the game's folder any more, so Play starts Epic's, " +
                    Basename(program.exe) + ". EXECUTABLE chooses another one.";
        view.note_warn = true;
      } else {
        view.note = "Play signs the game in to Epic with your account, then starts " + Basename(program.exe) +
                    (program.chosen ? " (chosen with EXECUTABLE)" : "") +
                    ". The game takes the screen; this page comes back when it closes.";
      }
    } else {
      view.note = "The game's install record can't be read, so it can't be started. Uninstall it and install it again.";
      view.note_warn = true;
    }
    return view;
  }
  view.state = info.paused ? bp::kPaused : bp::kNotInstalled;
  view.cross_hint = true;
  const bool blocked = have && details.status == oe::GameDetails::Status::kNotInstallable;
  // another game downloads: this one can join the queue (its questions asked now) instead
  const bool other_download = DownloadRunning();
  if (IsInstallQueued(game.app)) {
    view.status = "QUEUED \xc2\xb7 STARTS AFTER THE ACTIVE DOWNLOAD";
    add("REMOVE FROM QUEUE");
  } else if (info.paused) {
    view.status = "STOPPED  \xc2\xb7  GO ON DOWNLOADS ONLY WHAT IS MISSING";
    add("GO ON", other_download);
    if (other_download) add("ADD TO QUEUE");
    add("DELETE DOWNLOAD");
  } else {
    view.status = sized ? "NOT INSTALLED  \xc2\xb7  NEEDS " + Size(details.install_bytes)
                  : blocked ? "CAN'T BE INSTALLED HERE"
                            : "NOT INSTALLED";
    add("INSTALL", blocked || other_download);
    if (other_download && !blocked) add("ADD TO QUEUE");
  }
  orbisdesk::GameStorage target;
  std::string to = "Asks every time  \xc2\xb7  SETTINGS CHANGES IT";
  bool short_of_space = false;
  if (DefaultInstallStorage(&target)) {
    to = DriveShort(target);
    if (target.free.ok) {
      to += "  \xc2\xb7  " + Size(target.free.bytes) + " free";
      short_of_space = sized && target.free.bytes < details.install_bytes;
    }
  }
  if (blocked) {
    view.facts = {{"EPIC", details.why}};
    view.note = details.why;
    view.note_warn = true;
    return view;
  }
  view.facts = {{"DOWNLOAD SIZE", sized ? Size(details.download_bytes)
                                        : have && details.installer_only ? "Not known: the build is the game's own "
                                                                           "installer"
                                                                         : checking},
                {"INSTALL SIZE", sized ? Size(details.install_bytes) : have && details.installer_only ? "Not known" : checking},
                {"INSTALL TO", to}, {"LANGUAGE", LanguageName(SteamLanguage()) + "  \xc2\xb7  SETTINGS CHANGES IT"}};
  if (have && details.status == oe::GameDetails::Status::kOk) {
    view.facts.push_back({"VERSION", details.build_version});
    view.facts.push_back({"STARTS", details.launch_exe});
    view.facts.push_back({"EPIC ONLINE", EpicOnlineFact(details.can_run_offline, details.ownership_token)});
    if (!details.dlc.empty()) view.facts.push_back({"DLC", EpicDlcFact(details)});
    if (!details.developer.empty()) view.facts.push_back({"DEVELOPER", details.developer});
  }
  if (short_of_space) {
    view.note = "Not enough space on " + DriveShort(target) + ": the game takes " + Size(details.install_bytes) +
                ". Free some space, or choose another drive under Settings.";
    view.note_warn = true;
  } else if (have && details.status == oe::GameDetails::Status::kSignedOut) {
    view.note = "Sign in under Settings \xe2\x80\xba Epic Games account to install this game.";
    view.note_warn = true;
  } else {
    view.note = "Install downloads the game's Windows version from Epic into its own Epic Games folder on the drive" +
                std::string(have && !details.dlc.empty() ? ", with the DLC you own (counted in the sizes)" : "") +
                ". You can keep using OrbisDesk while it downloads.";
  }
  return view;
}

// ---- an installed Epic game's executable ----
// EXECUTABLE on an Epic game's page chooses what Play starts, as it does for a Steam game: the program (any exe in the
// game's folder), the folder it starts in and its launch options, kept in the game's folder (orbisdesk::LaunchOverride).
// Play still adds Epic's sign-in arguments after the options: a game that uses Epic online needs them.
void EpicExecutableScreen(Shell& shell, const Game& game, const std::string& root, const oe::InstallRecord& record) {
  auto edited = orbisdesk::ReadLaunchOverride(root);
  const bool had = edited.set;
  auto windows = [&](const std::string& relative) {
    return relative.empty() || relative == "." ? orbisdesk::StorageWindowsPath(root, "") : orbisdesk::StorageWindowsPath(root, relative);
  };
  const std::string epics = EpicRelative(record.launch_exe).empty() ? "EPIC'S" : "EPIC'S: " + Basename(EpicRelative(record.launch_exe));
  trace_note("PWEPIC launch_exe open chosen=%d", had);
  int selected = 0;
  for (;;) {
    bp::DetailsView view;
    view.label = "EXECUTABLE";
    view.cover = CoverFor(shell, game);
    view.title = game.name;
    view.rows = {{"Program", edited.set ? windows(edited.program) : epics, false, !edited.set},
                 {"Start in", edited.set ? windows(edited.folder.empty() ? EpicFolderOf(edited.program) : edited.folder) : "AS EPIC SAYS", false, !edited.set},
                 {"Launch options", edited.set ? (edited.arguments.empty() ? "NONE" : edited.arguments) : "AS EPIC SAYS", false, !edited.set}};
    view.buttons = {"SAVE", "USE EPIC'S", "CANCEL"};
    view.selected = selected;
    view.note = "Play starts the program chosen here, with Epic's sign-in after its launch options. It is kept in the "
                "game's folder: it stays after restarts and updates. Only programs in the game's folder can be chosen.";
    view.hints = {{bp::kNoButton, bp::kUpDown, "CHOOSE"}, {bp::kCross, "", selected < 3 ? "CHANGE" : "SELECT"},
                  {bp::kNoButton, "OPTIONS", "SAVE"}, {bp::kCircle, "", "CANCEL"}};
    Present([&](bp::Painter& p) { bp::DrawDetails(p, view); });
    const unsigned button = steam_ui_wait(STEAM_UI_UP | STEAM_UI_DOWN | STEAM_UI_LEFT | STEAM_UI_RIGHT | STEAM_UI_CROSS |
                                          STEAM_UI_CIRCLE | STEAM_UI_OPTIONS);
    if (button == STEAM_UI_CIRCLE) return;
    if (button == STEAM_UI_UP && selected > 0) --selected;
    else if (button == STEAM_UI_DOWN && selected < 5) ++selected;
    else if ((button == STEAM_UI_LEFT || button == STEAM_UI_RIGHT) && selected >= 3)
      selected = 3 + (selected - 3 + (button == STEAM_UI_RIGHT ? 1 : 2)) % 3;
    else if (button == STEAM_UI_OPTIONS || (button == STEAM_UI_CROSS && (selected == 3 || selected == 4))) {
      if (button == STEAM_UI_CROSS && selected == 4) edited = orbisdesk::LaunchOverride{};
      if (!edited.set && !had) return;  // nothing to change
      const bool saved = orbisdesk::WriteLaunchOverride(root, edited);
      note("PWEPIC launch_exe set chosen=%d saved=%d", edited.set, saved);
      if (!saved) StorageMessage("EXECUTABLE\n" + game.name + "\nTHE CHOICE COULD NOT BE SAVED IN THE GAME'S FOLDER.");
      return;
    } else if (button == STEAM_UI_CROSS && selected == 5) {
      return;
    } else if (button == STEAM_UI_CROSS && selected == 0) {
      const std::string program = BrowseFor("CHOOSE THE PROGRAM", {".exe"},
                                            "The game's folder is first. Only folders, .exe files and shortcuts are shown; "
                                            "the name on the right is the one the exe carries.",
                                            root);
      if (program.empty()) continue;
      const std::string unix_path = orbisdesk::WindowsToUnix(program);
      std::string relative;
      if (unix_path.empty() || !InGameFolder(root, unix_path, &relative) || relative.empty()) {
        StorageMessage("EXECUTABLE\nCHOOSE A PROGRAM IN THE GAME'S FOLDER (" + Upper(orbisdesk::StorageWindowsPath(root, "")) + ").");
        continue;
      }
      if (!orbisdesk::ReadExeInfo(unix_path).pe) {
        StorageMessage("EXECUTABLE\nTHIS FILE IS NOT A WINDOWS PROGRAM.");
        continue;
      }
      edited.set = true;
      edited.program = relative;
      edited.folder.clear();
      // Epic's own program brings its arguments
      edited.arguments = orbisdesk::LowerAscii(relative) == orbisdesk::LowerAscii(EpicRelative(record.launch_exe))
                             ? record.launch_arguments
                             : std::string();
    } else if (button == STEAM_UI_CROSS && selected == 1) {
      if (!edited.set) {
        StorageMessage("EXECUTABLE\nCHOOSE THE PROGRAM FIRST. UNTIL THEN THE GAME STARTS AS EPIC SAYS.");
        continue;
      }
      std::string folder = windows(edited.folder.empty() ? EpicFolderOf(edited.program) : edited.folder);
      if (!Keyboard("START IN", view.cover, &folder, 240)) continue;
      std::string relative;
      const std::string unix_path = orbisdesk::WindowsToUnix(folder);
      if (unix_path.empty() || !orbisdesk::PathExists(unix_path) || !InGameFolder(root, unix_path, &relative)) {
        StorageMessage("EXECUTABLE\nTHE FOLDER HAS TO BE THE GAME'S FOLDER OR ONE INSIDE IT.");
        continue;
      }
      edited.folder = relative.empty() ? "." : relative;
    } else if (button == STEAM_UI_CROSS && selected == 2) {
      if (!edited.set) {
        StorageMessage("EXECUTABLE\nCHOOSE THE PROGRAM FIRST. UNTIL THEN THE GAME STARTS AS EPIC SAYS.");
        continue;
      }
      std::string options = edited.arguments;
      if (Keyboard("LAUNCH OPTIONS", view.cover, &options, 240)) edited.arguments = options;
    }
  }
}

// An Epic game's page: play it, install it, follow or stop its download, go on with a stopped one, or uninstall it.
void EpicGameScreen(Shell& shell, const Game& game) {
  int focus = 0;
  bool ask_again = true;  // a failed answer is asked again once, as the page opens
  std::vector<std::string> shown;  // the buttons last drawn: when they change, focus goes back to the first
  for (;;) {
    RefreshGame(shell, game);
    std::vector<std::string> actions;
    bp::GameView view = EpicGameView(shell, game, ask_again, &actions);
    ask_again = false;
    if (actions != shown || focus >= static_cast<int>(actions.size())) focus = 0;
    shown = actions;
    view.focus = focus;
    view.hints = {{bp::kCross, "", actions.empty() ? "" : actions[static_cast<std::size_t>(focus)]},
                  {bp::kNoButton, bp::kLeftRight, "ACTIONS"}};
    if (view.state == bp::kInstalled) view.hints.push_back({bp::kNoButton, "OPTIONS", "UNINSTALL"});
    view.hints.push_back({bp::kCircle, "", "BACK"});
    Present([&](bp::Painter& p) { bp::DrawGame(p, view); });
    const int count = static_cast<int>(actions.size());
    const unsigned keys = STEAM_UI_CROSS | STEAM_UI_CIRCLE | STEAM_UI_LEFT | STEAM_UI_RIGHT | STEAM_UI_OPTIONS;
    // drawn again every second while it downloads (its progress bar) or Epic is asked (an answer pokes it sooner)
    const bool moving = view.state == bp::kDownloading || EpicDetailsAsking(game);
    const unsigned button = moving ? steam_ui_wait_for(keys, 1000) : steam_ui_wait(keys);
    if (button == STEAM_UI_CIRCLE) return;
    if (button == STEAM_UI_OPTIONS) {  // UNINSTALL, as on a Steam game's page
      if (view.state != bp::kInstalled) continue;
      const std::string root = EpicFindRoot(shell, game, true, nullptr);
      if (!root.empty()) EpicDelete(shell, game, root, true);
      continue;
    }
    if (!count) continue;
    if (button == STEAM_UI_LEFT) focus = (focus + count - 1) % count;
    else if (button == STEAM_UI_RIGHT) focus = (focus + 1) % count;
    else if (button == STEAM_UI_CROSS) {
      if (view.disabled[static_cast<std::size_t>(focus)]) continue;
      const std::string& action = actions[static_cast<std::size_t>(focus)];
      if (action == "PLAY") {
        EpicPlay(shell, game);
      } else if (action == "INSTALL") {
        EpicInstall(shell, game);
        if (DownloadingApp(game.app)) return;  // under Downloads now
      } else if (action == "ADD TO QUEUE") {
        EpicQueue(shell, game);
      } else if (action == "REMOVE FROM QUEUE") {
        RemoveQueuedInstall(game.app);
      } else if (action == "GO ON") {
        EpicResume(shell, game);
        if (DownloadingApp(game.app)) return;
      } else if (action == "UPDATE" || action == "GO ON UPDATING" || action == "FINISH UPDATE") {
        orbisdesk::GameStorage storage;
        const std::string root = EpicFindRoot(shell, game, true, &storage);
        if (!root.empty()) StartEpicUpdate(shell, game, storage, root);
        if (DownloadingApp(game.app)) return;  // under Downloads now
      } else if (action == "DISCARD UPDATE") {
        const std::string root = EpicFindRoot(shell, game, true, nullptr);
        std::string failure;
        if (!root.empty() &&
            Confirm("EPIC GAMES", "Discard the update of " + game.name + "?",
                    "What the update downloaded is deleted. The game stays at the build it has.", "DISCARD", "KEEP IT",
                    true, 1) &&
            !oe::DiscardUpdate(root, &failure))
          StorageMessage("EPIC GAMES\n" + game.name + "\n" + Upper(failure));
        note("PWEPIC update discard ok=%d", failure.empty());
      } else if (action == "STOP DOWNLOAD" || action == "STOP UPDATE") {
        if (DownloadingApp(game.app)) download->cancel = true;
        return;
      } else if (action == "EXECUTABLE") {
        orbisdesk::GameStorage storage;
        const std::string root = EpicFindRoot(shell, game, true, &storage);
        const auto record = root.empty() ? std::nullopt : oe::ReadInstallRecord(root);
        if (record) EpicExecutableScreen(shell, game, root, *record);
      } else if (action == "ADD TO PS4 HOME" || action == "REMOVE PS4 TILE") {
        // the tile starts steam-open --store <app>, as the game's shortcuts do: the game starts as PLAY starts it
        if (HomeTileMade(game.app)) {
          HomeTileRemove(game, true);
        } else {
          orbisdesk::LaunchEntry entry;
          entry.ok = true;
          entry.image = orbisdesk::kLauncherImage;
          entry.arguments = orbisdesk::StoreArguments(game.app);
          entry.directory = orbisdesk::kLauncherFolder;
          HomeTileAdd(shell, game, entry, {});
        }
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
bool EpicRunQueued(Shell&, const Game&, const std::string&) { return false; }
bool EpicQueueWaiting(std::uint32_t) { return false; }
bool EpicPlay(Shell&, const Game&) { return false; }
orbisdesk::ShortcutResult EpicShortcuts(std::uint32_t, const std::string&, const std::string&) { return {}; }
orbisdesk::ShortcutResult EpicShortcutsFor(Shell&, const Game&) {
  orbisdesk::ShortcutResult none;
  none.prefix = true;
  none.skipped = "not installed";
  return none;
}

#endif
