// SPDX-License-Identifier: GPL-3.0-or-later
// GOG in Big Picture (only with GOG_STORE: inside OrbisDesk). Included by native/steam/steam_bigpicture.inc.cpp, in
// steam_client.cpp's anonymous namespace, after the Epic screens, whose shape it follows
// (native/epic/epic_ui.inc.cpp).
//
// Settings > GOG account signs in from a phone: the TV shows a QR code for a page the console serves on the local
// network (native/gog/gog_signin.h), which leads to GOG's login and sends back the address GOG ends at. The account's
// games then join the library under Library > GOG, with their GOG covers. A game's page installs it into its own GOG
// Games folder on the chosen drive (native/gog/gog_install.h), as a download under Downloads; once installed, the page
// plays it: the program of the game's primary play task, after the registry values its install scripts set (applied
// once, through the registry seed Play already uses for imported games) and the redistributables its build names that
// the Wine prefix lacks (run once, by steam-open: native/gog/gog_redist.h). When GOG has another build, or the account
// owns other DLC, the page updates the game: only the files that changed are downloaded, beside it, and put in place
// once it isn't running.
//
// The account itself (native/gog/gog_account.cpp) works on its own thread; the shell only reads its View() between
// screens (TakeGog) and joins its games to the library there, where nothing holds a reference into the list.

#ifdef GOG_STORE

namespace og = orbisdesk::gog;

og::Account* gog_account = nullptr;  // made once and kept for the title's life: its thread may still be in a request
std::uint64_t gog_seen = 0;          // the account view merged into the library
std::vector<og::LibraryGame> gog_games;

// the covers: one thread at a time, joined when Big Picture closes
std::thread gog_cover_thread;
std::atomic<bool> gog_covers_done{true}, gog_covers_cancel{false};
bool gog_covers_pending = false;

// GOG's games take app IDs 0x20000000-0x3fffffff: above Steam's, below Epic's (0x40000000 up) and the local games'
// (0x80000000 up).
std::uint32_t GogAppId(std::uint64_t product_id) {
  std::uint32_t hash = 2166136261u;  // FNV-1a over the decimal ID
  for (const char c : std::to_string(product_id)) hash = (hash ^ static_cast<std::uint8_t>(c)) * 16777619u;
  return 0x20000000u | (hash & 0x1fffffffu);
}

bool IsGogAppId(std::uint32_t app) { return (app & 0xe0000000u) == 0x20000000u; }

bool GogAvailable() { return gog_account != nullptr; }

bool GogListShown() {
  if (!gog_account) return false;
  const auto view = gog_account->View();
  return view.state == og::AccountState::kSignedIn || !gog_games.empty();
}

void StartGog(Shell& shell) {
  if (!InOrbisDesk() || gog_account) return;
  og::Account::Options options;
  options.dir = GOG_DIR;
  options.transport = playden::gog::ClientTransport(shell.context.ca);
  options.log = [](const std::string& line) { note("%s", line.c_str()); };
  options.changed = [] { steam_ui_poke(); };
  gog_account = new og::Account(std::move(options));
  gog_account->Start();
  note("PWGOG start");
}

// GOG's games joined to the library (any already there are replaced), by name. Only where nothing holds a reference
// into the list.
void MergeGog(Library* library) {
  auto& games = library->games;
  games.erase(std::remove_if(games.begin(), games.end(), [](const Game& g) { return g.gog; }), games.end());
  for (const auto& gog : gog_games) {
    Game game;
    game.app = GogAppId(gog.product_id);
    game.name = gog.title;
    game.gog = true;
    game.gog_id = gog.product_id;
    game.gog_cover = gog.cover_url;
    games.push_back(std::move(game));
  }
  std::stable_sort(games.begin(), games.end(),
                   [](const Game& a, const Game& b) { return strcasecmp(a.name.c_str(), b.name.c_str()) < 0; });
}

