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
  if (!epic_games.empty()) text = " \xc2\xb7 " + std::to_string(epic_games.size()) + " 个 Epic";
  if (view.state == oe::AccountState::kSignedIn && view.loading) text += " \xc2\xb7 正在询问 Epic...";
  return text;
}

// Settings' Epic Games account row: its value, and its explanation
std::string EpicSettingValue() {
  if (!epic_account) return "不可用";
  const auto view = epic_account->View();
  switch (view.state) {
    case oe::AccountState::kStarting: return "正在检查...";
    case oe::AccountState::kSignedOut: return "登录";
    case oe::AccountState::kAsking:
    case oe::AccountState::kCode: return "正在登录...";
    case oe::AccountState::kSignedIn: return view.display_name.empty() ? "已登录" : view.display_name;
  }
  return "";
}

void EpicSettingText(bp::SettingsView* view) {
  view->lead = "你的 Epic Games 游戏库，与 Steam 游戏并列展示。";
  view->detail = "通过验证码登录：用手机扫码，或在本机浏览器打开 epicgames.com/activate 并输入验证码。Epic 游戏显示在库 » Epic Games 下，从其页面安装后即可在那里游玩。";
  view->saved = "登录信息加密保存在本机 /data/orbisdesk/epic。";
}

std::string EpicCodePage(const oe::AccountView& view) {
  return "登录 Epic Games\n"
         "用手机扫描此二维码，或在浏览器打开 epicgames.com/activate 输入验证码：\n"
         "\x04" + view.user_code + "\n"
         "然后在 Epic 登录并批准本次登录。本界面会自动继续。" PAGE_FOOTER "O: 取消";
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
        Splash("Epic Games：正在检查已保存的登录");
        button = steam_ui_wait_for(STEAM_UI_CIRCLE, 500);
        if (button == STEAM_UI_CIRCLE) return;
        continue;
      case oe::AccountState::kAsking:
        steam_ui_show("登录 Epic Games\n正在向 Epic 请求验证码..." PAGE_FOOTER "O: 取消", nullptr);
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
          const std::string text = "Epic Games：还需一步\n" + Upper(view.message) +
                                   "\n验证码会打开 Epic 对应页面，请在那里用同一账号登录。" PAGE_FOOTER
                                   "X: 重新登录   O: 返回";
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
        page.label = "Epic Games";
        page.title = "登录 Epic Games";
        page.text = (view.message.empty() ? std::string() : view.message + "\n\n") +
                    "你的 Epic 游戏归入 Epic Games 库。通过手机或本机浏览器验证码登录：OrbisDesk 不会看到你的密码。登录信息在本机加密保存。";
        page.warn = !view.message.empty();
        page.buttons = {"登录", "返回"};
        page.focus = focus;
        page.hints = {{bp::kCross, "", focus == 0 ? "登录" : "返回"}, {bp::kNoButton, bp::kLeftRight, "左右选择"},
                      {bp::kCircle, "", "返回"}};
        Present([&](bp::Painter& p) { bp::DrawMessage(p, page); });
        button = steam_ui_wait_for(STEAM_UI_CROSS | STEAM_UI_CIRCLE | STEAM_UI_LEFT | STEAM_UI_RIGHT, 1000);
        if (button == STEAM_UI_LEFT || button == STEAM_UI_RIGHT) focus = 1 - focus;
        else if (button == STEAM_UI_CIRCLE || (button == STEAM_UI_CROSS && focus == 1)) return;
        else if (button == STEAM_UI_CROSS) epic_account->SignIn();
        continue;
      }
      case oe::AccountState::kSignedIn: {
        bp::MessageView page;
        page.label = "Epic Games";
        page.title = view.display_name.empty() ? "已登录" : "已登录：" + view.display_name;
        page.text = std::to_string(view.games.size()) + (view.games.size() == 1 ? " 个游戏" : " 个游戏") +
                    "，位于库 » Epic Games。" +
                    (view.loading ? " 正在向 Epic 获取游戏..." : "") +
                    (view.message.empty() ? "" : "\n\n" + view.message);
        page.warn = !view.message.empty();
        page.buttons = {"刷新", "退出登录", "返回"};
        if (focus > 2) focus = 0;
        page.focus = focus;
        page.hints = {{bp::kCross, "", page.buttons[static_cast<std::size_t>(focus)]},
                      {bp::kNoButton, bp::kLeftRight, "左右选择"}, {bp::kCircle, "", "返回"}};
        Present([&](bp::Painter& p) { bp::DrawMessage(p, page); });
        button = steam_ui_wait_for(STEAM_UI_CROSS | STEAM_UI_CIRCLE | STEAM_UI_LEFT | STEAM_UI_RIGHT, 1000);
        if (button == STEAM_UI_LEFT) focus = (focus + 2) % 3;
        else if (button == STEAM_UI_RIGHT) focus = (focus + 1) % 3;
        else if (button == STEAM_UI_CIRCLE || (button == STEAM_UI_CROSS && focus == 2)) return;
        else if (button == STEAM_UI_CROSS && focus == 0) epic_account->Refresh();
        else if (button == STEAM_UI_CROSS && focus == 1 &&
                 Confirm("Epic Games", "退出 Epic Games 登录？",
                         "将从本机删除已保存的 Epic 登录及 Epic 游戏列表。",
                         "退出登录", "取消", true, 1)) {
          epic_account->SignOut();
          focus = 0;
          Splash("Epic Games：正在退出登录");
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
      d->page = "已安装\n" + Upper(job.title) + "\n游戏位于 " + d->drive + "（" + Size(outcome.record.install_bytes) +
                "）。\n从其页面开始游玩。";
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
  note("PWEPIC install queued threaded=%d external=%d", d->threaded, storage.external);
  if (!d->threaded) {
    d->result.failure = "下载线程无法启动";
    d->done = true;
  }
}

// One download at a time: says so when another runs. True when the game's download can start.
bool EpicCanDownload(const Game& game) {
  if (!epic_account) return false;
  if (!DownloadRunning()) return true;
  StorageMessage("下载\n" + game.name + "\n" + Upper(download->name) +
                 " 正在下载中。可将此游戏加入队列，或等其完成后再安装。");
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
    StorageMessage("下载队列\n" + game.name + " 正在下载或已在队列中。");
    return;
  }
  orbisdesk::GameStorage storage;
  std::string root = EpicFindRoot(shell, game, false, &storage);
  const bool stopped = !root.empty();
  if (!stopped) {
    bool make_default = false;
    if (!DefaultInstallStorage(&storage) &&
        !ChooseStorage("加入队列\n" + game.name, "", &storage, 0, true, &make_default))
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
  steam_ui_show(("加入下载队列\n" + game.name +
                 "\n下载大小：" + (sized ? Size(details.download_bytes) : std::string("暂未知")) +
                 "\n安装大小：" + (sized ? Size(details.install_bytes) : std::string("暂未知")) +
                 "\n所选存储可用空间：" + (space.ok ? Size(space.bytes) : std::string("无法测量")) +
                 (short_of_space ? "\n" WARN_LINE "此磁盘空间不足，无法安装此游戏。" : "") +
                 "\n文件夹：" + orbisdesk::StorageWindowsPath(root, "") +
                 (stopped ? "\n已暂停的下载将在该处继续，仅下载缺失内容。" : "") +
                 "\n排在 " + (DownloadRunning() ? Upper(download->name) : std::string("其前面的游戏")) + " 之后开始" +
                 "，不再询问。" +
                 (anyway ? PAGE_FOOTER "X: 仍要加入     O: 返回" : PAGE_FOOTER "X: 加入队列     O: 返回"))
                    .c_str(),
                nullptr);
  if (steam_ui_wait(STEAM_UI_CROSS | STEAM_UI_CIRCLE) != STEAM_UI_CROSS) return;
  if (!QueueInstall(game.app, {storage.id, "", anyway})) {
    StorageMessage("下载队列\n此游戏正在下载或已在队列中，或队列已满。");
    return;
  }
  note("PWEPIC queue added stopped=%d external=%d sized=%d anyway=%d", stopped, storage.external, sized, anyway);
  if (!DownloadRunning()) queued_install_auto_start = true;
  StorageMessage("下载队列\n" + game.name + " 已加入。将在其前面的游戏之后开始。");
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
    StorageMessage("下载\n" + game.name + "\n" + Upper(download->name) +
                   " 正在下载中。等其完成后再更新此游戏。");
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
      d->page = "已更新\n" + Upper(title) + "\n游戏当前版本 " + Upper(outcome.record.build_version) + "（下载文件 " +
                std::to_string(outcome.staged_files) + " 个，删除 " + std::to_string(outcome.deleted) + " 个）。";
    else if (outcome.waiting_for_game)
      d->page = "更新就绪\n" + Upper(title) +
                "\n游戏正在运行。在其页面继续更新（或完成更新）即可装入新文件，无需再次下载。";
    else if (!d->result.canceled)
      d->page = "未更新\n" + Upper(title) + "\n" + Upper(d->result.failure) +
                " 游戏保持原状；更新将从已下载内容继续。";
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
    d->result.failure = "下载线程无法启动";
    d->done = true;
  }
}

