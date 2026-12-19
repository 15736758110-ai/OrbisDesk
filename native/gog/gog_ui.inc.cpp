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
    case og::AccountState::kExchanging: return "正在登录...";
    case og::AccountState::kSignedIn: return view.username.empty() ? "已登录" : view.username;
  }
  return "";
}

void GogSettingText(bp::SettingsView* view) {
  view->lead = "你的 GOG 游戏库，与 Steam 游戏并列展示。";
  view->detail = "用手机扫码登录：在手机上登录 GOG，并把 GOG 显示的地址发回。GOG 游戏显示在库 » GOG 下，从其页面安装后即可在那里游玩。";
  view->saved = "登录信息加密保存在本机 /data/orbisdesk/gog。";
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
        Splash("GOG：正在检查已保存的登录");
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
          StorageMessage("GOG\n验证码已过期。请重新登录以获取新验证码。");
          continue;
        }
        const std::string url = page.Url();
        const bool exchanging = view.state == og::AccountState::kExchanging || url.empty();
        const std::string key = exchanging ? std::string("exchanging") : url;
        if (key != shown_url || view.message != shown_message) {
          // the address holds the one-time token: on the screen only, never in a log
          if (exchanging)
            steam_ui_show("登录 GOG\n正在用手机发来的地址登录..." PAGE_FOOTER "O: 取消", nullptr);
          else
            steam_ui_show(("SIGN IN TO GOG\n" +
                           (view.message.empty() ? std::string() : std::string(WARN_LINE) + Upper(view.message) + "\n") +
                           "1. 用手机扫描此二维码，它会在本机打开一个页面：手机需与本机处于同一网络。\n"
                           "2. 在手机上打开 GOG 登录并登录 GOG。\n"
                           "3. 复制 GOG 随后打开页面的地址，粘贴到本机页面并发送。\n"
                           "本界面会自动继续。验证码 10 分钟内有效。" PAGE_FOOTER "O: 取消")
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
        message.title = "登录 GOG";
        message.text = (view.message.empty() ? std::string() : view.message + "\n\n") +
                       "你的 GOG 游戏归入库中 GOG 一栏。在手机上通过本机在网络中提供的页面登录 GOG：OrbisDesk 不会看到你的密码。登录信息在本机加密保存。";
        message.warn = !view.message.empty();
        message.buttons = {"登录", "返回"};
        message.focus = focus;
        message.hints = {{bp::kCross, "", focus == 0 ? "登录" : "返回"}, {bp::kNoButton, bp::kLeftRight, "选择"},
                         {bp::kCircle, "", "返回"}};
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
        message.title = view.username.empty() ? "已登录" : "已登录：" + view.username;
        message.text = std::to_string(view.games.size()) + (view.games.size() == 1 ? " 个游戏" : " 个游戏") +
                       "，位于库 » GOG。" + (view.loading ? "正在向 GOG 拉取游戏..." : "") +
                       (view.message.empty() ? "" : "\n\n" + view.message);
        message.warn = !view.message.empty();
        message.buttons = {"刷新", "退出登录", "返回"};
        if (focus > 2) focus = 0;
        message.focus = focus;
        message.hints = {{bp::kCross, "", message.buttons[static_cast<std::size_t>(focus)]},
                         {bp::kNoButton, bp::kLeftRight, "选择"}, {bp::kCircle, "", "返回"}};
        Present([&](bp::Painter& p) { bp::DrawMessage(p, message); });
        button = steam_ui_wait_for(STEAM_UI_CROSS | STEAM_UI_CIRCLE | STEAM_UI_LEFT | STEAM_UI_RIGHT, 1000);
        if (button == STEAM_UI_LEFT) focus = (focus + 2) % 3;
        else if (button == STEAM_UI_RIGHT) focus = (focus + 1) % 3;
        else if (button == STEAM_UI_CIRCLE || (button == STEAM_UI_CROSS && focus == 2)) return;
        else if (button == STEAM_UI_CROSS && focus == 0) gog_account->Refresh();
        else if (button == STEAM_UI_CROSS && focus == 1 &&
                 Confirm("GOG", "退出 GOG 登录？",
                         "将从本机删除已保存的 GOG 登录及 GOG 游戏列表。",
                         "退出登录", "取消", true, 1)) {
          gog_account->SignOut();
          focus = 0;
          Splash("GOG：正在退出登录");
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
      d->page = "已安装\n" + Upper(job.title) + "\n游戏位于 " + d->drive + "（" + Size(outcome.record.install_bytes) +
                "）。\n可从其页面开始游玩。";
    else if (!d->result.canceled)
      d->page = "未安装\n" + Upper(job.title) + "\n" + Upper(d->result.failure);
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
    d->result.failure = "下载线程未能启动";
    d->done = true;
  }
}

// One download at a time: says so when another runs. True when the game's download can start.
bool GogCanDownload(const Game& game) {
  if (!gog_account) return false;
  if (!DownloadRunning()) return true;
  StorageMessage("下载\n" + game.name + "\n" + Upper(download->name) +
                 " 正在下载。可将此游戏加入队列，或等该下载完成后再安装。");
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
    StorageMessage("下载队列\n" + game.name + " 已在下载或排队中。");
    return;
  }
  orbisdesk::GameStorage storage;
  std::string root = GogFindRoot(shell, game, false, &storage);
  const bool stopped = !root.empty();
  if (!stopped) {
    bool make_default = false;
    if (!DefaultInstallStorage(&storage) &&
        !ChooseStorage("加入队列\n" + game.name, "", &storage, 0, true, &make_default, &kGogFolder))
      return;
    if (make_default) SaveDefaultStorageId(storage.id);
    root = GogRootOn(storage, game.gog_id);
  }
  og::GameDetails details;
  const bool sized = GogDetailsFor(shell, game, false, &details) && details.status == og::GameDetails::Status::kOk;
  const auto space = orbisdesk::MeasureFreeSpace(root);
  const bool short_of_space = space.ok && sized && space.bytes < details.install_bytes;
  const bool anyway = !space.ok || short_of_space;
  steam_ui_show(("加入下载队列\n" + game.name +
                 "\n下载大小： " + (sized ? Size(details.download_bytes) : std::string("尚未得知")) +
                 "\n安装大小： " + (sized ? Size(details.install_bytes) : std::string("尚未得知")) +
                 "\n所选磁盘可用空间： " + (space.ok ? Size(space.bytes) : std::string("无法测量")) +
                 (short_of_space ? "\n" WARN_LINE "此磁盘空间不足以安装此游戏。" : "") +
                 "\n文件夹： " + orbisdesk::StorageWindowsPath(root, "") +
                 (stopped ? "\n已停止的下载将在此续传，仅下载缺失部分。" : "") +
                 "\n将在 " + (DownloadRunning() ? Upper(download->name) : std::string("前面排队的游戏")) +
                 " 之后开始，不再询问。" +
                 (anyway ? PAGE_FOOTER "X: 仍要加入     O: 返回" : PAGE_FOOTER "X: 加入队列     O: 返回"))
                    .c_str(),
                nullptr);
  if (steam_ui_wait(STEAM_UI_CROSS | STEAM_UI_CIRCLE) != STEAM_UI_CROSS) return;
  if (!QueueInstall(game.app, {storage.id, "", anyway})) {
    StorageMessage("下载队列\n此游戏已在下载或排队，或队列已满。");
    return;
  }
  note("PWGOG queue added stopped=%d external=%d sized=%d anyway=%d", stopped, storage.external, sized, anyway);
  if (!DownloadRunning()) queued_install_auto_start = true;
  StorageMessage("下载队列\n" + game.name + " 已加入。将在前面排队的游戏之后开始。");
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
  if (!preset && !ChooseStorage("安装\n" + game.name, "", &storage, 0, true, &make_default, &kGogFolder)) return;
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
  if (!Confirm("GOG", installed ? "卸载 " + game.name + "？" : "删除 " + game.name + " 的下载？",
               installed ? "将从此磁盘删除游戏文件。它仍保留在你的 GOG 库中，可重新安装。"
                         : "已下载的内容将被删除。以后安装此游戏需从头开始。",
               installed ? "卸载" : "删除", "保留", true, 1))
    return;
  if (installed) {  // its shortcuts and PS4 tile go with it, as a Steam game's do
    const auto links = orbisdesk::RemoveStoreShortcuts(game.app, game.name, "GOG");
    note("PWGOG uninstall shortcuts desktop=%s start=%s", links.desktop.c_str(), links.start.c_str());
    if (HomeTileMade(game.app)) HomeTileRemove(game, false);
  }
  Splash(installed ? "GOG：正在卸载" : "GOG：正在删除下载");
  const auto removed = orbisdesk::RemoveGameFolder(root, note, nullptr);
  note("PWGOG uninstall installed=%d ok=%d files=%llu failures=%llu", installed, removed.ok,
       static_cast<unsigned long long>(removed.files), static_cast<unsigned long long>(removed.failures));
  if (!removed.ok)
    StorageMessage("GOG\n" + game.name + "\n部分文件未能删除。请重试或检查磁盘。");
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
    StorageMessage("开始\n" + game.name + "\n游戏所在磁盘当前未连接。");
    return false;
  }
  if (og::PendingUpdate(root) == og::UpdateStep::kApplying) {  // its files are half the old build's, half the new's
    StorageMessage("开始\n" + game.name + "\n更新正在装入中。请先在游戏页面完成更新。");
    return false;
  }
  const GogProgram program = GogLaunchProgram(root, *record);
  if (program.exe.empty() || !orbisdesk::PathExists(root + "/" + program.exe)) {
    note("PWGOG play no_program record_exe=%d chosen_missing=%d", !record->launch_exe.empty(), program.chosen_missing);
    StorageMessage("PLAY\n" + game.name +
                   (record->launch_exe.empty()
                        ? "\nGOG 未为此游戏指定程序。请在其页面用可执行文件选择一个。"
                        : "\n游戏程序缺失。请卸载后重新安装。"));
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
        StorageMessage("开始\n" + game.name + "\n无法准备此游戏的注册表项。");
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
    StorageMessage("下载\n" + game.name + "\n" +Upper(download->name) +
                   " 正在下载。请等该下载完成后再更新此游戏。");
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
      d->page = "已更新\n" + Upper(title) + "\n游戏当前为版本 " + outcome.record.build_id + "（下载 " +
                std::to_string(outcome.staged_files) + " 个文件，移除 " + std::to_string(outcome.deleted) + " 个）。";
    else if (outcome.waiting_for_game)
      d->page = "更新就绪\n" + Upper(title) +
                "\n游戏当时正在运行。在其页面完成更新即可装入新文件，无需再次下载。";
    else if (!d->result.canceled)
      d->page = "未更新\n" + Upper(title) + "\n" + Upper(d->result.failure) +
                " 游戏保持原状；更新将基于已下载内容继续。";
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
    d->result.failure = "下载线程未能启动";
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
  const std::string checking = asking ? "正在询问 GOG…" : "GOG 未响应";
  if (DownloadingApp(game.app)) {
    view.state = bp::kDownloading;
    download->Sample();
    const int permille = download->Permille();
    view.progress = permille;
    view.status = download->cancel.load() ? "正在停止..."
                  : (download->gog_update ? "更新中 · " : "下载中 · ") + Percent(permille);
    add(download->gog_update ? "停止更新" : "停止下载", download->cancel.load());
    if (download->gog_update) {
      view.facts = {{"更新到", sized ? "版本 " + details.build_id : checking},
                    {"位置", orbisdesk::StorageWindowsPath(download->root, "")}};
      view.note = "仅下载有变更的文件，与游戏并存；装入完成前可继续游玩。停止会保留已下载内容。";
      return view;
    }
    view.facts = {{"下载大小", sized ? Size(details.download_bytes) : checking},
                  {"安装大小", sized ? Size(details.install_bytes) : checking},
                  {"安装到", orbisdesk::StorageWindowsPath(download->root, "")}};
    view.note = "下载在后台继续，可同时使用 OrbisDesk 其他功能。可在下载页查看进度；停止会保留已下载内容。";
    return view;
  }
  if (info.installed) {
    orbisdesk::GameStorage storage;
    const std::string root = GogFindRoot(shell, game, true, &storage);
    const auto record = root.empty() ? std::nullopt : og::ReadInstallRecord(root);
    view.state = bp::kInstalled;
    view.status = "已安装到 " + Upper(info.drive_name.empty() ? "本机" : info.drive_name);
    view.cross_hint = true;
    const auto pending = root.empty() ? og::UpdateStep::kNone : og::PendingUpdate(root);
    const bool newer =
        record && sized && og::UpdateAvailable(*record, details.build_id, details.generation, details.product_ids);
    // one download at a time: an update waits for the running download, as Epic's does
    const bool other_download = DownloadRunning();
    if (pending == og::UpdateStep::kApplying) {
      view.status += "  ·  更新部分装入";
      add("完成更新", other_download);
      add("开始游戏", true);
    } else if (pending == og::UpdateStep::kReady) {
      view.status += "  ·  更新就绪";
      add("开始游戏", !record);
      add("完成更新", other_download);
      add("放弃更新");
    } else if (pending == og::UpdateStep::kStaging) {
      view.status += "  ·  更新已停止";
      add("开始游戏", !record);
      add("继续更新", other_download);
      add("放弃更新");
    } else {
      if (newer) view.status += "  ·  有可用更新";
      add("开始游戏", !record);
      if (newer) add("更新", other_download);
    }
    if (record && pending != og::UpdateStep::kApplying) add("可执行文件");
    // as a Steam game's page (2026-12-17): its PS4 tile here, UNINSTALL under OPTIONS, Circle goes back
    if (HomeTilesAvailable()) {
      const bool tile = HomeTileMade(game.app);
      add(tile ? "移除 PS4 磁贴" : "添加到 PS4 主屏幕", !tile && !record);
    }
    view.chip = info.drive_name.empty() ? "" : Upper(info.drive_name);
    view.facts.push_back({"大小", Size(record && record->install_bytes ? record->install_bytes : info.bytes)});
    view.facts.push_back({"位置", orbisdesk::StorageWindowsPath(root, "")});
    const GogProgram program = record ? GogLaunchProgram(root, *record) : GogProgram{};
    if (record) {
      view.facts.push_back({"启动程序", program.exe.empty() ? std::string("GOG 未指定程序")
                                                          : program.exe + (program.chosen ? "  ·  已选定" : "")});
      view.facts.push_back({"版本", "版本 " + record->build_id +
                                           (record->generation == 1 ? "  ·  旧版 GOG 构建" : "") +
                                           (sized && details.build_id != record->build_id
                                                ? "  ·  GOG 版本 " + details.build_id
                                                : std::string())});
      const std::size_t owned = sized && details.products ? details.products - 1 : 0;
      if (record->products.size() > 1 || owned)
        view.facts.push_back({"DLC", std::to_string(record->products.size() - 1) + " 已安装" +
                                         (sized && owned != record->products.size() - 1
                                              ? "  ·  " + std::to_string(owned) + " 拥有"
                                              : std::string())});
      if (record->registry_values)
        view.facts.push_back({"注册表", std::to_string(record->registry_values) + " 项  ·  " +
                                              (RegistrySeedArmed(root) ? "将在下次启动时写入" : "已写入")});
      // GOG's redistributables: run once on the first start, or not needed in OrbisDesk's Wine (og::ChooseRedist)
      const std::string redist = og::RedistSummary(og::PlanRedists(*record), og::ReadRedistDone(root),
                                                   orbisdesk::RegistrySeedPrefixId());
      if (!redist.empty()) view.facts.push_back({"运行库", redist});
      if (pending == og::UpdateStep::kApplying) {
        view.note = "更新在装入文件时被停止。完成更新会基于已下载内容离线补齐；在此之前无法游玩。";
        view.note_warn = true;
      } else if (pending == og::UpdateStep::kReady) {
        view.note = "更新已下载。完成更新会装入文件，无需再次下载；放弃更新会删除它。期间游戏保持原状。";
      } else if (pending == og::UpdateStep::kStaging) {
        view.note = "更新已停止。继续更新只下载仍缺失的部分；放弃更新会删除已下载内容。期间游戏保持原状。";
      } else if (newer) {
        view.note = std::string(details.build_id != record->build_id ? "GOG 有更新版本"
                                                                     : "你的 GOG DLC 有变更") +
                    "。更新仅下载有变更的文件，与游戏并存；游戏关闭后再装入。";
      } else if (program.chosen_missing) {
        view.note = "通过可执行文件选定的程序已不在游戏目录，开始游戏将启动 GOG 默认程序 " +
                    Basename(program.exe) + "。可用可执行文件重新选择。";
        view.note_warn = true;
      } else if (program.exe.empty()) {
        view.note = "GOG 未为此游戏指定启动程序。可用可执行文件在游戏目录内选择一个。";
        view.note_warn = true;
      } else {
        view.note = "开始游戏将启动 " + Basename(program.exe) + (program.chosen ? "（可执行文件选定）" : "") +
                    "。游戏将全屏显示；关闭后返回本页。";
      }
    } else {
      view.note = "无法读取游戏的安装记录，因此无法启动。请卸载后重新安装。";
      view.note_warn = true;
    }
    return view;
  }
  view.state = info.paused ? bp::kPaused : bp::kNotInstalled;
  view.cross_hint = true;
  const bool blocked = have && details.status == og::GameDetails::Status::kNotInstallable;
  const bool other_download = DownloadRunning();
  if (IsInstallQueued(game.app)) {
    view.status = "已排队 · 在当前下载完成后开始";
    add("移出队列");
  } else if (info.paused) {
    view.status = "已停止  ·  继续仅下载缺失部分";
    add("继续", other_download);
    if (other_download) add("加入队列");
    add("删除下载");
  } else {
    view.status = sized ? "未安装  ·  需要 " + Size(details.install_bytes)
                  : blocked ? "无法在此安装"
                            : "未安装";
    add("安装", blocked || other_download);
    if (other_download && !blocked) add("ADD TO QUEUE");
  }
  orbisdesk::GameStorage target;
  std::string to = "每次询问  ·  由设置更改";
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
  view.facts = {{"下载大小", sized ? Size(details.download_bytes) : checking},
                {"安装大小", sized ? Size(details.install_bytes) : checking},
                {"安装到", to}, {"语言", LanguageName(SteamLanguage()) + "  ·  由设置更改"}};
  if (sized) {
    view.facts.push_back({"版本", "版本 " + details.build_id + (details.generation == 1 ? "  ·  旧版 GOG 构建" : "")});
    if (details.products > 1) view.facts.push_back({"DLC", std::to_string(details.products - 1) + " 拥有，随主程序安装"});
  }
  const std::string developer = GogDeveloper(game);
  if (!developer.empty()) view.facts.push_back({"开发商", developer});
  if (short_of_space) {
    view.note = "磁盘 " + DriveShort(target) + " 空间不足：游戏需要 " + Size(details.install_bytes) +
                "。请释放空间，或在设置中选择其他磁盘。";
    view.note_warn = true;
  } else if (have && details.status == og::GameDetails::Status::kSignedOut) {
    view.note = "请在设置 » GOG 账号中登录后安装此游戏。";
    view.note_warn = true;
  } else {
    view.note = "安装将从 GOG 下载游戏的 Windows 版本，存入该磁盘独立的 GOG Games 文件夹" +
                std::string(sized && details.products > 1 ? "，含你拥有的 DLC（计入大小）" : "") +
                "。下载期间可继续使用 OrbisDesk。";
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
  const std::string task = GogRelative(record.launch_exe);
  const std::string gogs = task.empty() ? "GOG 默认" : "GOG 默认： " + Basename(task);
  trace_note("PWGOG launch_exe open chosen=%d", had);
  int selected = 0;
  for (;;) {
    bp::DetailsView view;
    view.label = "可执行文件";
    view.cover = CoverFor(shell, game);
    view.title = game.name;
    view.rows = {{"程序", edited.set ? windows(edited.program) : gogs, false, !edited.set},
                 {"起始目录", edited.set ? windows(edited.folder.empty() ? GogFolderOf(edited.program) : edited.folder) : "按 GOG 默认", false, !edited.set},
                 {"启动选项", edited.set ? (edited.arguments.empty() ? "无" : edited.arguments) : "按 GOG 默认", false, !edited.set}};
    view.buttons = {"保存", "用 GOG 默认", "取消"};
    view.selected = selected;
    view.note = "开始游戏将启动此处选定的程序。选择保存在游戏目录：重启与更新后保留。仅可选择游戏目录内的程序。";
    view.hints = {{bp::kNoButton, bp::kUpDown, "选择"}, {bp::kCross, "", selected < 3 ? "更改" : "选定"},
                  {bp::kNoButton, "OPTIONS", "保存"}, {bp::kCircle, "", "取消"}};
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
      if (!saved) StorageMessage("可执行文件\n" + game.name + "\n选择未能保存到游戏目录。");
      return;
    } else if (button == STEAM_UI_CROSS && selected == 5) {
      return;
    } else if (button == STEAM_UI_CROSS && selected == 0) {
      const std::string program = BrowseFor("选择程序", {".exe"},
                                            "先显示游戏目录。仅显示文件夹、.exe 文件与快捷方式；右侧名称为 exe 自带名称。",
                                            root);
      if (program.empty()) continue;
      const std::string unix_path = orbisdesk::WindowsToUnix(program);
      std::string relative;
      if (unix_path.empty() || !InGameFolder(root, unix_path, &relative) || relative.empty()) {
        StorageMessage("可执行文件\n请在游戏目录内选择程序（" + Upper(orbisdesk::StorageWindowsPath(root, "")) + "）。");
        continue;
      }
      if (!orbisdesk::ReadExeInfo(unix_path).pe) {
        StorageMessage("可执行文件\n此文件不是 Windows 程序。");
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
        StorageMessage("可执行文件\n请先选择程序。在此之前游戏将按 GOG 默认启动。");
        continue;
      }
      std::string folder = windows(edited.folder.empty() ? GogFolderOf(edited.program) : edited.folder);
      if (!Keyboard("起始目录", view.cover, &folder, 240)) continue;
      std::string relative;
      const std::string unix_path = orbisdesk::WindowsToUnix(folder);
      if (unix_path.empty() || !orbisdesk::PathExists(unix_path) || !InGameFolder(root, unix_path, &relative)) {
        StorageMessage("可执行文件\n目录必须是游戏目录或其子目录。");
        continue;
      }
      edited.folder = relative.empty() ? "." : relative;
    } else if (button == STEAM_UI_CROSS && selected == 2) {
      if (!edited.set) {
        StorageMessage("可执行文件\n请先选择程序。在此之前游戏将按 GOG 默认启动。");
        continue;
      }
      std::string options = edited.arguments;
      if (Keyboard("启动选项", view.cover, &options, 240)) edited.arguments = options;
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
    if (view.state == bp::kInstalled) view.hints.push_back({bp::kNoButton, "OPTIONS", "卸载"});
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
      if (action == "开始游戏") {
        GogPlay(shell, game);
      } else if (action == "安装") {
        GogInstall(shell, game);
        if (DownloadingApp(game.app)) return;  // under Downloads now
      } else if (action == "加入队列") {
        GogQueue(shell, game);
      } else if (action == "移出队列") {
        RemoveQueuedInstall(game.app);
      } else if (action == "继续") {
        GogResume(shell, game);
        if (DownloadingApp(game.app)) return;
      } else if (action == "更新" || action == "继续更新" || action == "完成更新") {
        orbisdesk::GameStorage storage;
        const std::string root = GogFindRoot(shell, game, true, &storage);
        if (!root.empty()) StartGogUpdate(shell, game, storage, root);
        if (DownloadingApp(game.app)) return;  // under Downloads now
      } else if (action == "放弃更新") {
        const std::string root = GogFindRoot(shell, game, true, nullptr);
        std::string failure;
        if (!root.empty() &&
            Confirm("GOG", "放弃 " + game.name + " 的更新？",
                    "已下载的更新内容将被删除。游戏保持当前版本。", "放弃", "保留",
                    true, 1) &&
            !og::DiscardUpdate(root, &failure))
          StorageMessage("GOG\n" + game.name + "\n" + Upper(failure));
        note("PWGOG update discard ok=%d", failure.empty());
      } else if (action == "停止下载" || action == "停止更新") {
        if (DownloadingApp(game.app)) download->cancel = true;
        return;
      } else if (action == "可执行文件") {
        const std::string root = GogFindRoot(shell, game, true, nullptr);
        const auto record = root.empty() ? std::nullopt : og::ReadInstallRecord(root);
        if (record) GogExecutableScreen(shell, game, root, *record);
      } else if (action == "添加到 PS4 主屏幕" || action == "移除 PS4 磁贴") {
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
      } else if (action == "卸载") {
        const std::string root = GogFindRoot(shell, game, true, nullptr);
        if (!root.empty()) GogDelete(shell, game, root, true);
      } else if (action == "删除下载") {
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