// GOG's covers the art folder doesn't have yet, on a thread: each one asked at the size a cover is drawn at (GOG's
// image host has a 2x cover size), decoded and saved as <app>.cov, else marked <app>.nocover.
void StartGogCovers(Shell& shell) {
  if (!gog_covers_done.load()) {
    gog_covers_pending = true;  // TakeGog starts it again when this one ends
    return;
  }
  if (gog_cover_thread.joinable()) gog_cover_thread.join();
  gog_covers_pending = false;
  std::vector<std::pair<std::uint32_t, std::string>> wanted;
  for (const auto& game : gog_games) {
    if (game.cover_url.empty()) continue;
    const std::uint32_t app = GogAppId(game.product_id);
    const std::string base = std::string(kArtDir) + "/" + std::to_string(app);
    if (orbisdesk::PathExists(base + ".cov") || orbisdesk::PathExists(base + ".nocover")) continue;
    wanted.push_back({app, game.cover_url});
  }
  if (wanted.empty()) return;
  gog_covers_done = false;
  gog_covers_cancel = false;
  orbisdesk::Covers* covers = &shell.covers;
  const std::string ca = shell.context.ca;
  gog_cover_thread = std::thread([wanted, covers, ca] {
    mkdir(kArtDir, 0755);
    steam::HttpClient http(ca);
    int saved = 0, failed = 0;
    for (const auto& [app, url] : wanted) {
      if (gog_covers_cancel.load()) break;
      std::vector<std::uint8_t> body;
      const long status = FetchUrl(http, url, &body, 4 << 20);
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
    note("PWGOG covers asked=%zu saved=%d failed=%d", wanted.size(), saved, failed);
    gog_covers_done = true;
    steam_ui_poke();
  });
}

void StopGogCovers() {
  gog_covers_cancel = true;
  if (gog_cover_thread.joinable()) gog_cover_thread.join();
  gog_covers_done = true;
}

bool SameGogGames(const std::vector<og::LibraryGame>& a, const std::vector<og::LibraryGame>& b) {
  if (a.size() != b.size()) return false;
  for (std::size_t i = 0; i < a.size(); ++i)
    if (a[i].product_id != b[i].product_id || a[i].title != b[i].title || a[i].cover_url != b[i].cover_url) return false;
  return true;
}

// Between screens: the account's games joined to the library when they changed.
void TakeGog(Shell& shell) {
  if (!gog_account) return;
  if (gog_covers_pending && gog_covers_done.load()) StartGogCovers(shell);
  const auto view = gog_account->View();
  if (view.version == gog_seen) return;
  gog_seen = view.version;
  if (SameGogGames(view.games, gog_games)) return;
  gog_games = view.games;
  MergeGog(&shell.library);
  shell.info.clear();
  Refresh(shell);
  StartGogCovers(shell);
  trace_note("PWGOG library merged games=%zu", gog_games.size());
}

// Library's Triangle on the GOG view
void GogRefresh() {
  if (gog_account) gog_account->Refresh();
}

// The Library subtitle's part for GOG: its count, and whether it is being read
std::string GogSubtitle() {
  if (!gog_account) return "";
  const auto view = gog_account->View();
  std::string text;
  if (!gog_games.empty()) text = " \xc2\xb7 " + std::to_string(gog_games.size()) + " GOG";
  if (view.state == og::AccountState::kSignedIn && view.loading) text += " \xc2\xb7 ASKING GOG...";
  return text;
}

// Settings' GOG account row: its value, and its explanation
std::string GogSettingValue() {
  if (!gog_account) return "NOT AVAILABLE";
  const auto view = gog_account->View();
  switch (view.state) {
    case og::AccountState::kStarting: return "CHECKING...";
    case og::AccountState::kSignedOut: return "SIGN IN";
    case og::AccountState::kWaiting:
    case og::AccountState::kExchanging: return "SIGNING IN...";
    case og::AccountState::kSignedIn: return view.username.empty() ? "SIGNED IN" : view.username;
  }
  return "";
}

void GogSettingText(bp::SettingsView* view) {
  view->lead = "Your GOG library, next to your Steam games.";
  view->detail = "Sign in on your phone: scan the code, sign in to GOG there and send back the address GOG shows. "
                 "Your GOG games show under Library \xe2\x80\xba GOG. Install one from its page, then play it from there.";
  view->saved = "The sign-in is kept encrypted on the console in /data/orbisdesk/gog.";
}

// Settings > GOG account: sign in from the phone, or refresh and sign out
void GogAccountScreen(Shell& shell) {
  if (!gog_account) return;
  int focus = 0;
  og::SignInPage page(*gog_account, [](const std::string& line) { note("%s", line.c_str()); });
  std::string shown_url, shown_message;
  for (;;) {
    const auto view = gog_account->View();
    unsigned button = 0;
    switch (view.state) {
      case og::AccountState::kStarting:
        Splash("GOG: CHECKING THE SAVED SIGN-IN");
        button = steam_ui_wait_for(STEAM_UI_CIRCLE, 500);
        if (button == STEAM_UI_CIRCLE) return;
        continue;
      case og::AccountState::kWaiting:
      case og::AccountState::kExchanging: {
        if (!page.open()) {  // the sign-in started elsewhere (it can't): end it
          gog_account->CancelSignIn();
          continue;
        }
        if (page.Ended()) {
          page.Close();
          gog_account->CancelSignIn();
          shown_url.clear();
          StorageMessage("GOG\nTHE SIGN-IN CODE EXPIRED. SIGN IN AGAIN FOR A NEW ONE.");
          continue;
        }
        const std::string url = page.Url();
        const bool exchanging = view.state == og::AccountState::kExchanging || url.empty();
        const std::string key = exchanging ? std::string("exchanging") : url;
        if (key != shown_url || view.message != shown_message) {
          // the address holds the one-time token: on the screen only, never in a log
          if (exchanging)
            steam_ui_show("SIGN IN TO GOG\nSIGNING IN WITH THE ADDRESS FROM YOUR PHONE..." PAGE_FOOTER "O: CANCEL", nullptr);
          else
            steam_ui_show(("SIGN IN TO GOG\n" +
                           (view.message.empty() ? std::string() : std::string(WARN_LINE) + Upper(view.message) + "\n") +
                           "1. SCAN THIS CODE WITH YOUR PHONE. IT OPENS A PAGE ON THIS CONSOLE: THE PHONE HAS TO BE ON "
                           "THE SAME NETWORK.\n"
                           "2. OPEN GOG SIGN-IN THERE AND SIGN IN TO GOG.\n"
                           "3. COPY THE ADDRESS OF THE PAGE GOG OPENS AFTERWARDS, PASTE IT ON THE CONSOLE'S PAGE AND "
                           "SEND IT.\n"
                           "THIS SCREEN MOVES ON BY ITSELF. THE CODE WORKS FOR 10 MINUTES." PAGE_FOOTER "O: CANCEL")
                              .c_str(),
                          url.c_str());
          if (!exchanging) note("PWGOG sign-in code shown");
          shown_url = key;
          shown_message = view.message;
        }
        button = steam_ui_wait_for(STEAM_UI_CIRCLE, 1000);
        if (button == STEAM_UI_CIRCLE) {
          gog_account->CancelSignIn();
          page.Close();
          shown_url.clear();
        }
        continue;
      }
      case og::AccountState::kSignedOut: {
        page.Close();
        shown_url.clear();
        bp::MessageView message;
        message.label = "GOG";
        message.title = "Sign in to GOG";
        message.text = (view.message.empty() ? std::string() : view.message + "\n\n") +
                       "Your GOG games join the library under GOG. You sign in to GOG on your phone, through a page "
                       "this console serves on your network: OrbisDesk never sees your password. The sign-in is kept "
                       "encrypted on this console.";
        message.warn = !view.message.empty();
        message.buttons = {"SIGN IN", "BACK"};
        message.focus = focus;
        message.hints = {{bp::kCross, "", focus == 0 ? "SIGN IN" : "BACK"}, {bp::kNoButton, bp::kLeftRight, "CHOOSE"},
                         {bp::kCircle, "", "BACK"}};
        Present([&](bp::Painter& p) { bp::DrawMessage(p, message); });
        button = steam_ui_wait_for(STEAM_UI_CROSS | STEAM_UI_CIRCLE | STEAM_UI_LEFT | STEAM_UI_RIGHT, 1000);
        if (button == STEAM_UI_LEFT || button == STEAM_UI_RIGHT) focus = 1 - focus;
        else if (button == STEAM_UI_CIRCLE || (button == STEAM_UI_CROSS && focus == 1)) return;
        else if (button == STEAM_UI_CROSS) {
          std::string why;
          if (!page.Open(&why)) {
            StorageMessage("GOG\n" + Upper(why));
            continue;
          }
          gog_account->BeginSignIn();
        }
        continue;
      }
      case og::AccountState::kSignedIn: {
        if (page.open()) {
          page.Close();
          shown_url.clear();
        }
        bp::MessageView message;
        message.label = "GOG";
        message.title = view.username.empty() ? "Signed in" : "Signed in as " + view.username;
        message.text = std::to_string(view.games.size()) + (view.games.size() == 1 ? " game" : " games") +
                       " under Library \xe2\x80\xba GOG." + (view.loading ? " Asking GOG for your games..." : "") +
                       (view.message.empty() ? "" : "\n\n" + view.message);
        message.warn = !view.message.empty();
        message.buttons = {"REFRESH", "SIGN OUT", "BACK"};
        if (focus > 2) focus = 0;
        message.focus = focus;
        message.hints = {{bp::kCross, "", message.buttons[static_cast<std::size_t>(focus)]},
                         {bp::kNoButton, bp::kLeftRight, "CHOOSE"}, {bp::kCircle, "", "BACK"}};
        Present([&](bp::Painter& p) { bp::DrawMessage(p, message); });
        button = steam_ui_wait_for(STEAM_UI_CROSS | STEAM_UI_CIRCLE | STEAM_UI_LEFT | STEAM_UI_RIGHT, 1000);
        if (button == STEAM_UI_LEFT) focus = (focus + 2) % 3;
        else if (button == STEAM_UI_RIGHT) focus = (focus + 1) % 3;
        else if (button == STEAM_UI_CIRCLE || (button == STEAM_UI_CROSS && focus == 2)) return;
        else if (button == STEAM_UI_CROSS && focus == 0) gog_account->Refresh();
        else if (button == STEAM_UI_CROSS && focus == 1 &&
                 Confirm("GOG", "Sign out of GOG?",
                         "The saved GOG sign-in and the list of your GOG games are deleted from this console.",
                         "SIGN OUT", "CANCEL", true, 1)) {
          gog_account->SignOut();
          focus = 0;
          Splash("GOG: SIGNING OUT");
          for (int i = 0; i < 100 && gog_account->View().state == og::AccountState::kSignedIn; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        (void)shell;
        continue;
      }
    }
  }
}

// ---- installs: native/gog/gog_install.h ----

// A game's folder on `storage`: its GOG folder, beside the drive's Steam folder
std::string GogRootOn(const orbisdesk::GameStorage& storage, std::uint64_t product_id) {
  return og::GogGameRoot(storage.external ? storage.mount : std::string(), product_id);
}

// The drive holding the game's install (`installed`: a finished one with its record; else one started and stopped).
// Empty when there is none on the drives present.
std::string GogFindRoot(Shell& shell, const Game& game, bool installed, orbisdesk::GameStorage* where) {
  if (!shell.drives_loaded) LoadDrives(shell);
  for (const auto& storage : shell.drives) {
    const std::string root = GogRootOn(storage, game.gog_id);
    const bool found = installed ? og::ReadInstallRecord(root).has_value()
                                 : orbisdesk::PathExists(root) && !og::ReadInstallRecord(root).has_value();
    if (!found) continue;
    if (where) *where = storage;
    return root;
  }
  return "";
}

void GogGameInfo(Shell& shell, const Game& game, GameInfo* info) {
  orbisdesk::GameStorage storage;
  const std::string root = GogFindRoot(shell, game, true, &storage);
  if (root.empty()) {
    info->paused = !DownloadingApp(game.app) && !GogFindRoot(shell, game, false, nullptr).empty();
    return;
  }
  info->installed = true;
  info->external = storage.external;
  info->library = storage.library;
  info->drive_short = DriveShort(storage);
  info->drive_name = DriveName(storage);
  const std::string windows = orbisdesk::StorageWindowsPath(root, "");
  info->letter = windows.size() >= 2 ? windows.substr(0, 2) : "";
  if (const auto record = og::ReadInstallRecord(root)) info->bytes = record->install_bytes;
}

// Chunks a GOG download fetches at once: Settings > Download connections, as Epic's (EpicDownloadWorkers).
int GogDownloadWorkers() {
  static const int kChoices[] = {2, 4, 6, 8, 12, 16};
  std::string text;
  int error = 0;
  if (!ReadAll(std::string(DATA_DIR) + "/download-workers.txt", &text, &error)) return og::InstallHooks{}.parallel;
  const int value = std::atoi(text.c_str());
  for (const int choice : kChoices)
    if (choice == value) return value;
  return og::InstallHooks{}.parallel;
}

// Installs (or resumes) the game into `root` in the background, under Downloads; one download at a time (the caller
// checked none runs).
void StartGogInstall(Shell& shell, const Game& game, const orbisdesk::GameStorage& storage, const std::string& root) {
  download = std::make_unique<Download>();
  Download* d = download.get();
  d->gog = true;
  d->app = game.app;
  d->name = game.name;
  d->root = root;
  d->storage = storage;
  d->drive = DriveShort(storage);
  og::InstallJob job;
  job.product_id = game.gog_id;
  job.title = game.name;
  job.root = root;
  // Settings > Steam language picks the language for GOG too: GOG's nearest to it (gog/languages.h), else English
  job.language = SteamLanguage();
  job.windows_root = orbisdesk::StorageWindowsPath(root, "");
  while (!job.windows_root.empty() && job.windows_root.back() == '\\') job.windows_root.pop_back();
  const std::string ca = shell.context.ca;
  d->work = [d, job, ca] {
    og::InstallHooks hooks;
    hooks.make_transport = [ca] { return playden::gog::ClientTransport(ca); };
    hooks.free_bytes = [](const std::string& path) -> std::uint64_t {
      const auto free = orbisdesk::MeasureFreeSpace(path);
      return free.ok ? free.bytes : std::numeric_limits<std::uint64_t>::max();  // unmeasured: no check, as Steam's
    };
    hooks.log = [](const std::string& line) { note("%s", line.c_str()); };
    hooks.parallel = GogDownloadWorkers();
    d->progress.phase = 0;
    const auto outcome = og::RunInstall(*gog_account, job, hooks, d->cancel, [d](std::uint64_t done, std::uint64_t total) {
      d->progress.total_bytes = total;
      d->progress.done_bytes = done;
      d->progress.fetched_bytes = done;
      d->progress.phase = 1;
    });
    using E = og::InstallOutcome::Error;
    d->result.ok = outcome.error == E::kNone;
    d->result.canceled = outcome.error == E::kCanceled;
    d->result.failure = og::InstallErrorText(outcome.error);
    // the scripts' registry values: applied through steam-open on the game's first start
    if (d->result.ok && outcome.record.registry_values)
      note("PWGOG install registry_seed armed=%d", orbisdesk::SetRegistrySeedState(job.root, "pending"));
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
  note("PWGOG install queued threaded=%d external=%d", d->threaded, storage.external);
  if (!d->threaded) {
    d->result.failure = "the download thread could not be started";
    d->done = true;
  }
}

// One download at a time: says so when another runs. True when the game's download can start.
bool GogCanDownload(const Game& game) {
  if (!gog_account) return false;
  if (!DownloadRunning()) return true;
  StorageMessage("DOWNLOADS\n" + game.name + "\n" + Upper(download->name) +
                 " IS DOWNLOADING NOW. ADD THIS GAME TO THE QUEUE, OR INSTALL IT ONCE THAT ONE HAS FINISHED.");
  return false;
}

bool GogDetailsFor(Shell& shell, const Game& game, bool again, og::GameDetails* out);  // below, with the page

// The drive picker shows each drive's GOG folder, not its Steam one
const StoreFolder kGogFolder{og::kExternalGogGames, [](const orbisdesk::GameStorage& storage) {
                               return og::GogGamesDir(storage.external ? storage.mount : std::string());
                             }};

// The download queue, as an Epic game joins it (EpicQueue): every question asked now, its turn starts it without
// asking anything (GogRunQueued).
void GogQueue(Shell& shell, const Game& game) {
  if (!gog_account) return;
  if (IsInstallQueued(game.app) || DownloadingApp(game.app)) {
    StorageMessage("DOWNLOAD QUEUE\n" + game.name + " IS ALREADY DOWNLOADING OR QUEUED.");
    return;
  }
  orbisdesk::GameStorage storage;
  std::string root = GogFindRoot(shell, game, false, &storage);
  const bool stopped = !root.empty();
  if (!stopped) {
    bool make_default = false;
    if (!DefaultInstallStorage(&storage) &&
        !ChooseStorage("ADD TO QUEUE\n" + game.name, "", &storage, 0, true, &make_default, &kGogFolder))
      return;
    if (make_default) SaveDefaultStorageId(storage.id);
    root = GogRootOn(storage, game.gog_id);
  }
  og::GameDetails details;
  const bool sized = GogDetailsFor(shell, game, false, &details) && details.status == og::GameDetails::Status::kOk;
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
  note("PWGOG queue added stopped=%d external=%d sized=%d anyway=%d", stopped, storage.external, sized, anyway);
  if (!DownloadRunning()) queued_install_auto_start = true;
  StorageMessage("DOWNLOAD QUEUE\n" + game.name + " ADDED. IT STARTS AFTER THE GAMES BEFORE IT.");
}

// A queued GOG game's turn (RunQueuedInstall): its stopped download's folder, or the drive it was queued with; nothing
// is asked. False when it can't start (signed out, the drive gone, installed meanwhile): the queue skips it.
bool GogRunQueued(Shell& shell, const Game& game, const std::string& storage_id) {
  if (!gog_account || DownloadRunning()) return false;
  if (!GogFindRoot(shell, game, true, nullptr).empty()) {
    note("PWGOG queue skipped reason=installed");
    return false;
  }
  orbisdesk::GameStorage storage;
  std::string root = GogFindRoot(shell, game, false, &storage);
  if (root.empty()) {
    auto drives = orbisdesk::GameStorages();
    const auto selected = std::find_if(drives.begin(), drives.end(),
                                       [&](const orbisdesk::GameStorage& drive) { return drive.id == storage_id; });
    std::string storage_error;
    if (selected == drives.end() || !orbisdesk::PrepareGameStorage(&*selected, &storage_error)) {
      note("PWGOG queue skipped reason=storage-unavailable");
      return false;
    }
    storage = *selected;
    root = GogRootOn(storage, game.gog_id);
  }
  note("PWGOG queue start external=%d", storage.external);
  StartGogInstall(shell, game, storage, root);
  return DownloadingApp(game.app);
}

// The queue's front is a GOG game the library doesn't hold yet because GOG's list is still being read at start: the
// queue waits for it rather than dropping it.
bool GogQueueWaiting(std::uint32_t app) {
  if (!gog_account || !IsGogAppId(app)) return false;
  const auto view = gog_account->View();
  return view.state == og::AccountState::kStarting || (view.state == og::AccountState::kSignedIn && gog_games.empty());
}

// Install: the default drive when one is set and present, else the picker (the same choice as Steam's games).
void GogInstall(Shell& shell, const Game& game) {
  if (!GogCanDownload(game)) return;
  orbisdesk::GameStorage storage;
  const bool preset = DefaultInstallStorage(&storage);
  bool make_default = false;
  if (!preset && !ChooseStorage("INSTALL\n" + game.name, "", &storage, 0, true, &make_default, &kGogFolder)) return;
  if (make_default) SaveDefaultStorageId(storage.id);
  note("PWGOG install chosen default_used=%d external=%d", preset, storage.external);
  StartGogInstall(shell, game, storage, GogRootOn(storage, game.gog_id));
}

// Goes on with a stopped install, on the drive it was started on.
void GogResume(Shell& shell, const Game& game) {
  if (!GogCanDownload(game)) return;
  orbisdesk::GameStorage storage;
  const std::string root = GogFindRoot(shell, game, false, &storage);
  if (root.empty()) return GogInstall(shell, game);
  StartGogInstall(shell, game, storage, root);
}

// Deletes the game's folder (or a stopped install's), after asking.
void GogDelete(Shell& shell, const Game& game, const std::string& root, bool installed) {
  if (!Confirm("GOG", installed ? "Uninstall " + game.name + "?" : "Delete the download of " + game.name + "?",
               installed ? "The game's files are deleted from this drive. It stays in your GOG library, so you can "
                           "install it again."
                         : "What was downloaded so far is deleted. Installing the game later starts from the beginning.",
               installed ? "UNINSTALL" : "DELETE", "KEEP IT", true, 1))
    return;
  if (installed) {  // its shortcuts and PS4 tile go with it, as a Steam game's do
    const auto links = orbisdesk::RemoveStoreShortcuts(game.app, game.name, "GOG");
    note("PWGOG uninstall shortcuts desktop=%s start=%s", links.desktop.c_str(), links.start.c_str());
    if (HomeTileMade(game.app)) HomeTileRemove(game, false);
  }
  Splash(installed ? "GOG: UNINSTALLING" : "GOG: DELETING THE DOWNLOAD");
  const auto removed = orbisdesk::RemoveGameFolder(root, note, nullptr);
  note("PWGOG uninstall installed=%d ok=%d files=%llu failures=%llu", installed, removed.ok,
       static_cast<unsigned long long>(removed.files), static_cast<unsigned long long>(removed.failures));
  if (!removed.ok)
    StorageMessage("GOG\n" + game.name + "\nSOME FILES COULD NOT BE DELETED. TRY AGAIN, OR CHECK THE DRIVE.");
  RefreshGame(shell, game);
}

// The program Play starts. The one chosen with EXECUTABLE comes first (orbisdesk::LaunchOverride, kept in the game's
// folder); when that program is gone, or none was chosen, the primary play task's. Paths are game-relative with '/'
// separators; `folder` is "" for the game's folder itself. GOG writes a play task's path in any case: the file is found
// ignoring case.
struct GogProgram {
  std::string exe, folder, arguments;
  bool chosen = false, chosen_missing = false;
};
std::string GogRelative(std::string path) {
  std::replace(path.begin(), path.end(), '\\', '/');
  while (!path.empty() && path.front() == '/') path.erase(0, 1);
  while (path.rfind("./", 0) == 0) path.erase(0, 2);
  if (path == "." || path.find("..") != std::string::npos) path.clear();
  return path;
}
std::string GogFolderOf(const std::string& exe) {
  const auto slash = exe.rfind('/');
  return slash == std::string::npos ? "" : exe.substr(0, slash);
}
// `relative` as the drive spells it, each part matched ignoring case; empty when a part is missing.
std::string GogOnDisk(const std::string& root, const std::string& relative) {
  if (relative.empty()) return "";
  std::string spelled;
  std::size_t at = 0;
  while (at <= relative.size()) {
    const auto slash = relative.find('/', at);
    const std::string part = relative.substr(at, slash == std::string::npos ? std::string::npos : slash - at);
    const std::string folder = root + (spelled.empty() ? "" : "/" + spelled);
    std::string found;
    if (orbisdesk::PathExists(folder + "/" + part)) {
      found = part;
    } else if (DIR* dir = opendir(folder.c_str())) {
      while (const dirent* entry = readdir(dir))
        if (strcasecmp(entry->d_name, part.c_str()) == 0) {
          found = entry->d_name;
          break;
        }
      closedir(dir);
    }
    if (found.empty()) return "";
    spelled += (spelled.empty() ? "" : "/") + found;
    if (slash == std::string::npos) break;
    at = slash + 1;
  }
  return spelled;
}
GogProgram GogLaunchProgram(const std::string& root, const og::InstallRecord& record) {
  GogProgram out;
  const auto chosen = orbisdesk::ReadLaunchOverride(root);
  if (chosen.set) {
    const std::string exe = GogRelative(chosen.program);
    if (!exe.empty() && orbisdesk::PathExists(root + "/" + exe)) {
      out.exe = exe;
      out.folder = chosen.folder.empty() ? GogFolderOf(exe) : GogRelative(chosen.folder);
      out.arguments = chosen.arguments;
      out.chosen = true;
      return out;
    }
    out.chosen_missing = true;
  }
  const std::string task = GogRelative(record.launch_exe);
  out.exe = GogOnDisk(root, task);
  if (out.exe.empty()) out.exe = task;
  const std::string folder = GogRelative(record.launch_working_dir);
  out.folder = folder.empty() ? "" : GogOnDisk(root, folder);
  if (!folder.empty() && out.folder.empty()) out.folder = folder;
  out.arguments = record.launch_arguments;
  return out;
}

// The GOG game PLAY runs now (0: none)
std::atomic<std::uint32_t> gog_playing_app{0};

// Starts the installed game's program and waits until it ends, as Play does for a Steam game. A game whose install
// scripts set registry values starts through steam-open the first time, which writes them into the prefix first
// (docs/STEAM_REGISTRY_SEEDS.md), as an imported game's seed is applied. So does a game with redistributables the
// prefix lacks (og::PlanRedists): steam-open runs them before the game, once, and writes what came of each beside it.
bool GogPlay(Shell& shell, const Game& game) {
  orbisdesk::GameStorage storage;
  const std::string root = GogFindRoot(shell, game, true, &storage);
  auto record = root.empty() ? std::nullopt : og::ReadInstallRecord(root);
  if (!record) {
    StorageMessage("PLAY\n" + game.name + "\nTHE GAME IS NOT ON A DRIVE THAT IS CONNECTED NOW.");
    return false;
  }
  if (og::PendingUpdate(root) == og::UpdateStep::kApplying) {  // its files are half the old build's, half the new's
    StorageMessage("PLAY\n" + game.name + "\nAN UPDATE IS BEING PUT IN PLACE. FINISH UPDATE ON THE GAME'S PAGE FIRST.");
    return false;
  }
  record = og::WithInfoLaunch(root, *record);  // 07.08: an install from before the launcher rule plays its game
  const GogProgram program = GogLaunchProgram(root, *record);
  if (program.exe.empty() || !orbisdesk::PathExists(root + "/" + program.exe)) {
    note("PWGOG play no_program record_exe=%d chosen_missing=%d", !record->launch_exe.empty(), program.chosen_missing);
    StorageMessage("PLAY\n" + game.name +
                   (record->launch_exe.empty()
                        ? "\nGOG NAMES NO PROGRAM FOR THIS GAME. CHOOSE ONE WITH EXECUTABLE ON ITS PAGE."
                        : "\nTHE GAME'S PROGRAM IS MISSING. UNINSTALL IT AND INSTALL IT AGAIN."));
    return false;
  }
  orbisdesk::LaunchEntry entry;
  entry.ok = true;
  entry.image = orbisdesk::StorageWindowsPath(root, program.exe);
  entry.directory = orbisdesk::StorageWindowsPath(root, program.folder);
  entry.arguments = program.arguments;
  entry.chosen = program.chosen;
  // the redistributables still to run in this prefix; a plan that can't be written leaves them for the next Play
  const auto steps = og::PlanRedists(*record);
  const std::string prefix_id = orbisdesk::RegistrySeedPrefixId();
  auto pending = og::PendingRedists(steps, og::ReadRedistDone(root), prefix_id);
  // each package's decision only when one is still to run: a game started often logs one line, not one per package
  if (pending.empty()) note("PWGOG play redist steps=%zu pending=0", steps.size());
  else
    for (const auto& step : steps)
      note("PWGOG play redist id=%s action=%s", step.id.c_str(), step.run ? "run" : ("skip reason=" + step.reason).c_str());
  const std::string windows_root = orbisdesk::StorageWindowsPath(root, "");
  if (!pending.empty() &&
      (windows_root.empty() || !og::WriteRedistPlan(root, og::RedistPlanText(pending, windows_root)))) {
    note("PWGOG play redist plan=failed errno=%d", errno);
    pending.clear();
  }
  // a game an older OrbisDesk installed gets the seed this one writes (Galaxy's key, HKLM/HKCU script values)
  if (og::RefreshRegistrySeed(root, windows_root, &*record))
    note("PWGOG play registry_seed refreshed values=%zu armed=%d", record->registry_values,
         orbisdesk::SetRegistrySeedState(root, "pending"));
  // an applied seed goes to steam-open too, which writes back any of its values the registry lost since
  // (RegistrySeedToApply)
  const bool armed = RegistrySeedArmed(root);
  const bool seed = RegistrySeedToApply(root);
  if (seed || !pending.empty()) {
    // the launch plan steam-open --play reads (PrepareNonSteamRegistrySeed's): the seed, the redistributables, then
    // the game
    const std::string plan_base = std::string(kLaunchPlanDir) + "/" + std::to_string(game.app);
    const std::string command = "\"" + entry.image + "\"" + (entry.arguments.empty() ? "" : " " + entry.arguments);
    std::string plan = "state=ok\nimage=" + entry.image + "\ncommand=" + command + "\ndirectory=" + entry.directory +
                       "\nini=0\nchosen=" + (entry.chosen ? "1" : "0") + "\n";
    bool written = true;
    if (seed) {
      const std::string seed_path = orbisdesk::UnixToWindows(orbisdesk::RegistrySeedPath(root));
      const std::string seed_state = orbisdesk::UnixToWindows(orbisdesk::RegistrySeedStatePath(root));
      written = !seed_path.empty() && !seed_state.empty();
      plan += "registry_seed=" + seed_path + "\nregistry_state=" + seed_state + "\n";
    }
    if (!pending.empty()) {
      const std::string redist_plan = orbisdesk::UnixToWindows(root + "/" + og::kRedistPlanName);
      const std::string redist_done = orbisdesk::UnixToWindows(root + "/" + og::kRedistDoneName);
      written = written && !redist_plan.empty() && !redist_done.empty();
      plan += "redist_plan=" + redist_plan + "\nredist_done=" + redist_done + "\n";
    }
    if (!written || (mkdir(kLaunchPlanDir, 0777) && errno != EEXIST) || !WriteText(plan_base + ".plan", plan, 0644)) {
      if (seed) {
        StorageMessage("PLAY\n" + game.name + "\nTHE GAME'S REGISTRY VALUES COULD NOT BE PREPARED.");
        return false;
      }
      // only redistributables: the game starts without them, and the next Play tries again
      note("PWGOG play redist launch_plan=failed errno=%d", errno);
      pending.clear();
    } else {
      entry.image = "C:\\orbis\\steam-open.exe";
      entry.arguments = "--play " + std::to_string(game.app);
      entry.directory = "C:\\orbis";
      note("PWGOG play registry_seed=%d armed=%d values=%zu redist_run=%zu", seed, armed,
           seed ? record->registry_values : 0, pending.size());
    }
  }
  note("PWGOG play start generation=%d chosen=%d", record->generation, program.chosen);
  gog_playing_app = game.app;
  const auto outcome = LaunchAndWait(shell, game, entry);
  gog_playing_app = 0;
  note("PWGOG play end started=%d ended=%d seconds=%lld state=%d value=%u", outcome.started, outcome.ended,
       static_cast<long long>(outcome.seconds), outcome.state, outcome.value);
  // what steam-open wrote for each redistributable it ran (Z:\orbisdesk\steam\gog-redist.txt has its own lines)
  if (!pending.empty()) {
    const auto done = og::ReadRedistDone(root);
    for (const auto& step : pending) {
      const og::RedistResult* result = nullptr;
      if (done)
        if (const auto found = done->results.find(step.id); found != done->results.end()) result = &found->second;
      if (result)
        note("PWGOG play redist id=%s result=%s code=%u", step.id.c_str(), result->result.c_str(), result->code);
      else
        note("PWGOG play redist id=%s result=none", step.id.c_str());
    }
  }
  return outcome.ended;
}

// ---- updates: native/gog/gog_install.h's RunUpdate ----

// Updates the installed game at `root` to GOG's live build, as a download: only the files that changed are downloaded
// beside the game, then put in place once it isn't running (PLAY marks the game it runs). Started again it carries on:
// a stopped staging keeps what it got, and files left half put in place are finished first, without the network.
void StartGogUpdate(Shell& shell, const Game& game, const orbisdesk::GameStorage& storage, const std::string& root) {
  if (!gog_account) return;
  if (DownloadRunning()) {  // not GogCanDownload: its text is about installing, and an update can't be queued
    StorageMessage("DOWNLOADS\n" + game.name + "\n" +Upper(download->name) +
                   " IS DOWNLOADING NOW. UPDATE THIS GAME ONCE IT HAS FINISHED.");
    return;
  }
  download = std::make_unique<Download>();
  Download* d = download.get();
  d->gog = true;
  d->gog_update = true;
  d->app = game.app;
  d->name = game.name;
  d->root = root;
  d->storage = storage;
  d->drive = DriveShort(storage);
  std::string windows_root = orbisdesk::StorageWindowsPath(root, "");
  while (!windows_root.empty() && windows_root.back() == '\\') windows_root.pop_back();
  const std::string ca = shell.context.ca, title = game.name;
  const std::uint32_t app = game.app;
  d->work = [d, root, windows_root, title, ca, app] {
    og::InstallHooks hooks;
    hooks.make_transport = [ca] { return playden::gog::ClientTransport(ca); };
    hooks.free_bytes = [](const std::string& path) -> std::uint64_t {
      const auto free = orbisdesk::MeasureFreeSpace(path);
      return free.ok ? free.bytes : std::numeric_limits<std::uint64_t>::max();
    };
    hooks.log = [](const std::string& line) { note("%s", line.c_str()); };
    hooks.parallel = GogDownloadWorkers();
    d->progress.phase = 0;
    const auto outcome = og::RunUpdate(
        *gog_account, root, windows_root, hooks, d->cancel,
        [d](std::uint64_t done, std::uint64_t total) {
          d->progress.total_bytes = total;
          d->progress.done_bytes = done;
          d->progress.fetched_bytes = done;
          d->progress.phase = 1;
        },
        [app] { return gog_playing_app.load() != app; });
    using E = og::InstallOutcome::Error;
    d->result.ok = outcome.error == E::kNone;
    d->result.canceled = outcome.error == E::kCanceled && !outcome.waiting_for_game;
    d->result.failure = outcome.waiting_for_game ? "the game is running" : og::InstallErrorText(outcome.error);
    // the scripts ran again on the new files: their registry values are applied again on the next start
    if (d->result.ok && outcome.record.registry_values)
      note("PWGOG update registry_seed armed=%d", orbisdesk::SetRegistrySeedState(root, "pending"));
    if (d->result.ok)
      d->page = "UPDATED\n" + Upper(title) + "\nTHE GAME IS NOW AT BUILD " + outcome.record.build_id + " (" +
                std::to_string(outcome.staged_files) + " FILES DOWNLOADED, " + std::to_string(outcome.deleted) +
                " REMOVED).";
    else if (outcome.waiting_for_game)
      d->page = "UPDATE READY\n" + Upper(title) +
                "\nTHE GAME WAS RUNNING. FINISH UPDATE ON ITS PAGE PUTS THE NEW FILES IN PLACE, WITHOUT DOWNLOADING AGAIN.";
    else if (!d->result.canceled)
      d->page = "NOT UPDATED\n" + Upper(title) + "\n" + Upper(d->result.failure) +
                " THE GAME STAYS AS IT WAS; UPDATE GOES ON FROM WHAT WAS DOWNLOADED.";
    d->done = true;
    steam_ui_poke();
  };
  pthread_attr_t attributes;
  pthread_attr_init(&attributes);
  pthread_attr_setstacksize(&attributes, 2 << 20);  // as StartGogInstall's
  d->threaded = pthread_create(&d->runner, &attributes, DownloadThread, d) == 0;
  pthread_attr_destroy(&attributes);
  note("PWGOG update queued threaded=%d step=%s", d->threaded, og::UpdateStepName(og::PendingUpdate(root)));
  if (!d->threaded) {
    d->result.failure = "the download thread could not be started";
    d->done = true;
  }
}

// ---- a GOG game's details for its page ----
// What an install downloads and takes and the build, asked of GOG on a thread the first time a page opens
// (og::FetchGameDetails: the install planned into a scratch folder) and kept for the title's life. An answer that
// failed is asked again the next time the page opens. One worker, one game at a time, the page opened last first, as
// Epic's (a plan reads every depot manifest).
struct GogDetailsStore {
  std::mutex mutex;
  std::map<std::uint64_t, og::GameDetails> answers;  // by product ID
  std::set<std::uint64_t> asking;                    // waiting or being asked
  std::vector<std::uint64_t> waiting;                // the newest last: the worker takes it first
  bool worker = false;
};
constexpr std::size_t kGogDetailsWaiting = 3;
GogDetailsStore* gog_details = new GogDetailsStore;  // never freed: an asking thread may outlive every page

// Starts asking for `game` when it has no answer yet (or, `again`, a failed one); false while there is none to show.
bool GogDetailsFor(Shell& shell, const Game& game, bool again, og::GameDetails* out) {
  std::lock_guard<std::mutex> lock(gog_details->mutex);
  const auto found = gog_details->answers.find(game.gog_id);
  const bool have = found != gog_details->answers.end();
  const bool settled = have && (found->second.status == og::GameDetails::Status::kOk ||
                                found->second.status == og::GameDetails::Status::kNotInstallable);
  if (have) *out = found->second;
  if (settled || (have && !again) || !gog_account || gog_details->asking.count(game.gog_id)) return have;
  gog_details->asking.insert(game.gog_id);
  gog_details->waiting.push_back(game.gog_id);
  if (gog_details->waiting.size() > kGogDetailsWaiting) {  // paged past: asked again when its page opens
    gog_details->asking.erase(gog_details->waiting.front());
    gog_details->waiting.erase(gog_details->waiting.begin());
  }
  if (gog_details->worker) return have;
  gog_details->worker = true;
  const std::string ca = shell.context.ca, language = SteamLanguage();
  og::Account* account = gog_account;
  std::thread([account, ca, language] {
    static const std::atomic<bool> no_cancel{false};
    for (;;) {
      std::uint64_t id = 0;
      {
        std::lock_guard<std::mutex> next(gog_details->mutex);
        if (gog_details->waiting.empty()) {
          gog_details->worker = false;
          return;
        }
        id = gog_details->waiting.back();
        gog_details->waiting.pop_back();
      }
      og::GameDetails answer;
      try {
        answer = og::FetchGameDetails(*account, id, language, std::string(GOG_DIR) + "/measure",
                                      [ca] { return playden::gog::ClientTransport(ca); }, no_cancel,
                                      [](const std::string& line) { note("%s", line.c_str()); });
      } catch (const std::bad_alloc&) {  // the page says GOG did not answer; the title goes on
        answer = og::GameDetails{};
        answer.status = og::GameDetails::Status::kFailed;
        answer.why = "not enough memory";
        note("PWGOG details result=out_of_memory");
      }
      {
        std::lock_guard<std::mutex> done(gog_details->mutex);
        gog_details->answers[id] = std::move(answer);
        gog_details->asking.erase(id);
      }
      steam_ui_poke();
    }
  }).detach();
  return have;
}

bool GogDetailsAsking(const Game& game) {
  std::lock_guard<std::mutex> lock(gog_details->mutex);
  return gog_details->asking.count(game.gog_id) != 0;
}

std::string GogDeveloper(const Game& game) {
  for (const auto& known : gog_games)
    if (known.product_id == game.gog_id) return known.developer;
  return "";
}

// An installed game's Desktop and Start shortcuts (2026-12-17): steam-open --store <app>
// (orbisdesk::WriteStoreShortcuts), which the title's client starts as PLAY does, with PLAY's program as their icon.
orbisdesk::ShortcutResult GogShortcuts(std::uint32_t app, const std::string& name, const std::string& root) {
  const auto record = root.empty() ? std::nullopt : og::ReadInstallRecord(root);
  std::string icon;
  if (record) {
    const GogProgram program = GogLaunchProgram(root, *record);
    if (!program.exe.empty()) icon = orbisdesk::StorageWindowsPath(root, program.exe);
  }
  return orbisdesk::WriteStoreShortcuts(app, name, "GOG", icon);
}

// Create shortcuts in Settings: skipped "not installed" when the game is on no connected drive
orbisdesk::ShortcutResult GogShortcutsFor(Shell& shell, const Game& game) {
  const std::string root = GogFindRoot(shell, game, true, nullptr);
  if (root.empty()) {
    orbisdesk::ShortcutResult none;
    none.prefix = true;
    none.skipped = "not installed";
    return none;
  }
  return GogShortcuts(game.app, game.name, root);
}

// The page as Steam's games have it (GameViewFor): the cover, a status line, the facts and a note, its buttons in
// `actions`.
bp::GameView GogGameView(Shell& shell, const Game& game, bool asking_again, std::vector<std::string>* actions) {
  bp::GameView view;
  view.frame = FrameFor(shell, bp::kLibrary);
  view.cover = CoverFor(shell, game);
  view.status_chip = "GOG";
  const auto& info = shell.info[game.app];
  actions->clear();
  auto add = [&](const std::string& label, bool disabled = false) {
    view.buttons.push_back(label);
    view.disabled.push_back(disabled);
    actions->push_back(label);
  };
  og::GameDetails details;
  const bool have = GogDetailsFor(shell, game, asking_again, &details);
  const bool asking = GogDetailsAsking(game);
  const bool sized = have && details.status == og::GameDetails::Status::kOk;
  const std::string checking = asking ? "Asking GOG\xe2\x80\xa6" : "GOG did not answer";
  if (DownloadingApp(game.app)) {
    view.state = bp::kDownloading;
    download->Sample();
    const int permille = download->Permille();
    view.progress = permille;
    view.status = download->cancel.load() ? "STOPPING..."
                  : (download->gog_update ? "UPDATING \xc2\xb7 " : "DOWNLOADING \xc2\xb7 ") + Percent(permille);
    add(download->gog_update ? "STOP UPDATE" : "STOP DOWNLOAD", download->cancel.load());
    if (download->gog_update) {
      view.facts = {{"UPDATE TO", sized ? "Build " + details.build_id : checking},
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
    const std::string root = GogFindRoot(shell, game, true, &storage);
    const auto record = root.empty() ? std::nullopt : og::ReadInstallRecord(root);
    view.state = bp::kInstalled;
    view.status = "INSTALLED ON " + Upper(info.drive_name.empty() ? "this console" : info.drive_name);
    view.cross_hint = true;
    const auto pending = root.empty() ? og::UpdateStep::kNone : og::PendingUpdate(root);
    const bool newer =
        record && sized && og::UpdateAvailable(*record, details.build_id, details.generation, details.product_ids);
    // one download at a time: an update waits for the running download, as Epic's does
    const bool other_download = DownloadRunning();
    if (pending == og::UpdateStep::kApplying) {
      view.status += "  \xc2\xb7  UPDATE HALF IN PLACE";
      add("FINISH UPDATE", other_download);
      add("PLAY", true);
    } else if (pending == og::UpdateStep::kReady) {
      view.status += "  \xc2\xb7  UPDATE READY";
      add("PLAY", !record);
      add("FINISH UPDATE", other_download);
      add("DISCARD UPDATE");
    } else if (pending == og::UpdateStep::kStaging) {
      view.status += "  \xc2\xb7  UPDATE STOPPED";
      add("PLAY", !record);
      add("GO ON UPDATING", other_download);
      add("DISCARD UPDATE");
    } else {
      if (newer) view.status += "  \xc2\xb7  UPDATE AVAILABLE";
      add("PLAY", !record);
      if (newer) add("UPDATE", other_download);
    }
    if (record && pending != og::UpdateStep::kApplying) add("EXECUTABLE");
    // as a Steam game's page (2026-12-17): its PS4 tile here, UNINSTALL under OPTIONS, Circle goes back
    if (HomeTilesAvailable()) {
      const bool tile = HomeTileMade(game.app);
      add(tile ? "REMOVE PS4 TILE" : "ADD TO PS4 HOME", !tile && !record);
    }
    view.chip = info.drive_name.empty() ? "" : Upper(info.drive_name);
    view.facts.push_back({"SIZE", Size(record && record->install_bytes ? record->install_bytes : info.bytes)});
    view.facts.push_back({"LOCATION", orbisdesk::StorageWindowsPath(root, "")});
    const GogProgram program = record ? GogLaunchProgram(root, og::WithInfoLaunch(root, *record)) : GogProgram{};
    if (record) {
      view.facts.push_back({"STARTS", program.exe.empty() ? std::string("GOG names no program")
                                                          : program.exe + (program.chosen ? "  \xc2\xb7  CHOSEN" : "")});
      view.facts.push_back({"VERSION", "Build " + record->build_id +
                                           (record->generation == 1 ? "  \xc2\xb7  older GOG build" : "") +
                                           (sized && details.build_id != record->build_id
                                                ? "  \xc2\xb7  GOG HAS " + details.build_id
                                                : std::string())});
      const std::size_t owned = sized && details.products ? details.products - 1 : 0;
      if (record->products.size() > 1 || owned)
        view.facts.push_back({"DLC", std::to_string(record->products.size() - 1) + " installed" +
                                         (sized && owned != record->products.size() - 1
                                              ? "  \xc2\xb7  " + std::to_string(owned) + " owned"
                                              : std::string())});
      if (record->registry_values)
        view.facts.push_back({"REGISTRY", std::to_string(record->registry_values) + " values  \xc2\xb7  " +
                                              (RegistrySeedArmed(root) ? "set at the next start" : "set")});
      // GOG's redistributables: run once on the first start, or not needed in OrbisDesk's Wine (og::ChooseRedist)
      const std::string redist = og::RedistSummary(og::PlanRedists(*record), og::ReadRedistDone(root),
                                                   orbisdesk::RegistrySeedPrefixId());
      if (!redist.empty()) view.facts.push_back({"REDISTRIBUTABLES", redist});
      if (pending == og::UpdateStep::kApplying) {
        view.note = "An update was stopped while its files were going in place. Finish update completes it from what "
                    "was downloaded, without the network; the game can't be played until then.";
        view.note_warn = true;
      } else if (pending == og::UpdateStep::kReady) {
        view.note = "The update is downloaded. Finish update puts its files in place, without downloading again; "
                    "discard update deletes it. The game stays as it is meanwhile.";
      } else if (pending == og::UpdateStep::kStaging) {
        view.note = "An update was stopped. Go on updating downloads only what is still missing; discard update deletes "
                    "what it downloaded. The game stays as it is meanwhile.";
      } else if (newer) {
        view.note = std::string(details.build_id != record->build_id ? "GOG has a newer build"
                                                                     : "Your GOG DLC changed") +
                    ". Update downloads only the files that changed, beside the game, and puts them in place once the "
                    "game isn't running.";
      } else if (program.chosen_missing) {
        view.note = "The program chosen with EXECUTABLE is not in the game's folder any more, so Play starts GOG's, " +
                    Basename(program.exe) + ". EXECUTABLE chooses another one.";
        view.note_warn = true;
      } else if (program.exe.empty()) {
        view.note = "GOG names no program to start for this game. EXECUTABLE chooses one in the game's folder.";
        view.note_warn = true;
      } else {
        view.note = "Play starts " + Basename(program.exe) + (program.chosen ? " (chosen with EXECUTABLE)" : "") +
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
  const bool blocked = have && details.status == og::GameDetails::Status::kNotInstallable;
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
    view.facts = {{"GOG", details.why}};
    view.note = details.why;
    view.note_warn = true;
    return view;
  }
  view.facts = {{"DOWNLOAD SIZE", sized ? Size(details.download_bytes) : checking},
                {"INSTALL SIZE", sized ? Size(details.install_bytes) : checking},
                {"INSTALL TO", to}, {"LANGUAGE", LanguageName(SteamLanguage()) + "  \xc2\xb7  SETTINGS CHANGES IT"}};
  if (sized) {
    view.facts.push_back({"VERSION", "Build " + details.build_id + (details.generation == 1 ? "  \xc2\xb7  older GOG build" : "")});
    if (details.products > 1) view.facts.push_back({"DLC", std::to_string(details.products - 1) + " owned, installed with it"});
  }
  const std::string developer = GogDeveloper(game);
  if (!developer.empty()) view.facts.push_back({"DEVELOPER", developer});
  if (short_of_space) {
    view.note = "Not enough space on " + DriveShort(target) + ": the game takes " + Size(details.install_bytes) +
                ". Free some space, or choose another drive under Settings.";
    view.note_warn = true;
  } else if (have && details.status == og::GameDetails::Status::kSignedOut) {
    view.note = "Sign in under Settings \xe2\x80\xba GOG account to install this game.";
    view.note_warn = true;
  } else {
    view.note = "Install downloads the game's Windows version from GOG into its own GOG Games folder on the drive" +
                std::string(sized && details.products > 1 ? ", with the DLC you own (counted in the sizes)" : "") +
                ". You can keep using OrbisDesk while it downloads.";
  }
  return view;
}

// ---- an installed GOG game's executable ----
// EXECUTABLE on a GOG game's page chooses what Play starts, as it does for an Epic game (EpicExecutableScreen).
void GogExecutableScreen(Shell& shell, const Game& game, const std::string& root, const og::InstallRecord& record) {
  auto edited = orbisdesk::ReadLaunchOverride(root);
  const bool had = edited.set;
  auto windows = [&](const std::string& relative) {
    return relative.empty() || relative == "." ? orbisdesk::StorageWindowsPath(root, "") : orbisdesk::StorageWindowsPath(root, relative);
  };
  const std::string task = GogRelative(og::WithInfoLaunch(root, record).launch_exe);
  const std::string gogs = task.empty() ? "GOG'S" : "GOG'S: " + Basename(task);
  trace_note("PWGOG launch_exe open chosen=%d", had);
  int selected = 0;
  for (;;) {
    bp::DetailsView view;
    view.label = "EXECUTABLE";
    view.cover = CoverFor(shell, game);
    view.title = game.name;
    view.rows = {{"Program", edited.set ? windows(edited.program) : gogs, false, !edited.set},
                 {"Start in", edited.set ? windows(edited.folder.empty() ? GogFolderOf(edited.program) : edited.folder) : "AS GOG SAYS", false, !edited.set},
                 {"Launch options", edited.set ? (edited.arguments.empty() ? "NONE" : edited.arguments) : "AS GOG SAYS", false, !edited.set}};
    view.buttons = {"SAVE", "USE GOG'S", "CANCEL"};
    view.selected = selected;
    view.note = "Play starts the program chosen here. It is kept in the game's folder: it stays after restarts. Only "
                "programs in the game's folder can be chosen.";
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
      note("PWGOG launch_exe set chosen=%d saved=%d", edited.set, saved);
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
      // GOG's own program brings its arguments
      edited.arguments = orbisdesk::LowerAscii(relative) == orbisdesk::LowerAscii(GogOnDisk(root, task))
                             ? record.launch_arguments
                             : std::string();
    } else if (button == STEAM_UI_CROSS && selected == 1) {
      if (!edited.set) {
        StorageMessage("EXECUTABLE\nCHOOSE THE PROGRAM FIRST. UNTIL THEN THE GAME STARTS AS GOG SAYS.");
        continue;
      }
      std::string folder = windows(edited.folder.empty() ? GogFolderOf(edited.program) : edited.folder);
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
        StorageMessage("EXECUTABLE\nCHOOSE THE PROGRAM FIRST. UNTIL THEN THE GAME STARTS AS GOG SAYS.");
        continue;
      }
      std::string options = edited.arguments;
      if (Keyboard("LAUNCH OPTIONS", view.cover, &options, 240)) edited.arguments = options;
    }
  }
}

// A GOG game's page: play it, install it, follow or stop its download, go on with a stopped one, update it, or
// uninstall it.
void GogGameScreen(Shell& shell, const Game& game) {
  int focus = 0;
  bool ask_again = true;  // a failed answer is asked again once, as the page opens
  std::vector<std::string> shown;  // the buttons last drawn: when they change, focus goes back to the first
  for (;;) {
    RefreshGame(shell, game);
    std::vector<std::string> actions;
    bp::GameView view = GogGameView(shell, game, ask_again, &actions);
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
    // drawn again every second while it downloads (its progress bar) or GOG is asked (an answer pokes it sooner)
    const bool moving = view.state == bp::kDownloading || GogDetailsAsking(game);
    const unsigned button = moving ? steam_ui_wait_for(keys, 1000) : steam_ui_wait(keys);
    if (button == STEAM_UI_CIRCLE) return;
    if (button == STEAM_UI_OPTIONS) {  // UNINSTALL, as on a Steam game's page
      if (view.state != bp::kInstalled) continue;
      const std::string root = GogFindRoot(shell, game, true, nullptr);
      if (!root.empty()) GogDelete(shell, game, root, true);
      continue;
    }
    if (!count) continue;
    if (button == STEAM_UI_LEFT) focus = (focus + count - 1) % count;
    else if (button == STEAM_UI_RIGHT) focus = (focus + 1) % count;
    else if (button == STEAM_UI_CROSS) {
      if (view.disabled[static_cast<std::size_t>(focus)]) continue;
      const std::string& action = actions[static_cast<std::size_t>(focus)];
      if (action == "PLAY") {
        GogPlay(shell, game);
      } else if (action == "INSTALL") {
        GogInstall(shell, game);
        if (DownloadingApp(game.app)) return;  // under Downloads now
      } else if (action == "ADD TO QUEUE") {
        GogQueue(shell, game);
      } else if (action == "REMOVE FROM QUEUE") {
        RemoveQueuedInstall(game.app);
      } else if (action == "GO ON") {
        GogResume(shell, game);
        if (DownloadingApp(game.app)) return;
      } else if (action == "UPDATE" || action == "GO ON UPDATING" || action == "FINISH UPDATE") {
        orbisdesk::GameStorage storage;
        const std::string root = GogFindRoot(shell, game, true, &storage);
        if (!root.empty()) StartGogUpdate(shell, game, storage, root);
        if (DownloadingApp(game.app)) return;  // under Downloads now
      } else if (action == "DISCARD UPDATE") {
        const std::string root = GogFindRoot(shell, game, true, nullptr);
        std::string failure;
        if (!root.empty() &&
            Confirm("GOG", "Discard the update of " + game.name + "?",
                    "What the update downloaded is deleted. The game stays at the build it has.", "DISCARD", "KEEP IT",
                    true, 1) &&
            !og::DiscardUpdate(root, &failure))
          StorageMessage("GOG\n" + game.name + "\n" + Upper(failure));
        note("PWGOG update discard ok=%d", failure.empty());
      } else if (action == "STOP DOWNLOAD" || action == "STOP UPDATE") {
        if (DownloadingApp(game.app)) download->cancel = true;
        return;
      } else if (action == "EXECUTABLE") {
        const std::string root = GogFindRoot(shell, game, true, nullptr);
        const auto record = root.empty() ? std::nullopt : og::ReadInstallRecord(root);
        if (record) GogExecutableScreen(shell, game, root, *record);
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
        const std::string root = GogFindRoot(shell, game, true, nullptr);
        if (!root.empty()) GogDelete(shell, game, root, true);
      } else if (action == "DELETE DOWNLOAD") {
        const std::string root = GogFindRoot(shell, game, false, nullptr);
        if (!root.empty()) GogDelete(shell, game, root, false);
      }
    }
  }
}

#else  // no GOG in this build

bool GogAvailable() { return false; }
bool GogListShown() { return false; }
std::string GogSettingValue() { return ""; }
void GogSettingText(bp::SettingsView*) {}
void StartGog(Shell&) {}
void MergeGog(Library*) {}
void TakeGog(Shell&) {}
void StopGogCovers() {}
void GogRefresh() {}
std::string GogSubtitle() { return ""; }
void GogAccountScreen(Shell&) {}
void GogGameScreen(Shell&, const Game&) {}
void GogGameInfo(Shell&, const Game&, GameInfo*) {}
void GogResume(Shell&, const Game&) {}
bool GogRunQueued(Shell&, const Game&, const std::string&) { return false; }
bool GogQueueWaiting(std::uint32_t) { return false; }
bool GogPlay(Shell&, const Game&) { return false; }
orbisdesk::ShortcutResult GogShortcuts(std::uint32_t, const std::string&, const std::string&) { return {}; }
orbisdesk::ShortcutResult GogShortcutsFor(Shell&, const Game&) {
  orbisdesk::ShortcutResult none;
  none.prefix = true;
  none.skipped = "not installed";
  return none;
}

#endif  // GOG_STORE