// Deletes the game's folder (or a stopped install's), after asking.
void EpicDelete(Shell& shell, const Game& game, const std::string& root, bool installed) {
  if (!Confirm("Epic Games", installed ? "卸载 " + game.name + "？" : "删除 " + game.name + " 的下载？",
               installed ? "将从此磁盘删除游戏文件。它仍保留在你的 Epic 库中，可重新安装。"
                         : "已下载的内容将被删除。以后安装此游戏需从头开始。",
               installed ? "卸载" : "删除", "保留", true, 1))
    return;
  if (installed) {  // its shortcuts and PS4 tile go with it, as a Steam game's do
    const auto links = orbisdesk::RemoveStoreShortcuts(game.app, game.name, "Epic Games");
    note("PWEPIC uninstall shortcuts desktop=%s start=%s", links.desktop.c_str(), links.start.c_str());
    if (HomeTileMade(game.app)) HomeTileRemove(game, false);
  }
  Splash(installed ? "Epic Games：正在卸载" : "Epic Games：正在删除下载");
  const auto removed = orbisdesk::RemoveGameFolder(root, note, nullptr);
  note("PWEPIC uninstall installed=%d ok=%d files=%llu failures=%llu", installed, removed.ok,
       static_cast<unsigned long long>(removed.files), static_cast<unsigned long long>(removed.failures));
  if (!removed.ok)
    StorageMessage("Epic Games\n" + game.name + "\n部分文件未能删除。请重试或检查磁盘。");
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
    StorageMessage("开始\n" + game.name + "\n游戏所在磁盘当前未连接。");
    return false;
  }
  if (oe::PendingUpdate(root) == oe::UpdateStep::kApplying) {  // its files are half the old build's, half the new's
    StorageMessage("开始\n" + game.name + "\n更新正在装入中。请先在游戏页面完成更新。");
    return false;
  }
  const EpicProgram program = EpicLaunchProgram(root, *record);
  if (program.exe.empty() || !orbisdesk::PathExists(root + "/" + program.exe)) {
    note("PWEPIC play no_program record_exe=%d chosen_missing=%d", !record->launch_exe.empty(), program.chosen_missing);
    StorageMessage("开始\n" + game.name + "\n游戏程序缺失。请卸载后重新安装。");
    return false;
  }
  orbisdesk::LaunchEntry entry;
  entry.ok = true;
  entry.image = orbisdesk::StorageWindowsPath(root, program.exe);
  entry.directory = orbisdesk::StorageWindowsPath(root, program.folder);
  entry.arguments = program.arguments;  // Epic's sign-in arguments follow, for the chosen program too
  entry.chosen = program.chosen;
  Splash("正在登录 Epic");
  const std::atomic<bool> no_cancel{false};
  const std::string ovt_file = std::string(EPIC_DIR) + "/" + kEpicOwnershipTokenFile;
  unlink(ovt_file.c_str());  // a token a previous start left (OrbisDesk closed while the game ran)
  oe::LaunchSignIn sign_in = oe::PrepareSignIn(*epic_account, *record, playden::epic::ClientTransport(shell.context.ca),
                                               orbisdesk::StorageWindowsPath(EPIC_DIR, kEpicOwnershipTokenFile),
                                               no_cancel, [](const std::string& line) { note("%s", line.c_str()); });
  const bool signed_in = sign_in.status == oe::LaunchSignIn::Status::kOk;
  if (signed_in && record->ownership_token && !WriteOwnershipToken(ovt_file, sign_in.ownership_token)) {
    note("PWEPIC play ownership_token write=0 errno=%d", errno);
    StorageMessage("开始\n" + game.name + "\nOrbisDesk 无法保存此游戏的 Epic 所有权令牌，请重试。");
    return false;
  }
  if (sign_in.ownership_failed || (!signed_in && record->ownership_token)) {
    StorageMessage("开始游戏\n" + game.name + "\n" +
                   (sign_in.status == oe::LaunchSignIn::Status::kSignedOut
                        ? std::string("已退出 Epic Games 登录。请在设置 » Epic Games 账号中登录。")
                        : std::string("Epic 未为此游戏提供所有权令牌。")) +
                   " 此游戏需 Epic 在线才能启动。");
    note("PWEPIC play canceled sign_in=%s ownership_token=1", oe::LaunchSignInName(sign_in.status));
    return false;
  }
  if (sign_in.learned_deployment) note("PWEPIC play record deployment saved=%d", oe::WriteInstallRecord(root, *record));
  if (signed_in) {
    entry.arguments += (entry.arguments.empty() ? "" : " ") + sign_in.arguments;
  } else {
    const std::string why = sign_in.status == oe::LaunchSignIn::Status::kSignedOut
                                ? "已退出 Epic Games 登录。请在设置 » Epic Games 账号中登录。"
                                : "Epic 未响应，游戏无法登录 Epic。";
    if (!record->can_run_offline) {
      StorageMessage("开始游戏\n" + game.name + "\n" + Upper(why) + " 此游戏需 Epic 才能启动。");
      note("PWEPIC play canceled sign_in=%s can_run_offline=0", oe::LaunchSignInName(sign_in.status));
      return false;
    }
    if (!Confirm("Epic Games", game.name, why + " 不通过 Epic 启动？使用 Epic 在线服务的游戏可能会立即关闭。",
                 "启动", "取消", true, 1)) {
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
    StorageMessage("开始\n" + game.name + "\n游戏命令行过长，OrbisDesk 无法启动。");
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
        answer.why = "内存不足";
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
    const std::string name = d.title.empty() ? "未命名" : d.title;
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
  if (ownership_token) return "启动所需  ·  游戏校验所有权令牌";
  if (!can_run_offline) return "启动所需";
  return "在线时登录  ·  也可离线启动";
}

// The page as Steam's games have it (GameViewFor): the cover, a status line, the facts and a note, its buttons in
// `actions`.
bp::GameView EpicGameView(Shell& shell, const Game& game, bool asking_again, std::vector<std::string>* actions) {
  bp::GameView view;
  view.frame = FrameFor(shell, bp::kLibrary);
  view.cover = CoverFor(shell, game);
  view.status_chip = "Epic Games";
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
  const std::string checking = asking ? "正在询问 Epic…" : "Epic 未响应";
  if (DownloadingApp(game.app)) {
    view.state = bp::kDownloading;
    download->Sample();
    const int permille = download->Permille();
    view.progress = permille;
    view.status = download->cancel.load() ? "正在停止..."
                  : (download->epic_update ? "更新中 · " : "下载中 · ") + Percent(permille);
    add(download->epic_update ? "停止更新" : "停止下载", download->cancel.load());
    if (download->epic_update) {
      view.facts = {{"更新到", sized ? details.build_version : checking},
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
    const std::string root = EpicFindRoot(shell, game, true, &storage);
    const auto record = root.empty() ? std::nullopt : oe::ReadInstallRecord(root);
    view.state = bp::kInstalled;
    view.status = "已安装到 " + Upper(info.drive_name.empty() ? "本机" : info.drive_name);
    view.cross_hint = true;
    const auto pending = root.empty() ? oe::UpdateStep::kNone : oe::PendingUpdate(root);
    const bool newer = record && sized && EpicNewer(details, *record);
    // an update runs in the one download slot: while another game downloads its buttons wait (StartEpicUpdate)
    const bool other_download = DownloadRunning();
    if (pending == oe::UpdateStep::kApplying) {
      view.status += "  ·  更新部分装入";
      add("完成更新", other_download);
      add("开始游戏", true);
    } else if (pending == oe::UpdateStep::kStaging) {
      view.status += "  ·  更新已停止";
      add("开始游戏", !record);
      add("继续更新", other_download);
      add("放弃更新");
    } else {
      if (newer) view.status += "  ·  有可用更新";
      add("开始游戏", !record);
      if (newer) add("更新", other_download);
    }
    if (record && pending != oe::UpdateStep::kApplying) add("可执行文件");
    // as a Steam game's page (2026-12-17): its PS4 tile here, UNINSTALL under OPTIONS, Circle goes back
    if (HomeTilesAvailable()) {
      const bool tile = HomeTileMade(game.app);
      add(tile ? "移除 PS4 磁贴" : "添加到 PS4 主屏幕", !tile && !record);
    }
    view.chip = info.drive_name.empty() ? "" : Upper(info.drive_name);
    view.facts.push_back({"大小", Size(record && record->install_bytes ? record->install_bytes : info.bytes)});
    view.facts.push_back({"位置", orbisdesk::StorageWindowsPath(root, "")});
    const EpicProgram program = record ? EpicLaunchProgram(root, *record) : EpicProgram{};
    if (record) {
      view.facts.push_back({"启动程序", program.exe + (program.chosen ? "  ·  已选定" : "")});
      view.facts.push_back({"版本", record->build_version +
                                           (sized && details.build_version != record->build_version
                                                ? "  ·  Epic 版本 " + details.build_version
                                                : std::string())});
      view.facts.push_back({"Epic 在线", EpicOnlineFact(record->can_run_offline, record->ownership_token)});
      if (!record->dlc.empty() || (sized && !details.dlc.empty()))
        view.facts.push_back({"DLC", std::to_string(record->dlc.size()) + " 已安装" +
                                         (sized && details.dlc.size() > record->dlc.size()
                                              ? "  ·  " + std::to_string(details.dlc.size()) + " 拥有"
                                              : std::string())});
      if (pending == oe::UpdateStep::kApplying) {
        view.note = "更新在装入文件时被停止。完成更新会基于已下载内容离线补齐；在此之前无法游玩。";
        view.note_warn = true;
      } else if (pending == oe::UpdateStep::kStaging) {
        view.note = "更新已停止。继续更新只下载仍缺失的部分；放弃更新会删除已下载内容。期间游戏保持原状。";
      } else if (newer) {
        view.note = "Epic 有更新版本。更新仅下载有变更的文件，与游戏并存；游戏关闭后再装入。";
      } else if (program.chosen_missing) {
        view.note = "通过可执行文件选定的程序已不在游戏目录，开始游戏将启动 Epic 默认程序 " +
                    Basename(program.exe) + "。可用可执行文件重新选择。";
        view.note_warn = true;
      } else {
        view.note = "开始游戏会用你的账号登录 Epic，然后启动 " + Basename(program.exe) +
                    (program.chosen ? "（可执行文件选定）" : "") +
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
  const bool blocked = have && details.status == oe::GameDetails::Status::kNotInstallable;
  // another game downloads: this one can join the queue (its questions asked now) instead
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
    if (other_download && !blocked) add("加入队列");
  }
  orbisdesk::GameStorage target;
  std::string to = "每次询问  ·  由设置更改";
  bool short_of_space = false;
  if (DefaultInstallStorage(&target)) {
    to = DriveShort(target);
    if (target.free.ok) {
      to += "  ·  " + Size(target.free.bytes) + " 可用";
      short_of_space = sized && target.free.bytes < details.install_bytes;
    }
  }
  if (blocked) {
    view.facts = {{"Epic", details.why}};
    view.note = details.why;
    view.note_warn = true;
    return view;
  }
  view.facts = {{"下载大小", sized ? Size(details.download_bytes)
                                        : have && details.installer_only ? "未知：此版本为游戏自带安装程序"
                                                                         : checking},
                {"安装大小", sized ? Size(details.install_bytes) : have && details.installer_only ? "未知" : checking},
                {"安装到", to}, {"语言", LanguageName(SteamLanguage()) + "  ·  由设置更改"}};
  if (have && details.status == oe::GameDetails::Status::kOk) {
    view.facts.push_back({"版本", details.build_version});
    view.facts.push_back({"启动程序", details.launch_exe});
    view.facts.push_back({"Epic 在线", EpicOnlineFact(details.can_run_offline, details.ownership_token)});
    if (!details.dlc.empty()) view.facts.push_back({"DLC", EpicDlcFact(details)});
    if (!details.developer.empty()) view.facts.push_back({"开发商", details.developer});
  }
  if (short_of_space) {
    view.note = "磁盘 " + DriveShort(target) + " 空间不足：游戏需要 " + Size(details.install_bytes) +
                "。请释放空间，或在设置中选择其他磁盘。";
    view.note_warn = true;
  } else if (have && details.status == oe::GameDetails::Status::kSignedOut) {
    view.note = "请在设置 » Epic Games 账号中登录后安装此游戏。";
    view.note_warn = true;
  } else {
    view.note = "安装将从 Epic 下载游戏的 Windows 版本，存入该磁盘独立的 Epic Games 文件夹" +
                std::string(have && !details.dlc.empty() ? "，含你拥有的 DLC（计入大小）" : "") +
                "。下载期间可继续使用 OrbisDesk。";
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
  const std::string epics = EpicRelative(record.launch_exe).empty() ? "Epic 默认" : "Epic 默认： " + Basename(EpicRelative(record.launch_exe));
  trace_note("PWEPIC launch_exe open chosen=%d", had);
  int selected = 0;
  for (;;) {
    bp::DetailsView view;
    view.label = "可执行文件";
    view.cover = CoverFor(shell, game);
    view.title = game.name;
    view.rows = {{"程序", edited.set ? windows(edited.program) : epics, false, !edited.set},
                 {"起始目录", edited.set ? windows(edited.folder.empty() ? EpicFolderOf(edited.program) : edited.folder) : "按 Epic 默认", false, !edited.set},
                 {"启动选项", edited.set ? (edited.arguments.empty() ? "无" : edited.arguments) : "按 Epic 默认", false, !edited.set}};
    view.buttons = {"保存", "用 Epic 默认", "取消"};
    view.selected = selected;
    view.note = "开始游戏将启动此处选定的程序，并在其启动选项之后附加 Epic 登录参数。选择保存在游戏目录：重启与更新后保留。仅可选择游戏目录内的程序。";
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
      note("PWEPIC launch_exe set chosen=%d saved=%d", edited.set, saved);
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
      // Epic's own program brings its arguments
      edited.arguments = orbisdesk::LowerAscii(relative) == orbisdesk::LowerAscii(EpicRelative(record.launch_exe))
                             ? record.launch_arguments
                             : std::string();
    } else if (button == STEAM_UI_CROSS && selected == 1) {
      if (!edited.set) {
        StorageMessage("可执行文件\n请先选择程序。在此之前游戏将按 Epic 默认启动。");
        continue;
      }
      std::string folder = windows(edited.folder.empty() ? EpicFolderOf(edited.program) : edited.folder);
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
        StorageMessage("可执行文件\n请先选择程序。在此之前游戏将按 Epic 默认启动。");
        continue;
      }
      std::string options = edited.arguments;
      if (Keyboard("启动选项", view.cover, &options, 240)) edited.arguments = options;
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
                  {bp::kNoButton, bp::kLeftRight, "操作"}};
    if (view.state == bp::kInstalled) view.hints.push_back({bp::kNoButton, "OPTIONS", "卸载"});
    view.hints.push_back({bp::kCircle, "", "返回"});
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
      if (action == "开始游戏") {
        EpicPlay(shell, game);
      } else if (action == "安装") {
        EpicInstall(shell, game);
        if (DownloadingApp(game.app)) return;  // under Downloads now
      } else if (action == "加入队列") {
        EpicQueue(shell, game);
      } else if (action == "移出队列") {
        RemoveQueuedInstall(game.app);
      } else if (action == "继续") {
        EpicResume(shell, game);
        if (DownloadingApp(game.app)) return;
      } else if (action == "更新" || action == "继续更新" || action == "完成更新") {
        orbisdesk::GameStorage storage;
        const std::string root = EpicFindRoot(shell, game, true, &storage);
        if (!root.empty()) StartEpicUpdate(shell, game, storage, root);
        if (DownloadingApp(game.app)) return;  // under Downloads now
      } else if (action == "放弃更新") {
        const std::string root = EpicFindRoot(shell, game, true, nullptr);
        std::string failure;
        if (!root.empty() &&
            Confirm("Epic Games", "放弃 " + game.name + " 的更新？",
                    "已下载的更新内容将被删除。游戏保持当前版本。", "放弃", "保留",
                    true, 1) &&
            !oe::DiscardUpdate(root, &failure))
          StorageMessage("Epic Games\n" + game.name + "\n" + Upper(failure));
        note("PWEPIC update discard ok=%d", failure.empty());
      } else if (action == "停止下载" || action == "停止更新") {
        if (DownloadingApp(game.app)) download->cancel = true;
        return;
      } else if (action == "可执行文件") {
        orbisdesk::GameStorage storage;
        const std::string root = EpicFindRoot(shell, game, true, &storage);
        const auto record = root.empty() ? std::nullopt : oe::ReadInstallRecord(root);
        if (record) EpicExecutableScreen(shell, game, root, *record);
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
        orbisdesk::GameStorage storage;
        const std::string root = EpicFindRoot(shell, game, true, &storage);
        if (!root.empty()) EpicDelete(shell, game, root, true);
      } else if (action == "删除下载") {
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
