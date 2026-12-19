// SPDX-License-Identifier: GPL-3.0-or-later
// Included inside steam_client.cpp's namespace after the install and uninstall pages: Steam Big Picture's
// controller (docs/STEAM_BIG_PICTURE.md). It fills steam_bp.h's views from the library and the console, draws
// them (steam_ui_begin/end), and turns the pad into the actions the text client had (install, verify, language,
// emulator, move, uninstall, sign out) plus Play, which starts a game exactly as its Desktop shortcut does,
// through Explorer. Logs carry events and counts, never a game or the account.

#include "../../platform/ps4/pw_steamstub_profile.h"

#ifdef STEAM_UI_HOSTED
#include <orbis/Rtc.h>
#endif
std::string Clock() {
  int hour = -1, minute = 0;
#ifdef STEAM_UI_HOSTED
  // the console's local time (the C library's clock is not it: native/wine_hardware.c W047)
  TimeTable now;
  memset(&now, 0, sizeof(now));
  if (!sceRtcGetCurrentClockLocalTime(&now)) hour = now.hour, minute = now.minute;
#else
  const time_t now = time(nullptr);
  struct tm local;
  if (localtime_r(&now, &local)) hour = local.tm_hour, minute = local.tm_min;
#endif
  if (hour < 0) return "";
  char text[8];
  snprintf(text, sizeof(text), "%02d:%02d", hour, minute);
  return text;
}

std::string Percent(int permille) { return std::to_string(permille / 10) + "%"; }

// ---- the download ----
void* DownloadThread(void* download_state) {
  static_cast<Download*>(download_state)->work();
  return nullptr;
}

void StartDownload(Context& context, const playden::StoredSession& session, const Game& game,
                   orbisdesk::InstallPlan plan, const std::string& root, const orbisdesk::GameStorage& storage,
                   bool unmeasured_ok, bool again, bool emulator) {
  download = std::make_unique<Download>();
  Download* d = download.get();
  d->app = game.app;
  d->name = game.name;
  d->root = root;
  d->storage = storage;
  d->drive = DriveShort(storage);
  d->plan = std::move(plan);
  d->again = again;
  d->unmeasured_ok = unmeasured_ok;
  d->emulator = emulator;
  // its own copy: the shell replaces the library when the background load comes back
  auto g = std::make_shared<const Game>(game);
  d->work = [d, g, &context, &session] {
    const orbisdesk::GameStorage where = d->storage;
    d->result = orbisdesk::RunInstall(context.ca, *context.cm, session, d->plan, d->root, d->cancel, d->unmeasured_ok,
                                      &d->progress, note,
                                      [where] { return orbisdesk::GameStorageAvailable(where); }, DownloadWorkers());
    d->page = FinishInstall(*g, d->plan, d->root, d->storage, d->result, d->emulator);
    note("PWSTEAM download end ok=%d canceled=%d", d->result.ok, d->result.canceled);
    d->done = true;
    steam_ui_poke();
  };
  // 2 MB, as StartLibraryRefresh's and the client's threads: the default stack is likely too small for what the install's
  // end runs (alpha-4 05.34 run-0111 and 05.37 run-0128: the title ended at "install done" with no crash line)
  pthread_attr_t attributes;
  pthread_attr_init(&attributes);
  size_t default_stack = 0;
  pthread_attr_getstacksize(&attributes, &default_stack);
  pthread_attr_setstacksize(&attributes, 2 << 20);
  d->threaded = pthread_create(&d->runner, &attributes, DownloadThread, d) == 0;
  pthread_attr_destroy(&attributes);
  note("PWSTEAM download start again=%d background=1 threaded=%d default_stack=%zu", again, d->threaded, default_stack);
  if (!d->threaded) d->work();  // no thread: in front of the user, as the text client installs
}

void StartValveClientDownload(Context& context);

// An Epic or GOG game just installed at `root`: its Desktop and Start shortcuts (EpicShortcuts, GogShortcuts; their
// files are included further down)
orbisdesk::ShortcutResult EpicShortcuts(std::uint32_t app, const std::string& name, const std::string& root);
orbisdesk::ShortcutResult GogShortcuts(std::uint32_t app, const std::string& name, const std::string& root);

// An ended download: counted, listed under Downloads, and (`show`) its result page until O. A Steam client download
// queued behind it (steam_client_queued) starts then, unless `start_queued` is false (the client is closing).
bool CollectDownload(Installs* installs, bool show, bool start_queued = true) {
  if (!download || !download->done.load()) return false;
  if (download->threaded) pthread_join(download->runner, nullptr);
  const auto& result = download->result;
  const bool steam_client = download->steam_client, epic = download->epic || download->gog;
  // a paused game (Pause on its page, Square in Downloads) leaves the queue waiting: the user stopped the downloads
  const bool next_game = start_queued && !steam_client && !result.canceled && !queued_installs.empty();
  const bool next_queued = start_queued && (steam_client_queued || next_game);
  // an Epic or GOG game's update (StartEpicUpdate, StartGogUpdate): the game stays installed whatever the outcome
  const bool epic_update = epic && (download->epic_update || download->gog_update);
  const bool update_waits = epic_update && !result.ok && !result.canceled && result.failure == "the game is running";
  if (steam_client) {
    // not a game: Installs counts games
  } else if (result.ok) ++installs->ok;
  else if (epic_update) {
    // not a failed or paused install: the game is still installed and its page offers to go on
  } else if (result.canceled) ++installs->paused;
  else ++installs->failed;
  // a store game's install makes its shortcuts, as a Steam game's does (an update keeps the ones it has)
  if (result.ok && !epic_update && (download->epic || download->gog)) {
    const auto links = download->epic ? EpicShortcuts(download->app, download->name, download->root)
                                      : GogShortcuts(download->app, download->name, download->root);
    note("PWSTEAM store_shortcuts app=%u store=%s desktop=%d start=%d skipped=%s", download->app,
         download->epic ? "epic" : "gog", !links.desktop.empty(), !links.start.empty(), links.skipped.c_str());
  }
  FinishedDownload finished;
  finished.app = download->app;
  finished.name = download->name;
  finished.ok = result.ok;
  if (epic_update)
    finished.detail = result.ok ? "已更新到 " + download->drive + " \xc2\xb7 在游戏页面开始"
                      : update_waits && download->gog
                          ? "更新就绪 \xc2\xb7 游戏正在运行；在其页面完成更新即可生效"
                      : update_waits ? "更新就绪 \xc2\xb7 游戏正在运行；在其页面继续更新即可完成"
                      : result.canceled ? "更新已停止 \xc2\xb7 在其页面继续更新可保留已下载内容"
                                        : "未更新 \xc2\xb7 " + Upper(result.failure) + " \xc2\xb7 游戏保持原状";
  else if (steam_client)
    finished.detail = result.ok ? "已安装并校验 \xc2\xb7 在线模式游戏可启动"
                      : result.canceled ? "已停止 \xc2\xb7 启动在线游戏将下载剩余部分"
                                        : "未安装 \xc2\xb7 " + Upper(result.failure);
  else if (epic)
    finished.detail = result.ok ? "已安装到 " + download->drive + " \xc2\xb7 在游戏页面开始"
                      : result.canceled ? "已暂停 \xc2\xb7 重新安装以继续"
                                        : "未安装 \xc2\xb7 " + Upper(result.failure);
  else
    finished.detail = result.ok ? "已安装到 " + download->drive + " \xc2\xb7 桌面和开始菜单已创建快捷方式"
                      : result.canceled ? "已暂停 \xc2\xb7 下次安装时续传"
                                        : "未安装 \xc2\xb7 " + result.failure;
  // a paused game is listed under PAUSED from its folder; a stopped client download has no such place
  // (nor has a stopped update: its game is installed)
  if (!result.canceled || steam_client || epic_update) finished_downloads.insert(finished_downloads.begin(), finished);
  const std::string page = download->page;
  if (next_game) queued_install_auto_start = true;
  download.reset();
  if (steam_client_queued) {
    Context* context = steam_client_queued;
    steam_client_queued = nullptr;
    if (start_queued) StartValveClientDownload(*context);
    else note("PWSTEAM valve_client queued_dropped=1");
  }
  if (show && !page.empty() && !next_queued) {
    steam_ui_show((page + PAGE_FOOTER "O: BACK").c_str(), nullptr);
    steam_ui_wait(STEAM_UI_CIRCLE);
  }
  return true;
}

// Stops the download (what it fetched stays, the next install resumes it) and waits for its thread.
void PauseDownload(Installs* installs) {
  if (!download) return;
  download->cancel = true;
  steam_ui_show(("DOWNLOADS\n" + download->name + "\nPAUSING THE DOWNLOAD...").c_str(), nullptr);
  while (!download->done.load()) std::this_thread::sleep_for(std::chrono::milliseconds(100));
  CollectDownload(installs, false, false);
}

// ---- the shell ----
struct GameInfo {
  bool installed = false, offline = false, external = false, paused = false;
  std::string letter, drive_short, drive_name, library;
  std::uint64_t bytes = 0;
};

// the library's first views (Views below adds Non-Steam, Favorites and the drives after them)
enum LibraryViewIndex { kViewAll, kViewInstalled, kViewFixed };

// The stores a library game comes from: a view of its own each, and Library's store filter (Square on the views),
// which narrows All Games, Installed, Favorites and the drives to one store. A new store is one more row here.
enum GameStore { kStoreSteam, kStoreEpic, kStoreGog, kStoreLocal, kStores };
struct StoreRow {
  const char* view;    // its view in Library's column
  const char* filter;  // its name in the store filter
};
constexpr StoreRow kStoreRows[kStores] = {{"Steam", "Steam"}, {"Epic Games", "Epic"}, {"GOG", "GOG"}, {"本地", "本地"}};
constexpr char kEpicView[] = "Epic Games";
constexpr char kGogView[] = "GOG";
constexpr char kLocalView[] = "本地";

struct Shell {
  Shell(Context& c, const playden::StoredSession& s, Library& l, Installs* i)
      : context(c), session(s), library(l), installs(i) {}
  Context& context;
  const playden::StoredSession& session;
  Library& library;  // replaced when the background load comes back (TakeLibraryRefresh)
  Installs* installs;
  bool big_picture = false;
  int tab = bp::kHome;
  int home_shelf = 0, home_index[2] = {0, 0};
  int lib_view = kViewAll, lib_index = 0, sort = 0;
  int store_filter = -1;  // Library's store filter: -1 every store, else a GameStore
  bool lib_views_focus = false;
  int dl_selected = 0;
  int st_drive = 0, st_game = 0;
  bool st_games_focus = false;
  int set_row = 0;
  std::set<std::uint32_t> favorites;
  std::map<std::uint32_t, std::uint64_t> played;
  orbisdesk::Covers covers;
  std::map<std::uint32_t, GameInfo> info;
  // 05.84: Library's REFRESH asked for the background load; its outcome, under Library's title until the next ask
  bool library_refresh_asked = false;
  std::string library_refresh_note;
  std::vector<orbisdesk::GameStorage> drives;
  bool drives_loaded = false;
  // a game Play started that is still in front (the client came back over it)
  std::uint32_t running_app = 0;
  unsigned running_token = 0;
  int running_baseline = 0;
  // an Online game steam-open started for a request (ServeOnlineRequest): its token, until steam-open says it has
  // gone; and whether the client was opened for that request (it closes after the game)
  unsigned online_token = 0;
  bool online_opened = false;
  // the non-Steam list changed: joined again to the library between screens (MergeNonSteam)
  bool nonsteam_dirty = false;
};

// the Epic Games Store (native/epic/epic_ui.inc.cpp, included below with the non-Steam screens)
bool EpicAvailable();
bool EpicListShown();
void EpicRefresh();
std::string EpicSubtitle();
std::string EpicSettingValue();
void EpicSettingText(bp::SettingsView* view);
void EpicGameInfo(Shell& shell, const Game& game, GameInfo* info);
void EpicResume(Shell& shell, const Game& game);
// GOG (native/gog/gog_ui.inc.cpp, included beside Epic's)
bool GogAvailable();
bool GogListShown();
void GogRefresh();
std::string GogSubtitle();
std::string GogSettingValue();
void GogSettingText(bp::SettingsView* view);
void GogGameInfo(Shell& shell, const Game& game, GameInfo* info);
void GogResume(Shell& shell, const Game& game);
// PLAY on an Epic or GOG game's page, also for its shortcut or tile (ServeOnlineRequest); true when the game ended
bool EpicPlay(Shell& shell, const Game& game);
bool GogPlay(Shell& shell, const Game& game);
// Create shortcuts: an installed store game's (prefix false: no OrbisDesk prefix; skipped "not installed": none here)
orbisdesk::ShortcutResult EpicShortcutsFor(Shell& shell, const Game& game);
orbisdesk::ShortcutResult GogShortcutsFor(Shell& shell, const Game& game);

GameStore StoreOf(const Game& game) {
  return game.epic ? kStoreEpic : game.gog ? kStoreGog : game.non_steam ? kStoreLocal : kStoreSteam;
}

void RefreshGame(Shell& shell, const Game& game) {
  GameInfo info;
  if (game.epic || game.gog) {  // installed when its drive's Epic or GOG folder holds it (epic_ui, gog_ui.inc.cpp)
    if (game.epic) EpicGameInfo(shell, game, &info);
    else GogGameInfo(shell, game, &info);
    shell.info[game.app] = info;
    return;
  }
  if (game.non_steam) {
    // installed by definition; offline when its program (its drive) isn't there
    info.installed = true;
    const std::string program = orbisdesk::WindowsToUnix(game.ns.program);
    info.offline = program.empty() || !orbisdesk::PathExists(program);
    info.letter = game.ns.program.size() >= 2 ? Upper(game.ns.program.substr(0, 2)) : "";
    info.external = !info.letter.empty() && info.letter != "C:" && info.letter != "Z:";
    if (info.letter == "C:") info.drive_short = "C: Windows", info.drive_name = "C: Windows";
    else if (info.letter == "Z:") info.drive_short = "Z: 内置", info.drive_name = "内置存储";
    else if (info.external) {
      info.drive_short = info.letter + " USB " + std::to_string(info.letter[0] - 'D');
      info.drive_name = info.offline ? info.letter + "（未连接）" : info.drive_short.substr(3);
    }
    shell.info[game.app] = info;
    return;
  }
  info.installed = orbisdesk::KnownInstalledGame(game.app);
  const std::string root = GameRoot(game.app);
  if (info.installed) {
    orbisdesk::GameStorage storage;
    const bool present = orbisdesk::StorageForGame(root, &storage);
    info.offline = !present || !orbisdesk::GameLocationAvailable(game.app);
    const std::string windows = orbisdesk::StorageWindowsPath(root, "");
    info.letter = windows.size() >= 2 ? windows.substr(0, 2) : "";
    info.external = info.letter != "Z:" && !info.letter.empty();
    if (present) {
      info.drive_short = DriveShort(storage);
      info.drive_name = DriveName(storage);
      info.library = storage.library;
    } else {
      info.drive_short = info.letter + " USB";
      info.drive_name = info.letter.empty() ? "一个 USB 磁盘" : info.letter + "（未连接）";
    }
    orbisdesk::InstalledRecord record;
    if (!info.offline && orbisdesk::ReadInstallRecord(root, &record)) info.bytes = record.bytes;
  } else {
    info.paused = orbisdesk::PathExists(root + "/" + kLanguageFile);
  }
  shell.info[game.app] = info;
}

void Refresh(Shell& shell) {
  const auto start = std::chrono::steady_clock::now();
  for (const auto& game : shell.library.games) RefreshGame(shell, game);
  int installed = 0, offline = 0;
  for (const auto& [app, info] : shell.info) installed += info.installed, offline += info.offline;
  trace_note("PWSTEAM bigpicture refresh games=%zu installed=%d offline=%d ms=%lld", shell.library.games.size(), installed, offline,
       static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count()));
}

void LoadDrives(Shell& shell) {
  shell.drives = orbisdesk::GameStorages();
  shell.drives_loaded = true;
  trace_note("PWSTEAM bigpicture drives=%zu", shell.drives.size());
}

const GameInfo& Info(Shell& shell, const Game& game) {
  auto found = shell.info.find(game.app);
  if (found == shell.info.end()) {
    RefreshGame(shell, game);
    found = shell.info.find(game.app);
  }
  return found->second;
}

bp::Cover CoverFor(Shell& shell, const Game& game) {
  const auto& info = Info(shell, game);
  bp::Cover cover;
  cover.app = game.app;
  cover.name = game.family_shared ? game.name + " [家庭共享]" : game.name;
  cover.art = shell.covers.Get(game.app);
  cover.installed = info.installed;
  cover.offline = info.installed && info.offline;
  if (info.installed && info.external) cover.drive = info.letter;
  if (DownloadingApp(game.app)) cover.progress = download->Permille();
  cover.favorite = shell.favorites.count(game.app) != 0;
  cover.non_steam = game.non_steam;
  cover.epic = game.epic;
  cover.gog = game.gog;
  return cover;
}

bp::Frame FrameFor(Shell& shell, int tab) {
  (void)shell;
  bp::Frame frame;
  frame.tab = tab;
  frame.clock = Clock();
  if (download) {
    frame.download_name = download->name;
    frame.download_permille = download->Permille();
  }
  if (InOrbisDesk()) {
    const auto update = ReleaseUpdateStatus();
    if (update.phase == ReleaseUpdatePhase::kAvailable) frame.update_banner = "更新 " + update.version;
  }
  return frame;
}

std::string ReleaseUpdateValue(const ReleaseUpdateSnapshot& update) {
  switch (update.phase) {
    case ReleaseUpdatePhase::kIdle: return "检查";
    case ReleaseUpdatePhase::kChecking: return "正在检查...";
    case ReleaseUpdatePhase::kUpToDate: return "已是最新";
    case ReleaseUpdatePhase::kNoRelease: return "无发布版";
    case ReleaseUpdatePhase::kAvailable: return update.version + " 可更新";
    case ReleaseUpdatePhase::kDownloading:
      if (update.size && update.done >= update.size) return "正在校验...";  // the SHA-256 of the whole package
      return update.size ? std::to_string(update.done * 100 / update.size) + "%" : "下载中...";
    case ReleaseUpdatePhase::kDownloaded: return "已下载";
    case ReleaseUpdatePhase::kFailed: return "重新检查";
  }
  return "检查";
}

void DescribeReleaseUpdate(const ReleaseUpdateSnapshot& update, bp::SettingsView* view) {
  view->lead = "检查 OrbisDesk 最新已发布版本，草稿与 CI 产物不计入。";
  switch (update.phase) {
    case ReleaseUpdatePhase::kIdle:
      view->detail = "按 X 检查 GitHub；有可用安装包时，需你确认后才下载。";
      break;
    case ReleaseUpdatePhase::kChecking:
      view->detail = "正在 GitHub 检查 OrbisDesk 最新已发布版本...";
      break;
    case ReleaseUpdatePhase::kUpToDate:
      view->detail = "OrbisDesk " + update.version + " 已是最新。按 X 重新检查。";
      break;
    case ReleaseUpdatePhase::kNoRelease:
      view->detail = "没有带可安装包的 OrbisDesk 发布版。";
      break;
    case ReleaseUpdatePhase::kAvailable:
      view->detail = "版本 " + update.version + " 可用（" + Size(update.size) + "）。按 X 下载到 /data/pkg。";
      break;
    case ReleaseUpdatePhase::kDownloading:
      if (update.size && update.done >= update.size) {
        view->detail = "正在校验已下载 " + update.version + " 安装包的 SHA-256，约需一分钟。";
        break;
      }
      view->detail = "正在下载 " + update.version + "：" + Size(update.done) + " / " + Size(update.size) +
                     " 到 /data/pkg。安装包会做 SHA-256 校验，不会自行安装。";
      break;
    case ReleaseUpdatePhase::kDownloaded:
      view->detail = "安装包已下载并通过 SHA-256 校验。用 GoldHEN 包安装器安装：" + update.path;
      break;
    case ReleaseUpdatePhase::kFailed:
      view->detail = update.error + " 按 X 重新检查。";
      break;
  }
}

std::vector<const Game*> Sorted(Shell& shell, std::vector<const Game*> games) {
  if (shell.sort == 1)
    std::stable_sort(games.begin(), games.end(), [](const Game* a, const Game* b) { return a->windows_bytes > b->windows_bytes; });
  else if (shell.sort == 2)
    std::stable_sort(games.begin(), games.end(), [&](const Game* a, const Game* b) {
      const auto pa = shell.played.find(a->app), pb = shell.played.find(b->app);
      return (pa == shell.played.end() ? 0 : pa->second) > (pb == shell.played.end() ? 0 : pb->second);
    });
  return games;
}
const char* SortName(int sort) { return sort == 1 ? "大小" : sort == 2 ? "最近游玩" : "名称 A\xe2\x80\x93Z"; }

// the library's views: All Games and Installed, then one per store (Steam always, Epic Games once signed in or while
// its games are listed, Local in OrbisDesk or once a local game is added), Favorites, then one per drive holding
// games. The store filter narrows the views that aren't a store's own.
struct LibraryViews {
  std::vector<std::string> names;
  std::vector<std::vector<const Game*>> games;
  int separator = -1;
};
std::vector<int> FilterStores(Shell& shell) {
  std::vector<int> stores = {-1, kStoreSteam};
  bool has[kStores] = {};
  for (const auto& game : shell.library.games) has[StoreOf(game)] = true;
  if (has[kStoreEpic] || EpicListShown()) stores.push_back(kStoreEpic);
  if (has[kStoreGog] || GogListShown()) stores.push_back(kStoreGog);
  if (has[kStoreLocal]) stores.push_back(kStoreLocal);
  return stores;
}
const char* FilterName(int store) { return store < 0 ? "ALL" : kStoreRows[store].filter; }
LibraryViews Views(Shell& shell) {
  LibraryViews views;
  views.names = {"全部游戏", "已安装"};
  views.games.resize(kViewFixed);
  std::map<std::string, std::vector<const Game*>> drives;
  std::vector<const Game*> stores[kStores], favorites;
  for (const auto& game : shell.library.games) {
    const auto& info = Info(shell, game);
    const int store = StoreOf(game);
    stores[store].push_back(&game);
    if (shell.store_filter >= 0 && store != shell.store_filter) continue;
    views.games[kViewAll].push_back(&game);
    if (info.installed) views.games[kViewInstalled].push_back(&game);
    if (shell.favorites.count(game.app)) favorites.push_back(&game);
    if (info.installed && !info.drive_short.empty()) drives[info.drive_short].push_back(&game);
  }
  const bool shown[kStores] = {true, EpicListShown() || !stores[kStoreEpic].empty(),
                               GogListShown() || !stores[kStoreGog].empty(),
                               InOrbisDesk() || !stores[kStoreLocal].empty()};
  for (int store = 0; store < kStores; ++store) {
    if (!shown[store]) continue;
    views.names.push_back(kStoreRows[store].view);
    views.games.push_back(stores[store]);
  }
  views.names.push_back("收藏");
  views.games.push_back(favorites);
  views.separator = drives.empty() ? -1 : static_cast<int>(views.names.size());
  for (auto& [name, games] : drives) {
    views.names.push_back(name);
    views.games.push_back(games);
  }
  for (auto& list : views.games) list = Sorted(shell, list);
  return views;
}

bool AddTileShown(Shell& shell, const LibraryViews& views) {
  if (!InOrbisDesk() || shell.lib_view >= static_cast<int>(views.names.size())) return false;
  const auto& name = views.names[static_cast<std::size_t>(shell.lib_view)];
  return name == kLocalView;
}

// the Home shelves: what was played last (else what is installed, else the library), and what is installed
struct HomeShelves {
  std::string first_title;
  std::vector<const Game*> first, second;
};
HomeShelves Shelves(Shell& shell) {
  HomeShelves shelves;
  for (const auto& game : shell.library.games)
    if (Info(shell, game).installed) shelves.second.push_back(&game);
  shelves.first = shelves.second;
  std::stable_sort(shelves.first.begin(), shelves.first.end(), [&](const Game* a, const Game* b) {
    const auto pa = shell.played.find(a->app), pb = shell.played.find(b->app);
    return (pa == shell.played.end() ? 0 : pa->second) > (pb == shell.played.end() ? 0 : pb->second);
  });
  if (download) {
    // the game downloading comes first
    for (const auto& game : shell.library.games)
      if (game.app == download->app && !Info(shell, game).installed) shelves.first.insert(shelves.first.begin(), &game);
  }
  shelves.first_title = "继续游玩";
  if (shelves.first.empty()) {
    shelves.first_title = "库中";
    for (const auto& game : shell.library.games) {
      if (shelves.first.size() >= 20) break;
      shelves.first.push_back(&game);
    }
  }
  if (shelves.first.size() > 20) shelves.first.resize(20);
  return shelves;
}

bp::HomeView HomeViewFor(Shell& shell, const HomeShelves& shelves) {
  bp::HomeView view;
  view.frame = FrameFor(shell, bp::kHome);
  view.first_title = shelves.first_title;
  for (const auto* game : shelves.first) view.first.push_back(CoverFor(shell, *game));
  for (const auto* game : shelves.second) view.second.push_back(CoverFor(shell, *game));
  view.shelf = shell.home_shelf;
  view.index = shell.home_index[shell.home_shelf];
  view.empty_second = shell.library.games.empty() ? "此账号没有含 Windows 内容的游戏。"
                                                  : "尚未安装游戏。从库中选择一个进行安装。";
  view.big_picture = shell.big_picture;
  return view;
}

// ---- a modal message and a yes/no question, over the current screen ----
bool Confirm(const std::string& label, const std::string& title, const std::string& text, const std::string& yes,
             const std::string& no, bool warn, int focus = 0) {
  for (;;) {
    Present([&](bp::Painter& p) {
      bp::MessageView view;
      view.label = label;
      view.title = title;
      view.text = text;
      view.warn = warn;
      view.buttons = {yes, no};
      view.focus = focus;
      view.hints = {{bp::kCross, "", focus == 0 ? yes : no}, {bp::kNoButton, bp::kLeftRight, "选择"}, {bp::kCircle, "", no}};
      bp::DrawMessage(p, view);
    });
    const unsigned button = steam_ui_wait(STEAM_UI_CROSS | STEAM_UI_CIRCLE | STEAM_UI_LEFT | STEAM_UI_RIGHT);
    if (button == STEAM_UI_LEFT || button == STEAM_UI_RIGHT) focus = 1 - focus;
    else return button == STEAM_UI_CROSS && focus == 0;
  }
}

void Splash(const std::string& what, int percent = -1) {
  Present([&](bp::Painter& p) { bp::DrawSplash(p, what, percent); });
}

// ---- Play: the game's launch entry through Explorer's bridge (platform/ps4/pw_shell_open.h) ----
int LaunchReply(unsigned token, unsigned* value) {
  std::string text;
  int error = 0;
  if (!ReadAll(std::string(kTitleLaunchDir) + "/title-launch-reply", &text, &error)) return 0;
  unsigned got_token = 0, got_value = 0;
  char word[16] = {0};
  if (sscanf(text.c_str(), "%u %15s %u", &got_token, word, &got_value) < 2 || got_token != token) return 0;
  *value = got_value;
  if (!strcmp(word, "started")) return 1;
  if (!strcmp(word, "ended")) return 2;
  if (!strcmp(word, "failed")) return -1;
  return 0;
}

bool LaunchThroughExplorer(const orbisdesk::LaunchEntry& entry, unsigned* token);

constexpr char kValveHostExe[] = "/data/wine-prefix/drive_c/orbis/steam/steam-host.exe";
// the host's handshake files (steam_valve_host.h): DATA_DIR, which the host sees as Z:\orbisdesk\steam
constexpr char kSteamHostStateDir[] = DATA_DIR;

bool WaitForGuestCommand(unsigned token) {
  for (int waited = 0; waited < 80; ++waited) {
    unsigned value = 0;
    const int state = LaunchReply(token, &value);
    if (state == 2) return value == 0;
    if (state < 0) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  return false;
}

bool PrepareSteamHostProfile() {
  orbisdesk::LaunchEntry entry;
  entry.ok = true;
  entry.image = "C:\\orbis\\steam-open.exe";
  entry.arguments = "--prepare-steam-host";
  entry.directory = "C:\\orbis";
  unsigned token = 0;
  return LaunchThroughExplorer(entry, &token) && WaitForGuestCommand(token);
}

bool WriteSteamAppId(const std::string& path, std::uint32_t app) {
  const std::string value = std::to_string(app) + "\n";
  std::string have;
  int error = 0;
  if (ReadAll(path, &have, &error) && have == value) return true;
  return WriteText(path, value, 0644);
}

bool WriteSteamAppIdFiles(const orbisdesk::LaunchEntry& entry, std::uint32_t app) {
  const auto image = orbisdesk::WindowsToUnix(entry.image);
  const auto directory = orbisdesk::WindowsToUnix(entry.directory);
  if (image.empty() || directory.empty()) return false;
  const auto slash = image.find_last_of('/');
  if (slash == std::string::npos) return false;
  const bool image_ok = WriteSteamAppId(image.substr(0, slash) + "/steam_appid.txt", app);
  const bool directory_ok = WriteSteamAppId(directory + "/steam_appid.txt", app);
  return image_ok && directory_ok;
}

// A Steam2-era game (Dreamfall, app 6300; 05.60 run-0202) loads "steam.dll" by name for SteamStartup and
// SteamIsAppSubscribed, and says it failed to find Steam when no folder it searches has one (status c0000135). The
// Online client's own Steam.dll, in kValveClientFolder, still exports that API and talks to the running client, but
// the game only searches its own folder and the system's. Online mode copies it beside a 32-bit executable (the
// client's Steam.dll is 32-bit) whose folder has no steam.dll, when the game's folder tree has no steam_api.dll/
// steam_api64.dll (a Steam game without steam_api is of that era; a launcher in the root may start a game in bin/)
// or the executable names steam.dll. Dreamfall's executable is packed and builds the name at run time (05.62
// run-0206: no "steam" in its bytes), so the folder decides for it. Hardware: Dreamfall loaded with that copy. A
// steam.dll the game ships is set aside (kLegacySteamDllAside) and replaced too: Rag Doll Kung Fu's own 2005
// steam.dll said "Error starting Steam: Missing interface" with today's client, and ran with the client's (06.03
// run-0200). The copy is recorded in kLegacySteamDllMarker, refreshed when the client's changes, and removed when the
// game starts in another mode, the game's own put back (RemoveLegacySteamDll). Names match as Windows matches them,
// case ignored.
constexpr char kLegacySteamDllMarker[] = "orbisdesk-steam-dll.folder";
constexpr char kLegacySteamDllAside[] = ".orbisdesk-game";

bool Is32BitPe(const std::string& path) {
  const int fd = open(path.c_str(), O_RDONLY);
  if (fd < 0) return false;
  char header[4096];
  const ssize_t got = read(fd, header, sizeof(header));
  close(fd);
  if (got < 0x40 || header[0] != 'M' || header[1] != 'Z') return false;
  std::uint32_t pe = 0;
  memcpy(&pe, header + 0x3c, 4);
  if (pe > static_cast<std::uint32_t>(got) - 6 || memcmp(header + pe, "PE\0\0", 4)) return false;
  std::uint16_t machine = 0;
  memcpy(&machine, header + pe + 4, 2);
  return machine == 0x14c;
}

// The entry of `folder` that is `name` with case ignored; "" when there is none
std::string FindNoCase(const std::string& folder, const char* name) {
  DIR* listing = opendir(folder.c_str());
  if (!listing) return "";
  std::string found;
  while (dirent* item = readdir(listing))
    if (!strcasecmp(item->d_name, name)) {
      found = item->d_name;
      break;
    }
  closedir(listing);
  return found;
}

// steam_api.dll or steam_api64.dll in `folder` or its subfolders, `depth` levels down
bool TreeHasSteamApi(const std::string& folder, int depth) {
  DIR* listing = opendir(folder.c_str());
  if (!listing) return false;
  bool found = false;
  std::vector<std::string> subfolders;
  while (dirent* item = readdir(listing)) {
    const char* name = item->d_name;
    if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
    if (!strcasecmp(name, "steam_api.dll") || !strcasecmp(name, "steam_api64.dll")) {
      found = true;
      break;
    }
    struct stat info;
    const std::string path = folder + "/" + name;
    if (depth > 0 && !stat(path.c_str(), &info) && S_ISDIR(info.st_mode)) subfolders.push_back(path);
  }
  closedir(listing);
  for (const auto& sub : subfolders)
    if (!found && TreeHasSteamApi(sub, depth - 1)) found = true;
  return found;
}

// "steam.dll" in the executable's bytes, case ignored, not the end of a longer name (xsteam.dll); read in chunks
bool ExecutableNamesSteamDll(const std::string& path) {
  const int fd = open(path.c_str(), O_RDONLY);
  if (fd < 0) return false;
  static const char needle[] = "steam.dll";
  const std::size_t n = sizeof(needle) - 1;
  std::vector<char> buffer(65536 + n);
  buffer[0] = 0;         // the byte before the file's first
  std::size_t kept = 1;  // carried over: a name across two reads, with the byte before it
  bool found = false;
  for (;;) {
    const ssize_t got = read(fd, buffer.data() + kept, buffer.size() - kept);
    if (got <= 0) break;
    const std::size_t size = kept + static_cast<std::size_t>(got);
    for (std::size_t i = 1; !found && i + n <= size; ++i) {
      const char before = buffer[i - 1];
      if ((before >= 'a' && before <= 'z') || (before >= 'A' && before <= 'Z') || (before >= '0' && before <= '9') ||
          before == '_')
        continue;
      std::size_t k = 0;
      while (k < n) {
        const char c = buffer[i + k];
        if ((c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c) != needle[k]) break;
        ++k;
      }
      found = k == n;
    }
    if (found) break;
    const std::size_t carry = size < n ? size : n;
    memmove(buffer.data(), buffer.data() + size - carry, carry);
    kept = carry;
  }
  close(fd);
  return found;
}

// True when the game is of the Steam2 era and a steam.dll is beside its executable now (the client's copy, or the
// game's own when it could not be replaced).
// Such a game also starts without SteamAppId/SteamGameId, as a SteamStub game does: Dreamfall's executable is Steam's
// old DRM wrapper (packed, kernel32 only, the game unpacked after SteamStartup), and with the variables set it waited
// in SteamStartup inside steamclient.dll for good (05.63 run-0212, PWDUMP: steam.dll+0xaf76, SteamStartup). False
// when the copy failed: the game keeps the variables, and the failure is said on screen.
bool ProvideLegacySteamDll(const orbisdesk::LaunchEntry& entry, const std::string& root) {
  const auto image = orbisdesk::WindowsToUnix(entry.image);
  const auto slash = image.find_last_of('/');
  if (root.empty() || image.empty() || slash == std::string::npos || !Is32BitPe(image)) return false;
  const std::string folder = image.substr(0, slash);
  const bool steam_api = TreeHasSteamApi(folder, 0) || TreeHasSteamApi(root, 3);
  const bool names = steam_api && ExecutableNamesSteamDll(image);
  const bool legacy = !steam_api || names;
  const std::string present = FindNoCase(folder, "steam.dll");
  std::string marker;
  int error = 0;
  const bool ours = ReadAll(root + "/" + kLegacySteamDllMarker, &marker, &error) && marker == folder;
  const bool shipped = !present.empty() && !ours;  // the game's own
  note("PWSTEAM online steam_dll needed=%d steam_api=%d names=%d shipped=%d ours=%d", legacy, steam_api, names,
       shipped, ours);
  if (!legacy) return false;
  const std::string client = FindNoCase(kValveClientFolder, "steam.dll");
  std::string dll;
  const bool read = !client.empty() && ReadAll(std::string(kValveClientFolder) + "/" + client, &dll, &error);
  if (!read || dll.empty()) {
    note("PWSTEAM online steam_dll client_read=0 errno=%d", read ? 0 : error);
    if (!present.empty()) return true;  // the game's own, or an older copy
    StorageMessage("STEAM ONLINE\nSTEAM.DLL COULD NOT BE COPIED BESIDE THE GAME. IT MAY SAY IT CANNOT FIND STEAM.");
    return false;
  }
  std::string current;
  if (ours && !present.empty() && ReadAll(folder + "/" + present, &current, &error) && current == dll) return true;
  const std::string own = folder + "/" + present;
  const std::string aside = own + kLegacySteamDllAside;
  if (shipped && rename(own.c_str(), aside.c_str())) {
    note("PWSTEAM online steam_dll aside=0 errno=%d", errno);
    return true;  // the game's own stays
  }
  const bool wrote =
      WriteText(root + "/" + kLegacySteamDllMarker, folder, 0644) && WriteText(folder + "/steam.dll", dll, 0644);
  if (!wrote) {
    unlink((root + "/" + kLegacySteamDllMarker).c_str());
    if (shipped) rename(aside.c_str(), own.c_str());
  }
  note("PWSTEAM online steam_dll copied=%d refreshed=%d aside=%d bytes=%zu", wrote, ours && !present.empty(), shipped,
       dll.size());
  if (!wrote && present.empty())
    StorageMessage("STEAM ONLINE\nSTEAM.DLL COULD NOT BE COPIED BESIDE THE GAME. IT MAY SAY IT CANNOT FIND STEAM.");
  return wrote || !present.empty();
}

// The steam.dll Online mode copied goes when the game starts in another mode (no Valve client runs there for it), and
// the game's own comes back
void RemoveLegacySteamDll(const std::string& root) {
  std::string folder;
  int error = 0;
  if (root.empty() || !ReadAll(root + "/" + kLegacySteamDllMarker, &folder, &error) || folder.empty()) return;
  const bool removed = !unlink((folder + "/steam.dll").c_str()) || errno == ENOENT;
  const std::string aside = FindNoCase(folder, (std::string("steam.dll") + kLegacySteamDllAside).c_str());
  bool restored = true;
  if (removed && !aside.empty())
    restored = !rename((folder + "/" + aside).c_str(),
                       (folder + "/" + aside.substr(0, aside.size() - strlen(kLegacySteamDllAside))).c_str());
  if (removed && restored) unlink((root + "/" + kLegacySteamDllMarker).c_str());
  note("PWSTEAM steam_dll removed=%d restored=%d", removed, !aside.empty() && restored);
}

// ---- Valve's Steam client for Online mode: an entry of its own under Downloads, never fetched by Play ----
constexpr char kValveClientName[] = "在线模式 Steam 客户端";

bool ValveClientDownloading() { return download && download->steam_client && !download->done.load(); }

// Starts the client's download in the background (one download at a time: the caller checked none runs). It shows
// under Downloads with its progress; what it fetched stays when it stops, and the next download resumes it.
void StartValveClientDownload(Context& context) {
  download = std::make_unique<Download>();
  Download* d = download.get();
  d->steam_client = true;
  d->name = kValveClientName;
  d->root = kValveClientFolder;
  d->drive = "INTERNAL";
  const std::string ca = context.ca;
  d->work = [d, ca] {
    // its own HTTP client: one thread owns each (http_client.h), and the screens keep theirs
    playden::steam::HttpClient http(ca);
    orbisdesk::steamclient::ValveClientProgress progress;
    progress.total = &d->progress.total_bytes;
    progress.done = &d->progress.done_bytes;
    progress.fetched = &d->progress.fetched_bytes;
    progress.phase = &d->progress.phase;
    const auto client = orbisdesk::steamclient::EnsureValveClient(http, d->cancel, kValveClientFolder, kValveHostExe, progress);
    d->result.ok = client.ok;
    d->result.canceled = !client.ok && d->cancel.load();
    d->result.failure = client.error;
    if (client.ok)
      d->page = "Steam 客户端就绪\nValve 的 Steam 客户端 " + client.version +
                " 已安装并通过校验。\n在线模式的游戏现在可以启动：在游戏页面按开始。";
    else if (!d->result.canceled)
      d->page = "Steam 客户端未安装\n" + Upper(client.error) +
                "。\n在在线模式游戏上按开始会再次提示下载。已下载的内容会保留。";
    note("PWSTEAM valve_client download end ok=%d installed=%d canceled=%d version=%s", client.ok, client.installed_now,
         d->result.canceled, client.version.empty() ? "-" : client.version.c_str());
    d->done = true;
    steam_ui_poke();
  };
  pthread_attr_t attributes;
  pthread_attr_init(&attributes);
  pthread_attr_setstacksize(&attributes, 2 << 20);  // as StartDownload's
  d->threaded = pthread_create(&d->runner, &attributes, DownloadThread, d) == 0;
  pthread_attr_destroy(&attributes);
  note("PWSTEAM valve_client download start threaded=%d", d->threaded);
  if (!d->threaded) {
    d->result.failure = "下载线程无法启动";
    d->done = true;
  }
}

// Play on a game in Online mode without the client: say why it can't start yet, and put the client's download under
// Downloads (now, or queued behind the game downloading) when the user agrees. Nothing downloads without that.
void OfferValveClientDownload(Shell& shell, const Game& game) {
  if (ValveClientDownloading()) {
    note("PWSTEAM valve_client play_blocked=downloading");
    StorageMessage("Steam 在线\n" + game.name + "\nValve 的 Steam 客户端仍在下载：" +
                   Percent(download->Permille()) + "。可在下载页查看进度，完成后即可启动游戏。");
    return;
  }
  if (steam_client_queued) {
    note("PWSTEAM valve_client play_blocked=queued");
    StorageMessage("Steam 在线\n" + game.name + "\nValve 的 Steam 客户端已排在下载队列，将在 " +
                   Upper(download ? download->name : std::string("当前下载")) +
                   " 之后开始。完成后即可启动游戏。");
    return;
  }
  const bool busy = DownloadRunning();
  const std::string text =
      game.name + " 设为 Steam 在线模式，会在游戏旁运行 Valve 的 Steam 客户端。在线模式启动游戏前，需先下载一次该客户端（约 60 MB）。" +
      (busy ? download->name + " 正在下载，客户端会在下载队列中等候并在其后开始。"
            : std::string("下载会在后台进行，可继续使用 Steam。"));
  note("PWSTEAM valve_client play_blocked=missing busy=%d", busy);
  if (!Confirm("Steam 在线", "先下载 Steam 客户端", text, busy ? "加入下载队列" : "下载",
               "暂不", false)) {
    note("PWSTEAM valve_client offer=declined");
    return;
  }
  if (busy) {
    steam_client_queued = &shell.context;
    note("PWSTEAM valve_client offer=queued");
  } else {
    StartValveClientDownload(shell.context);
    note("PWSTEAM valve_client offer=started");
  }
}

bool ReuseSteamHostLocked(Shell& shell, const Game& game);

bool StartSteamHost(Shell& shell, const Game& game) {
  if (shell.session.steam_id == 0 || shell.session.account_name.empty() || shell.session.refresh_token.empty()) {
    StorageMessage("STEAM ONLINE\nSIGN IN TO STEAM AGAIN BEFORE STARTING THIS GAME.");
    return false;
  }
  // the client installed and whole, checked on the console only: Play never downloads it
  if (!orbisdesk::PathExists(kValveHostExe)) {
    note("PWSTEAM valve_host exe_present=0");
    StorageMessage("Steam 在线\nOrbisDesk 的 Steam 宿主不在 C:\orbis\steam 中。请重新安装 OrbisDesk 运行时。");
    return false;
  }
  // a host that stayed from the last game: no client check, handoff or sign-in again (its client was checked when
  // it started)
  std::lock_guard<std::mutex> hold(steam_host_lock);
  if (steam_host.active) {
    // one game at a time on the account's host
    if (steam_host.in_use) {
      note("PWSTEAM valve_host reuse=0 in_use=1 app=%u", game.app);
      StorageMessage("STEAM ONLINE\nANOTHER GAME IS STILL USING STEAM ONLINE. CLOSE IT FIRST.");
      return false;
    }
    if (ReuseSteamHostLocked(shell, game)) return true;
  }
  const auto client = orbisdesk::steamclient::InstalledValveClient(kValveClientFolder, kValveHostExe);
  if (!client.ok || ValveClientDownloading()) {
    OfferValveClientDownload(shell, game);
    return false;
  }
  note("PWSTEAM valve_client ready=1 version=%s", client.version.c_str());
  if (!orbisdesk::steamhost::PrepareStateDir(kSteamHostStateDir)) {
    StorageMessage("STEAM ONLINE\nTHE PRIVATE STEAM SESSION FOLDER COULD NOT BE PREPARED.");
    return false;
  }
  // the bar fills with the time the host may take to sign in: WaitForReady's 150 s, longer than the host's own 120 s
  // sign-in (native/steam/patches-playden-ps4/0002) and its 10 s ownership wait. 100% at 150 s
  constexpr int kHostReadyMs = 150'000;
  const auto splash_start = std::chrono::steady_clock::now();
  int splash_percent = -1;
  const auto splash = [&] {
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - splash_start).count();
    const int percent = static_cast<int>(std::min<long long>(100, ms * 100 / kHostReadyMs));
    if (percent == splash_percent) return;
    splash_percent = percent;
    Splash("正在准备 Steam 在线", percent);
  };
  splash();
  if (!orbisdesk::steamclient::ClearValveClientSignIn(kValveClientFolder)) {
    note("PWSTEAM valve_client saved_sign_in_remove=0");
    StorageMessage("STEAM ONLINE\nTHE PREVIOUS STEAM CLIENT SIGN-IN COULD NOT BE CLEARED.");
    return false;
  }
  const std::string no_sign_in = std::string(kValveClientFolder) + "/steam-host.no-sign-in";
  if (unlink(no_sign_in.c_str()) && errno != ENOENT) {
    note("PWSTEAM valve_client no_sign_in_switch_remove=0 errno=%d", errno);
    StorageMessage("STEAM ONLINE\nTHE STEAM HOST TEST SWITCH COULD NOT BE CLEARED.");
    return false;
  }
  orbisdesk::steamhost::ClearFiles(kSteamHostStateDir);
  if (!orbisdesk::steamhost::WriteSessionHandoff(kSteamHostStateDir, game.app, shell.session.steam_id,
                                                 shell.session.account_name, shell.session.refresh_token,
                                                 client.client_sha256)) {
    StorageMessage("STEAM ONLINE\nTHE PRIVATE SESSION HANDOFF COULD NOT BE WRITTEN.");
    return false;
  }
  if (!PrepareSteamHostProfile()) {
    orbisdesk::steamhost::ClearFiles(kSteamHostStateDir);
    note("PWSTEAM valve_host profile=separate failed=1");
    StorageMessage("STEAM ONLINE\nTHE HEADLESS STEAM HOST COULD NOT BE PREPARED.");
    return false;
  }
  orbisdesk::LaunchEntry host;
  host.ok = true;
  host.image = "Z:\\orbisdesk\\steam-client\\client\\steam.exe";
  host.directory = "Z:\\orbisdesk\\steam-client\\client";
  unsigned token = 0;
  if (!LaunchThroughExplorer(host, &token)) {
    orbisdesk::steamhost::ClearFiles(kSteamHostStateDir);
    note("PWSTEAM valve_host request_write=0 errno=%d", errno);
    StorageMessage("STEAM ONLINE\nTHE HEADLESS STEAM HOST COULD NOT BE STARTED.");
    return false;
  }
  int exit_state = 0;
  std::string failure;
  const auto ready = orbisdesk::steamhost::WaitForReady(kSteamHostStateDir, kHostReadyMs, [&] {
    splash();  // called every 100 ms; redraws only when the percentage moves
    unsigned value = 0;
    exit_state = LaunchReply(token, &value);
    return exit_state == 2 || exit_state < 0;
  }, &failure);
  switch (ready) {
    case orbisdesk::steamhost::Ready::kOk:
      steam_host.active = steam_host.in_use = true;
      steam_host.steam_id = shell.session.steam_id;
      note("PWSTEAM valve_host ready=1 version=%s", client.version.c_str());
      return true;
    case orbisdesk::steamhost::Ready::kFailed:
      note("PWSTEAM valve_host ready=0 result=failed");
      orbisdesk::steamhost::ClearFiles(kSteamHostStateDir);
      StorageMessage("STEAM ONLINE\n" + failure);
      return false;
    case orbisdesk::steamhost::Ready::kExited:
      note("PWSTEAM valve_host exited_before_ready=1 state=%d", exit_state);
      orbisdesk::steamhost::ClearFiles(kSteamHostStateDir);
      StorageMessage("STEAM ONLINE\nTHE HEADLESS STEAM HOST EXITED BEFORE SIGN-IN.");
      return false;
    case orbisdesk::steamhost::Ready::kTimeout:
      break;
  }
  note("PWSTEAM valve_host ready=0 timeout=1");
  orbisdesk::steamhost::Stop(kSteamHostStateDir, 10'000);
  StorageMessage("STEAM ONLINE\nSTEAM DID NOT SIGN IN IN TIME. CHECK THE STEAM HOST LOG.");
  return false;
}

// with steam_host_lock held: the host logs off and exits (a host that stopped answering is only forgotten)
void StopSteamHostLocked(const char* why) {
  if (!steam_host.active) return;
  bool signed_in = false;
  const bool alive = orbisdesk::steamhost::HostAlive(kSteamHostStateDir, kHostAliveWaitMs, &signed_in);
  const bool stopped = orbisdesk::steamhost::Stop(kSteamHostStateDir, alive ? 10'000 : 1'000);
  steam_host = {};
  note("PWSTEAM valve_host stopped=%d why=%s alive=%d", stopped, why, alive);
}

void StopSteamHostNow(const char* why) {
  std::lock_guard<std::mutex> hold(steam_host_lock);
  StopSteamHostLocked(why);
}

bool SteamHostInUse() {
  std::lock_guard<std::mutex> hold(steam_host_lock);
  return steam_host.active && steam_host.in_use;
}

// Every 5 s: an idle host stops after kHostIdleStopS, and one that stopped answering (it died, or the title's
// second process went) is forgotten, so the next game starts a new one. Only tries the lock: a start or a game switch
// in progress is left alone.
void HostWatchdog() {
  int missed = 0;  // checks in a row without a moving tick: two make it dead (a busy host may miss one)
  for (;;) {
    std::this_thread::sleep_for(std::chrono::seconds(5));
    std::unique_lock<std::mutex> hold(steam_host_lock, std::try_to_lock);
    if (!hold.owns_lock()) continue;
    if (!steam_host.active || steam_host.in_use) {
      missed = 0;
      continue;
    }
    bool signed_in = false;
    const bool alive = orbisdesk::steamhost::HostAlive(kSteamHostStateDir, kHostAliveWaitMs, &signed_in);
    missed = alive ? 0 : missed + 1;
    if (!alive) note("PWSTEAM valve_host alive=0 missed=%d", missed);
    const auto idle = std::chrono::steady_clock::now() - steam_host.idle_since;
    if (missed >= 2) StopSteamHostLocked("not_answering");
    else if (alive && idle >= std::chrono::seconds(kHostIdleStopS)) StopSteamHostLocked("idle");
    if (!steam_host.active) missed = 0;
  }
}

// The game it started has ended (or never started): the host stays, signed in, for the next one.
void ReleaseSteamHost() {
  static std::once_flag watchdog;
  std::lock_guard<std::mutex> hold(steam_host_lock);
  if (!steam_host.active || !steam_host.in_use) return;
  steam_host.in_use = false;
  steam_host.idle_since = std::chrono::steady_clock::now();
  std::call_once(watchdog, [] { std::thread(HostWatchdog).detach(); });
  note("PWSTEAM valve_host idle=1 stops_after_s=%d", kHostIdleStopS);
}

// with steam_host_lock held, the host active and idle: the next game through it when it is up and signed in with
// this account; otherwise it stops and false (a new one starts, as before)
bool ReuseSteamHostLocked(Shell& shell, const Game& game) {
  bool signed_in = false;
  const bool alive = orbisdesk::steamhost::HostAlive(kSteamHostStateDir, kHostAliveWaitMs, &signed_in);
  const bool same_account = steam_host.steam_id == shell.session.steam_id;
  note("PWSTEAM valve_host reuse alive=%d signed_in=%d same_account=%d app=%u", alive, signed_in, same_account, game.app);
  if (alive && signed_in && same_account) {
    Splash("正在启动 Steam 在线");
    std::string failure;
    const bool asked = orbisdesk::steamhost::RequestNextGame(kSteamHostStateDir, game.app);
    const auto ready = asked ? orbisdesk::steamhost::WaitForReady(kSteamHostStateDir, kHostNextGameMs, nullptr, &failure)
                             : orbisdesk::steamhost::Ready::kFailed;
    if (ready == orbisdesk::steamhost::Ready::kOk) {
      steam_host.in_use = true;
      note("PWSTEAM valve_host reused=1 app=%u", game.app);
      return true;
    }
    note("PWSTEAM valve_host reused=0 asked=%d timeout=%d", asked, ready == orbisdesk::steamhost::Ready::kTimeout);
  }
  StopSteamHostLocked("not_reusable");
  return false;
}

bool LaunchThroughExplorer(const orbisdesk::LaunchEntry& entry, unsigned* token) {
  const std::string dir = kTitleLaunchDir;
  mkdir(dir.c_str(), 0777);
  unlink((dir + "/title-launch-reply").c_str());
  std::string hex;
  if (!RandomHex(4, &hex)) hex = std::to_string(time(nullptr));
  *token = static_cast<unsigned>(strtoul(hex.c_str(), nullptr, 16) & 0x7fffffffu) | 1u;
  // the lines Explorer reads: image, command line, folder, token (UTF-8), the environment line (empty when none) and
  // "play": the user chose Play, so a program that must run on its own relaunches without a second dialog
  // (platform/ps4/pw_shell_open.h; that dialog sat behind this window, MDK run-0126)
  const std::string command = "\"" + entry.image + "\"" + (entry.arguments.empty() ? "" : " " + entry.arguments);
  const std::string text = entry.image + "\n" + command + "\n" + entry.directory + "\n" + std::to_string(*token) + "\n" +
                           entry.environment + "\nplay\n";
  const std::string temp = dir + "/title-launch.tmp";
  const int fd = open(temp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
  if (fd < 0) {
    note("PWSTEAM launch request_open=0 token=%u errno=%d", *token, errno);
    return false;
  }
  const bool written = write(fd, text.data(), text.size()) == static_cast<ssize_t>(text.size()) && fsync(fd) == 0;
  const int write_error = written ? 0 : errno;
  close(fd);
  chmod(temp.c_str(), 0666);
  const int renamed = written ? rename(temp.c_str(), (dir + "/title-launch").c_str()) : -1;
  const int rename_error = renamed ? errno : 0;
  note("PWSTEAM launch request token=%u written=%d write_errno=%d renamed=%d rename_errno=%d image=%s",
       *token, written, write_error, renamed == 0, rename_error, entry.image.c_str());
  return written && renamed == 0;
}

int OpenPrograms() { return pw_hw_open_programs ? pw_hw_open_programs() : -1; }

// ---- the prefix's Steam registration (2026-11-25) ----
// A game's own Steam emulator writes itself into the prefix as Steam (HKCU Valve\Steam, ActiveProcess's client DLL,
// steam://) and leaves SteamAppId set for whatever starts next; on hardware AC2's SteamStub then opened GTA IV's
// repack launcher. C:\orbis\steam-open.exe --register (native/steam/orbis_steam_open.c) puts OrbisDesk back:
// itself as Steam's executable and steam:// handler, ActiveProcess with no running client (OrbisDesk has no Windows
// Steam client), the Steam variables cleared. Run through Explorer's bridge when the client opens and before Play.
constexpr char kRegistryResult[] = DATA_DIR "/registry-owner.txt";

// ubisoft_only (2026-12-03): "--ubisoft", for a Valve Steam (Online) game, whose Steam registration is the Valve
// host's: only Ubisoft's launcher key, which names OrbisDesk's offline stand-ins for the few games that need them
// (orbis_steam_open.c register_ubisoft) and is taken out for any other. "--register" does the same with the rest.
void ClaimSteamRegistration(std::uint32_t app, bool wait, bool ubisoft_only = false) {
  if (!InOrbisDesk()) return;
  orbisdesk::LaunchEntry entry;
  entry.ok = true;
  entry.image = "C:\\orbis\\steam-open.exe";
  entry.arguments = (ubisoft_only ? "--ubisoft " : "--register ") + std::to_string(app);
  entry.directory = "C:\\orbis";
  unlink(kRegistryResult);
  unsigned token = 0;
  if (!LaunchThroughExplorer(entry, &token)) {
    note("PWSTEAM registry request_write=0 errno=%d", errno);
    return;
  }
  if (!wait) {
    trace_note("PWSTEAM registry request=sent wait=0");
    return;
  }
  // Explorer's watcher looks twice a second; the helper only writes a few keys
  int state = 0;
  unsigned value = 0;
  for (int waited = 0; waited < 80; ++waited) {
    state = LaunchReply(token, &value);
    if (state == 2 || state < 0) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  std::string result;
  int error = 0;
  if (state == 2 && ReadAll(kRegistryResult, &result, &error)) {
    while (!result.empty() && (result.back() == '\n' || result.back() == '\r')) result.pop_back();
    note("PWSTEAM registry %s", result.c_str());  // owners and counts only (orbis_steam_open.c)
  } else {
    note("PWSTEAM registry state=%d value=%u result=%d", state, value, state == 2);
  }
}

// While the game Play started is in front: the client hidden, the game with the pad. Back when the game and
// whatever it started have ended (a launcher may end before its game: the title's list of open programs
// says), or when the overlay menu or Start asks for Steam. True when the game has ended.
bool WaitForGame(Shell& shell) {
  steam_ui_hide();
  const auto start = std::chrono::steady_clock::now();
  bool seen = false;
  int quiet_ms = 0;
  bool ended = false;
  for (;;) {
    steam_ui_wait_for(0, 250);
    if (steam_ui_show_requested()) break;
    if (!CollectDownload(shell.installs, false)) {
    }
    const int programs = OpenPrograms();
    unsigned value = 0;
    const int state = LaunchReply(shell.running_token, &value);
    if (programs > shell.running_baseline) seen = true;
    bool gone;
    if (programs < 0) gone = state == 2;                                  // no list: Explorer's word
    else if (!seen) gone = state == 2 && programs <= shell.running_baseline;  // never listed: Explorer's word, checked
    else gone = programs <= shell.running_baseline;
    quiet_ms = gone ? quiet_ms + 250 : 0;
    if (quiet_ms >= 1500) {
      ended = true;
      break;
    }
  }
  const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - start).count();
  note("PWSTEAM play %s seconds=%lld seen=%d", ended ? "ended" : "shown_over_game", static_cast<long long>(seconds), seen);
  if (ended) {
    shell.running_app = 0;
    ReleaseSteamHost();
    // a tile's steam-open waits for this word: the title ends with it
    if (shell.online_token) OnlineReply(shell.online_token, "ended");
    shell.online_token = 0;
  }
  steam_ui_unhide();
  return ended;
}

// What a start through Explorer came to: started, ended, how long it ran, and Explorer's last reply value (the
// exit code once it ended).
struct LaunchOutcome {
  bool started = false, ended = false;
  long long seconds = 0;
  int state = 0;
  unsigned value = 0;
};
LaunchOutcome LaunchAndWait(Shell& shell, const Game& game, const orbisdesk::LaunchEntry& entry,
                            bool claim_registration = true);

// ---- full emulation for SteamStub games (the approved review of 2026-11-25) ----
// SteamStub looks for a running Steam client; OrbisDesk's is native. Opted in per game, Play starts the game
// through gbe_fork's ColdClient loader (C:\orbis\steam\coldclient, tools/build-steam-hosted.py), whose experimental
// steamclient.dll the game then loads itself through ActiveProcess, which the loader sets while it runs. No
// remote injection. An additional per-EXE opt-in loads a guarded startup addon before the entry point.
// It changes memory only; it never rewrites the EXE. Experimental: it may not start, and other launchers a
// game needs (Ubisoft, Rockstar) are not provided.
constexpr char kColdClientFile[] = ".orbisdesk-coldclient.txt";  // in the game's folder: the choice and the last run
#ifdef STEAM_HOST
constexpr char kColdClientDir[] = "wine-prefix/drive_c/orbis/steam/coldclient";
#else
constexpr char kColdClientDir[] = "/data/wine-prefix/drive_c/orbis/steam/coldclient";
#endif
constexpr char kColdClientWindows[] = "C:\\orbis\\steam\\coldclient";

struct ColdClientState {
  bool on = false;
  bool compatibility = false;
  long long last_seconds = -1;
  unsigned last_code = 0;
};

ColdClientState ReadColdClient(const std::string& root) {
  ColdClientState state;
  std::string text;
  int error = 0;
  if (!ReadAll(root + "/" + kColdClientFile, &text, &error)) return state;
  state.on = text.rfind("on", 0) == 0;
  state.compatibility = state.on && text.find("\ncompatibility=steamstub\n") != std::string::npos;
  const auto seconds = text.find("last_seconds=");
  if (seconds != std::string::npos) state.last_seconds = strtoll(text.c_str() + seconds + 13, nullptr, 10);
  const auto code = text.find("last_code=");
  if (code != std::string::npos) state.last_code = static_cast<unsigned>(strtoul(text.c_str() + code + 10, nullptr, 10));
  return state;
}

bool WriteColdClient(const std::string& root, const ColdClientState& state) {
  if (!state.on && state.last_seconds < 0) return !unlink((root + "/" + kColdClientFile).c_str()) || errno == ENOENT;
  std::string text = state.on ? "on\n" : "off\n";
  if (state.on && state.compatibility) text += "compatibility=steamstub\n";
  if (state.last_seconds >= 0)
    text += "last_seconds=" + std::to_string(state.last_seconds) + "\nlast_code=" + std::to_string(state.last_code) + "\n";
  return WriteText(root + "/" + kColdClientFile, text, 0644);
}

bool HasSteamStub(const orbisdesk::InstalledRecord& record) {
  if (record.steamstub) return true;
  for (const auto& check : record.checks)
    if (check.present && check.pe && check.steamstub) return true;
  return false;
}

// a second launcher the game's folder shows it needs (its DLLs, two folders deep): "Ubisoft", "Rockstar" or ""
std::string SecondLauncher(const std::string& root) {
  std::vector<std::pair<std::string, int>> pending = {{root, 2}};
  int looked = 0;
  std::vector<orbisdesk::FolderEntry> entries;
  while (!pending.empty() && looked < 2000) {
    const auto [dir, depth] = pending.back();
    pending.pop_back();
    if (!orbisdesk::ListFolder(dir, {".dll"}, &entries)) continue;
    for (const auto& entry : entries) {
      ++looked;
      const std::string lower = orbisdesk::LowerAscii(entry.name);
      if (lower.rfind("ubiorbitapi", 0) == 0 || lower.rfind("uplay_r1", 0) == 0 || lower.rfind("upc_r", 0) == 0)
        return "Ubisoft";
      if (lower.rfind("socialclub", 0) == 0 || lower == "paul.dll") return "Rockstar";
      if (entry.folder && depth > 0) pending.push_back({dir + "/" + entry.name, depth - 1});
    }
  }
  return "";
}

bool ColdClientFilesReady(bool compatibility = false) {
  for (const char* name : {"steamclient.dll", "steamclient64.dll", "steamclient_loader_x86.exe", "steamclient_loader_x64.exe"})
    if (!orbisdesk::PathExists(std::string(kColdClientDir) + "/" + name)) return false;
  if (compatibility)
    for (const char* name : {"orbisdesk_steamstub_x86.dll", "orbisdesk_steamstub_x64.dll"})
      if (!orbisdesk::PathExists(std::string(kColdClientDir) + "/" + name)) return false;
  return true;
}

// The Wine adapter consumes this exact marker next to the selected executable.
// No arbitrary DLL paths or profile inheritance to other executables.
bool ColdClientCompatibilityProfile(const orbisdesk::LaunchEntry& entry, bool enabled) {
  const auto image = orbisdesk::WindowsToUnix(entry.image);
  if (image.empty()) return false;
  const auto path = image + PW_STEAMSTUB_SUFFIX;
  if (enabled) return WriteText(path, PW_STEAMSTUB_MAGIC, 0644);
  return !unlink(path.c_str()) || errno == ENOENT;
}

// The loader's ini for a start of `game_entry` (Play writes it for each start; a shortcut's launch plan keeps one).
std::string ColdClientIni(std::uint32_t app, const orbisdesk::LaunchEntry& game_entry) {
  return "# OrbisDesk: written for each start of a game with full emulation (native/steam/steam_bigpicture.inc.cpp)\r\n"
         "[SteamClient]\r\nExe=" + game_entry.image + "\r\nExeRunDir=" + game_entry.directory + "\r\nExeCommandLine=" +
         game_entry.arguments + "\r\nAppId=" + std::to_string(app) +
         "\r\nSteamClientDll=steamclient.dll\r\nSteamClient64Dll=steamclient64.dll\r\n"
         "[Injection]\r\nForceInjectSteamClient=0\r\nForceInjectGameOverlayRenderer=0\r\nDllsToInjectFolder=\r\n"
         "IgnoreInjectionError=1\r\nIgnoreLoaderArchDifference=1\r\n"
         "[Persistence]\r\nMode=0\r\n[Debug]\r\nResumeByDebugger=0\r\n";
}

// the loader that matches the architecture of the game's entry
std::string ColdClientLoaderImage(const orbisdesk::InstalledRecord& record, const orbisdesk::LaunchEntry& game_entry) {
  const std::string arch = game_entry.index < record.checks.size() ? record.checks[game_entry.index].arch : record.arch;
  return std::string(kColdClientWindows) + (arch == "x64" ? "\\steamclient_loader_x64.exe" : "\\steamclient_loader_x86.exe");
}

// The loader's ini for this start, and the loader that matches the exe's architecture; false when it can't be set up.
bool SetUpColdClient(const Game& game, const orbisdesk::InstalledRecord& record, const orbisdesk::LaunchEntry& game_entry,
                     orbisdesk::LaunchEntry* loader) {
  const std::string arch = game_entry.index < record.checks.size() ? record.checks[game_entry.index].arch : record.arch;
  const bool x64 = arch == "x64";
  const std::string ini = ColdClientIni(game.app, game_entry);
  const bool compatibility = ReadColdClient(GameRoot(game.app)).compatibility;
  const bool files = ColdClientFilesReady(compatibility);
  const bool wrote = files && ColdClientCompatibilityProfile(game_entry, compatibility) &&
                     WriteText(std::string(kColdClientDir) + "/ColdClientLoader.ini", ini, 0644);
  note("PWSTEAM coldclient setup app=%u arch=%s files=%d ini=%d", game.app, x64 ? "x64" : "x86", files, wrote);
  if (!wrote) return false;
  loader->ok = true;
  loader->index = game_entry.index;
  loader->image = ColdClientLoaderImage(record, game_entry);
  loader->arguments.clear();  // the game's own are in the ini
  loader->directory = kColdClientWindows;
  return true;
}

// ---- each installed game's launch plan (2026-11-26) ----
// What Play would start now, decided here as PlayGame decides it (full emulation, the
// loader that matches the exe), for C:\orbis\steam-open.exe (native/steam/orbis_steam_open.c): a SteamStub game's
// shortcut runs --play <app> (orbisdesk::kLauncherImage), and Steam's URL steam://run/<app>//<args>, which a game's
// launcher opens to have Steam start the game (hardware 2026-11-26: Rockstar's for GTA IV), runs it with the URL's
// arguments. Written for every installed game when the client opens (RefreshAllLaunchPlans), and for one when it is
// installed, before each Play, when its emulation changes, after a move, and by Create shortcuts; a file is
// rewritten only when it changes.
constexpr char kLaunchPlanDir[] = DATA_DIR "/launch";
constexpr char kLaunchModeFile[] = ".orbisdesk-launch-mode.txt";

struct LaunchPlan {
  bool ok = false;
  orbisdesk::LaunchEntry start;  // the program, its arguments and folder
  std::string ini;               // with full emulation: the loader's ini
  std::string message;           // when the game can't start from its shortcut
  bool chosen = false;           // the executable chosen on the game's page (orbisdesk::LaunchOverride)
  bool online = false;           // Valve Steam (Online): "state=online", prepared by this client before it starts
  std::string registry_seed;     // validated title-local seed, imported by steam-open before the first game process
  std::string registry_state;    // title-local one-time state, written by steam-open through Wine's registry API
};

// A title registry seed steam-open still has to import, for Steam installs and imported games: a new one (pending);
// one that failed while the seed is there (retried on every Play, so fixing the file is enough); or one applied to
// another Wine prefix ("applied <id>" with another id: a clean OrbisDesk install whose games stayed on their drive)
bool RegistrySeedArmed(const std::string& root) {
  const std::string state = orbisdesk::RegistrySeedState(root);
  if (state == "pending") return true;
  if (!orbisdesk::PathExists(orbisdesk::RegistrySeedPath(root))) return false;
  if (state == "failed") return true;
  if (state.rfind("applied", 0) != 0) return false;
  const std::string prefix = orbisdesk::RegistrySeedPrefixId();
  return prefix.empty() || state != "applied " + prefix;
}

// A seed steam-open reads on Play: an armed one, or one already applied (2026-12-14). The registry is not durable
// across packages (an older package's install rebuilt system.reg without the keys made on the console, and GOG
// Diablo's launcher lost its key), so steam-open writes back each value of an applied seed the registry no longer
// has; values still there are left as the game changed them.
bool RegistrySeedToApply(const std::string& root) {
  if (RegistrySeedArmed(root)) return true;
  return orbisdesk::PathExists(orbisdesk::RegistrySeedPath(root)) &&
         orbisdesk::RegistrySeedState(root).rfind("applied ", 0) == 0;
}

LaunchPlan PlanLaunch(std::uint32_t app, const orbisdesk::InstalledRecord& record, const std::string& root) {
  LaunchPlan plan;
  if (RegistrySeedToApply(root)) {
    plan.registry_seed = orbisdesk::UnixToWindows(orbisdesk::RegistrySeedPath(root));
    plan.registry_state = orbisdesk::UnixToWindows(orbisdesk::RegistrySeedStatePath(root));
    if (plan.registry_seed.empty() || plan.registry_state.empty()) {
      plan.message = "标题注册表种子所在存储 Wine 无法访问。";
      return plan;
    }
  }
  std::string selected_mode;
  int selected_mode_error = 0;
  if (ReadAll(root + "/" + kLaunchModeFile, &selected_mode, &selected_mode_error)) {
    while (!selected_mode.empty() && (selected_mode.back() == '\n' || selected_mode.back() == '\r'))
      selected_mode.pop_back();
  }
  if (selected_mode == "online") {
    // steam-open asks this client to prepare it (the account stays here: OnlineRequest), then starts the entry
    const auto entry = orbisdesk::ChooseLaunchEntry(record.launches, record.checks, root, record.language, true);
    plan.chosen = entry.chosen;
    if (!entry.ok) {
      plan.message = "没有可启动的 Windows 可执行文件（" + entry.skipped + "）。";
      return plan;
    }
    plan.ok = plan.online = true;
    plan.start = entry;
    return plan;
  }
  const auto cold = ReadColdClient(root);
  const bool full_emulation = cold.on;  // the game's launch mode (LaunchModeMenu), SteamStub or not
  if (record.steamstub && !full_emulation && !orbisdesk::ReadLaunchOverride(root).set) {
    plan.message = "此游戏受 SteamStub DRM 保护。请在 Steam 大图模式的启动模式中选择 Valve Steam（在线），然后重新启动。";
    return plan;
  }
  const auto entry = orbisdesk::ChooseLaunchEntry(record.launches, record.checks, root, record.language, full_emulation);
  plan.chosen = entry.chosen;
  if (!entry.ok) {
    plan.message = "There is no Windows executable to start (" + entry.skipped + ").";
    return plan;
  }
  if (!ColdClientCompatibilityProfile(entry, full_emulation && cold.compatibility)) {
    plan.message = "可执行文件启动兼容性配置保存失败。";
    return plan;
  }
  if (!full_emulation) {
    plan.ok = true;
    plan.start = entry;
    return plan;
  }
  if (!ColdClientFilesReady(cold.compatibility)) {
    plan.message = "无法搭建完整模拟：C:\\orbis\\steam 缺少相关文件。请更新 OrbisDesk。";
    return plan;
  }
  plan.ok = true;
  plan.ini = ColdClientIni(app, entry);
  plan.start.ok = true;
  plan.start.image = ColdClientLoaderImage(record, entry);
  plan.start.directory = kColdClientWindows;
  return plan;
}

bool RefreshLaunchPlan(std::uint32_t app) {
  const std::string base = std::string(kLaunchPlanDir) + "/" + std::to_string(app);
  const std::string root = GameRoot(app);
  orbisdesk::InstalledRecord record;
  if (root.empty() || !orbisdesk::ReadInstallRecord(root, &record)) {
    unlink((base + ".plan").c_str());
    unlink((base + ".ini").c_str());
    return false;
  }
  const auto plan = PlanLaunch(app, record, root);
  // a Cloud game in the other modes: steam-open hands it to this client too (ServeOnlineRequest), for its Cloud sync
  const bool client = plan.ok && !plan.online && CloudRouted(app);
  const char* state = plan.ok ? (plan.online ? "online" : client ? "client" : "ok") : "blocked";
  mkdir(kLaunchPlanDir, 0777);
  // written only when it differs: the client writes every game's at each open
  auto same = [](const std::string& path, const std::string& text) {
    std::string have;
    int error = 0;
    return ReadAll(path, &have, &error) && have == text;
  };
  bool ini = !plan.ini.empty();
  if (ini) ini = same(base + ".ini", plan.ini) || WriteText(base + ".ini", plan.ini, 0644);
  else unlink((base + ".ini").c_str());
  std::string text;
  if (plan.ok && (plan.ini.empty() || ini)) {
    const std::string command =
        "\"" + plan.start.image + "\"" + (plan.start.arguments.empty() ? "" : " " + plan.start.arguments);
    text = std::string("state=") + state + "\nimage=" + plan.start.image + "\ncommand=" + command + "\ndirectory=" + plan.start.directory +
           "\nini=" + (ini ? "1" : "0") + "\nchosen=" + (plan.chosen ? "1" : "0") + "\n";  // (steam-open reads by key)
    if (!plan.registry_seed.empty()) text += "registry_seed=" + plan.registry_seed + "\nregistry_state=" + plan.registry_state + "\n";
  } else {
    text = "state=blocked\nmessage=" + (plan.ok ? std::string("加载器设置保存失败。") : plan.message) + "\n";
  }
  if (same(base + ".plan", text)) return false;
  const bool saved = WriteText(base + ".plan", text, 0644);
  note("PWSTEAM launch_plan app=%u state=%s coldclient=%d chosen=%d saved=%d", app, state, !plan.ini.empty(),
       plan.chosen, saved);
  return true;
}

bool ShortcutThroughLauncher(std::uint32_t app, const std::string& root);
bool PlayGame(Shell& shell, const Game& game, const std::string& extra_arguments = "");
void WriteLaunchModes(const Game& game);

void RefreshAllLaunchPlans(const Library& library) {
  if (!InOrbisDesk()) return;
  std::set<std::uint32_t> cloud;
  for (const auto& game : library.games)
    if (!game.non_steam && game.info.cloud.declared) cloud.insert(game.app);
  RememberCloudApps(cloud);
  int installed = 0, relinked = 0;
  for (const auto& game : library.games) {
    if (game.non_steam || !orbisdesk::KnownInstalledGame(game.app)) continue;
    ++installed;
    WriteLaunchModes(game);  // 05.84: the overlay's STEAM tab for its tile and shortcut
    if (!RefreshLaunchPlan(game.app)) continue;
    // the plan changed (a Cloud game now goes through steam-open, or no longer): its shortcuts follow
    const std::string root = GameRoot(game.app);
    orbisdesk::InstalledRecord record;
    if (root.empty() || !orbisdesk::ReadInstallRecord(root, &record)) continue;
    orbisdesk::InstallResult links;
    links.ok = true;
    links.launches = record.launches;
    links.checks = record.checks;
    orbisdesk::WriteGameShortcuts(game.app, game.name, links, root, record.language, "",
                                  ShortcutThroughLauncher(game.app, root));
    ++relinked;
  }
  trace_note("PWSTEAM launch_plans installed=%d relinked=%d", installed, relinked);
}

// ---- Settings: Create shortcuts (2026-11-26) ----
// OrbisDesk installed again over kept games leaves them without their Desktop and Start menu links; this writes them
// for every installed Steam game at once, as an install does (WriteGameShortcuts, the SteamStub games' launch plans
// too), instead of a Verify per game. A link of the same name is replaced; nothing else of the game is touched.
void CreateAllShortcuts(Shell& shell) {
  if (!Confirm("创建快捷方式", "创建快捷方式",
               "为所有已安装的 Steam、Epic、GOG 游戏重新在桌面和开始菜单 » 程序 » Steam / Epic Games / GOG 中创建快捷方式。"
               "同名快捷方式会被替换；游戏文件不会改动。",
               "创建", "取消", false, 0))
    return;
  Splash("正在创建快捷方式");
  int games = 0, made = 0, launchers = 0, none = 0, failed = 0;
  bool prefix = true;
  for (const auto& game : shell.library.games) {
    if (game.epic || game.gog) {  // steam-open --store <app>: started as the game's PLAY starts it
      const auto links = game.epic ? EpicShortcutsFor(shell, game) : GogShortcutsFor(shell, game);
      if (links.skipped == "not installed") continue;
      ++games;
      if (!links.prefix) {
        prefix = false;
        break;
      }
      if (!links.desktop.empty() || !links.start.empty()) ++made;
      else if (links.failed) ++failed;
      else ++none;
      continue;
    }
    if (game.non_steam) continue;
    const std::string root = GameRoot(game.app);
    orbisdesk::InstalledRecord record;
    if (root.empty() || !orbisdesk::ReadInstallRecord(root, &record)) continue;
    ++games;
    orbisdesk::InstallResult installed;
    installed.ok = true;
    installed.launches = record.launches;
    installed.checks = record.checks;
    const auto links = orbisdesk::WriteGameShortcuts(game.app, game.name, installed, root, record.language, "",
                                                     ShortcutThroughLauncher(game.app, root));
    if (!links.prefix) {
      prefix = false;
      break;
    }
    RefreshLaunchPlan(game.app);
    if (!links.desktop.empty() || !links.start.empty()) {
      ++made;
      launchers += links.launcher;
    } else if (links.failed) {
      ++failed;
    } else {
      ++none;
    }
  }
  note("PWSTEAM shortcuts_all games=%d made=%d launchers=%d none=%d failed=%d prefix=%d", games, made, launchers, none,
       failed, prefix);
  std::string page = "CREATE SHORTCUTS\n";
  if (!prefix) page += "OrbisDesk 未安装在本机：未创建任何快捷方式。";
  else if (!games) page += "本机及其已连接磁盘上未安装任何 Steam、Epic 或 GOG 游戏。";
  else {
    page += std::to_string(made) + " / " + std::to_string(games) + " 个已安装游戏的快捷方式已重新创建。";
    if (none) page += "\n" WARN_LINE + std::to_string(none) + " 个没有可由快捷方式启动的 Windows 可执行文件。";
    if (failed) page += "\n" WARN_LINE + std::to_string(failed) + " 个写入失败。";
  }
  StorageMessage(page);
}

// ---- launch modes (the approved review of 2026-11-26) ----
// Triangle on an installed Steam game's page chooses how Play starts it: Direct (the game's own Steam files), the
// Steam API emulator (gbe_fork's steam_api), full emulation (gbe_fork's ColdClient loader), or Valve Steam Online
// (Playden's pinned real-client host). Desktop and Start shortcuts follow modes they can run; Online requires the
// live signed-in Big Picture session. The mode is the game's
// own launch-mode marker plus the existing emulator and ColdClient state, so a game keeps its choice across runs;
// the recommended one is only marked. Online mode runs Valve's official client host and passes Steam's own
// entitlement checks. Nothing bypasses a publisher launcher or an ownership check.
enum LaunchMode { kModeDirect = 0, kModeApi = 1, kModeCold = 2, kModeCompat = 3, kModeOnline = 4, kModeCount = 5 };
const char* const kModeNames[] = {"direct", "api", "coldclient", "compat", "online"};
const char* const kModeLabels[] = {"直接启动", "Steam API 模拟器", "完整模拟（ColdClient）",
                                   "ColdClient + SteamStub 兼容", "Valve Steam（在线）"};

int CurrentLaunchMode(const std::string& root) {
  std::string saved;
  int error = 0;
  if (ReadAll(root + "/" + kLaunchModeFile, &saved, &error)) {
    while (!saved.empty() && (saved.back() == '\n' || saved.back() == '\r')) saved.pop_back();
    if (saved == "online") return kModeOnline;
  }
  const auto cold = ReadColdClient(root);
  if (cold.on) return cold.compatibility ? kModeCompat : kModeCold;
  return orbisdesk::EmulatorEnabled(root) ? kModeApi : kModeDirect;
}

bool ApiEmulatorPossible(const orbisdesk::InstalledRecord& record) {
  return record.format >= 2 && !record.steam_api_paths.empty();
}

// A game listed in steam_known_games.h: its mode (kModeNames), -1 when not listed
int KnownLaunchMode(std::uint32_t app) {
  if (const char* name = orbisdesk::KnownLaunchModeName(app))
    for (int mode = 0; mode < kModeCount; ++mode)
      if (!strcmp(name, kModeNames[mode])) return mode;
  return -1;
}

// A listed game: its mode (steam_known_games.h). SteamStub: explicit startup compatibility; Steam API: the
// emulator; else Direct
int RecommendedLaunchMode(const orbisdesk::InstalledRecord& record) {
  if (const int known = KnownLaunchMode(record.app); known >= 0) return known;
  if (HasSteamStub(record)) return kModeOnline;
  if (record.steam_api && ApiEmulatorPossible(record)) return kModeApi;
  return kModeDirect;
}

bool UserChoseLaunchMode(const std::string& root) { return orbisdesk::PathExists(root + "/" + kLaunchModeFile); }

void NoteLaunchMode(std::uint32_t app, const std::string& root, const orbisdesk::InstalledRecord& record) {
  trace_note("PWSTEAM launch_mode app=%u mode=%s recommended=%s source=%s", app, kModeNames[CurrentLaunchMode(root)],
       kModeNames[RecommendedLaunchMode(record)], UserChoseLaunchMode(root) ? "user" : "default");
}

// why `mode` can't apply to the game, "" when it can
std::string LaunchModeUnavailable(int mode, const std::string& root, const orbisdesk::InstalledRecord& record) {
  if (mode == kModeOnline) {
    if (!orbisdesk::ChooseLaunchEntry(record.launches, record.checks, root, record.language, true).ok)
      return "没有可启动的 Windows 可执行文件";
    return "";
  }
  if (mode == kModeApi) {
    if (ApiEmulatorPossible(record) || orbisdesk::EmulatorEnabled(root)) return "";
    return record.steam_api && record.format < 2 ? "请先校验游戏" : "游戏没有 steam_api.dll";
  }
  if (mode >= kModeCold) {
    if (mode == kModeCompat && !HasSteamStub(record)) return "游戏不含 SteamStub";
    if (!orbisdesk::ChooseLaunchEntry(record.launches, record.checks, root, record.language, true).ok)
      return "没有可启动的 Windows 可执行文件";
    if (!ColdClientFilesReady(mode == kModeCompat)) return "缺少 ColdClient 或兼容文件";
  }
  return "";
}

// for the shortcuts and tiles: the game's mode starts it through steam-open.exe --play, which runs its launch plan
// (the ColdClient loader, or an Online game prepared by this client first)
bool ShortcutThroughLauncher(std::uint32_t app, const std::string& root) {
  return ReadColdClient(root).on || CurrentLaunchMode(root) == kModeOnline || CloudRouted(app) ||
         RegistrySeedToApply(root);
}

bool LaunchModeMenu(const Game& game, const bp::GameView& page, const orbisdesk::InstalledRecord& record);
bool ApplyLaunchMode(const Game& game, const orbisdesk::InstalledRecord& record, int selected);
int ApplyPendingLaunchMode(const Game& game, bool with_default = true);
std::string LaunchModesPath(std::uint32_t app, const char* suffix);
void AskLibraryRefresh(Shell& shell);

int CloudChoice(const std::string& title, const std::string& text, const std::vector<std::string>& buttons) {
  int focus = 0;
  for (;;) {
    bp::MessageView view;
    view.label = "Steam 云存档";
    view.title = title;
    view.text = text;
    view.buttons = buttons;
    view.focus = focus;
    view.hints = {{bp::kNoButton, bp::kLeftRight, "选择"}, {bp::kCross, "", "确认"},
                  {bp::kCircle, "", "取消"}};
    Present([&](bp::Painter& painter) { bp::DrawMessage(painter, view); });
    const unsigned button = steam_ui_wait(STEAM_UI_CROSS | STEAM_UI_CIRCLE | STEAM_UI_LEFT | STEAM_UI_RIGHT);
    if (button == STEAM_UI_CIRCLE) return -1;
    if (button == STEAM_UI_LEFT || button == STEAM_UI_RIGHT) {
      if (!buttons.empty()) focus = (focus + (button == STEAM_UI_RIGHT ? 1 : static_cast<int>(buttons.size()) - 1)) %
                                    static_cast<int>(buttons.size());
    } else if (button == STEAM_UI_CROSS) {
      return focus;
    }
  }
}

void CloudNotice(const std::string& title, const std::string& text, bool warning = false) {
  bp::MessageView view;
  view.label = "Steam 云存档";
  view.title = title;
  view.text = text;
  view.warn = warning;
  view.buttons = {"确定"};
  view.hints = {{bp::kCross, "", "确定"}, {bp::kCircle, "", "返回"}};
  Present([&](bp::Painter& painter) { bp::DrawMessage(painter, view); });
  steam_ui_wait(STEAM_UI_CROSS | STEAM_UI_CIRCLE);
}

// Playden's CloudSync is also the protocol implementation here. OrbisDesk has one shared Wine prefix
// (not a bottle per game), and CloudSync's mapping patch maps Windows saves to its `orbis` user.
// A game has a private persistent baseline/backup directory even if its files live on USB.
bool SyncCloudGame(Shell& shell, const Game& game, bool before_play, bool notify_success, bool notify_errors = true,
                   bool* allow_post_play_sync = nullptr) {
  if (allow_post_play_sync) *allow_post_play_sync = false;
  // gbe_fork plays as this account, so the emulator modes' saves are where Cloud (and the game on a PC) look
  if (!game.non_steam)
    orbisdesk::SetEmulatorAccount("/data/wine-prefix/drive_c/users/orbis", shell.session.steam_id, note);
  if (game.non_steam || !game.info.cloud.declared) {
    if (!game.non_steam) note("PWSTEAM cloud skip app=%u reason=no-declaration", game.app);
    if (allow_post_play_sync) *allow_post_play_sync = true;
    return true;
  }
  if (download && !download->done.load()) {
    note("PWSTEAM cloud skip app=%u reason=download-running", game.app);
    if (!before_play) {
      CloudNotice("云存档未校验", "请等待当前下载完成后，再重新校验云存档。", true);
      return false;
    }
    return CloudChoice("云存档未校验", "仍有游戏下载占用 Steam。不同步存档继续游玩？",
                       {"不同步继续游玩", "取消"}) == 0;
  }
  // The library refresh and Cloud use the same CM client. Settle the refresh before using it here.
  if (library_refresh && !library_refresh->joined) JoinLibraryRefresh(false);
  const std::string game_root = GameRoot(game.app);
  if (game_root.empty()) {
    note("PWSTEAM cloud skip app=%u reason=game-root-missing", game.app);
    if (before_play)
      return CloudChoice("云存档未校验", "找不到游戏安装位置。不同步存档继续游玩？",
                         {"不同步继续游玩", "取消"}) == 0;
    CloudNotice("云存档未校验", "找不到游戏安装位置。", true);
    return false;
  }

  steam::cloud::GameSaveLocation location;
  location.app_id = game.app;
  location.game_root = game_root;
  location.prefix_root = "/data/wine-prefix";
  location.state_root = std::string(DATA_DIR) + "/cloud/" + std::to_string(game.app);
  std::atomic<bool> cancel{false};
  steam::cloud::CloudSync cloud(*shell.context.cm, *shell.context.http);
  cloud.SetTrace([app = game.app](const char* step) { note("PWSTEAM cloud step app=%u step=%s", app, step); });
  bp::MessageView checking;
  checking.label = "Steam 云存档";
  checking.title = game.name;
  checking.text = "正在校验本机与 Steam 云端的存档。";
  Present([&](bp::Painter& painter) { bp::DrawMessage(painter, checking); });
  const auto plan = cloud.Check(shell.session, location, cancel);
  note("PWSTEAM cloud check app=%u state=%d downloads=%zu uploads=%zu conflicts=%zu local=%zu remote=%zu",
       game.app, static_cast<int>(plan.status), plan.downloads, plan.uploads, plan.conflicts,
       plan.local_files, plan.remote_files);

  steam::cloud::Resolution resolution = steam::cloud::Resolution::kAutomatic;
  bool confirm_account = false;
  switch (plan.status) {
    case steam::cloud::PlanStatus::kUpToDate:
      if (notify_success)
        CloudNotice("存档已是最新", plan.message);
      if (allow_post_play_sync) *allow_post_play_sync = true;
      return true;
    case steam::cloud::PlanStatus::kReady:
      break;
    case steam::cloud::PlanStatus::kNeedsAccount:
      if (CloudChoice("确认 Steam 账号", plan.message +
                          "\n\n本机没有此 Steam 账号的可信存档历史。上传前请确认。",
                      {"确认并同步", "取消"}) != 0)
        return !before_play;
      confirm_account = true;
      break;
    case steam::cloud::PlanStatus::kConflict: {
      std::string detail = plan.message + "\n\n本机：" + std::to_string(plan.local_files) +
                           " 个文件。Steam 云端：" + std::to_string(plan.remote_files) + " 个文件。";
      if (plan.requires_account_confirmation)
        detail += "\n\n更改云端存档前请确认此 Steam 账号。";
      if (plan.first_overwrite)
        detail += "\n\n首次上传将替换已有的 Steam 云端存档。";
      const int choice = CloudChoice("存档需选择", detail,
                                     {"使用本机存档", "使用 Steam 云端", "取消"});
      if (choice < 0 || choice == 2) return !before_play;
      resolution = choice == 0 ? steam::cloud::Resolution::kUseLocal : steam::cloud::Resolution::kUseCloud;
      confirm_account = plan.requires_account_confirmation && choice == 0;
      break;
    }
    case steam::cloud::PlanStatus::kUnsupported:
    case steam::cloud::PlanStatus::kFailed: {
      note("PWSTEAM cloud check failed app=%u status=%d", game.app, static_cast<int>(plan.status));
      if (notify_errors) CloudNotice("云存档不可用", plan.message, true);
      if (!before_play) return false;
      return CloudChoice("云存档不可用", plan.message + "\n\n不同步继续游玩？",
                         {"不同步继续游玩", "取消"}) == 0;
    }
  }

  const auto apply = [&](const steam::cloud::CloudPlan& run) {
    return cloud.Apply(shell.session, location, run, resolution, confirm_account, cancel,
                                 [&](std::uint64_t done, std::uint64_t total) {
    bp::MessageView progress;
    progress.label = "Steam 云存档";
    progress.title = game.name;
    progress.text = total ? "正在本机与 Steam 云端之间迁移存档。"
                          : "正在更新 Steam 云端存档列表。";
    progress.permille = total ? static_cast<int>(std::min<std::uint64_t>(1000, done * 1000 / total)) : 0;
    Present([&](bp::Painter& painter) { bp::DrawMessage(painter, progress); });
  });
  };
  const auto log_apply = [&](const steam::cloud::CloudOutcome& outcome) {
    note("PWSTEAM cloud apply app=%u ok=%d downloaded=%zu uploaded=%zu removed_local=%zu removed_remote=%zu",
         game.app, outcome.ok, outcome.downloaded, outcome.uploaded, outcome.removed_local, outcome.removed_remote);
    if (!outcome.detail.empty()) note("PWSTEAM cloud detail app=%u %s", game.app, outcome.detail.c_str());
  };
  auto result = apply(plan);
  log_apply(result);
  // A Cloud copy that does not match the size and SHA-1 Steam lists for it stops every sync of the game: it can be
  // neither downloaded nor backed up before an upload replaces it. Once its bytes are kept on this console, and when
  // this console has its own copy, the player may replace it. Only the files shown are replaced; a retry that finds
  // another damaged file asks again, and one already confirmed that fails again is an ordinary failure.
  std::vector<std::string> confirmed;
  while (!result.ok && !result.damaged_cloud.empty()) {
    std::string names;
    bool asked_before = true;
    for (const auto& name : result.damaged_cloud) {
      if (std::find(confirmed.begin(), confirmed.end(), name) == confirmed.end()) asked_before = false;
      const auto slash = name.find_last_of("/\\%");
      names += (names.empty() ? "" : ", ") + (slash == std::string::npos ? name : name.substr(slash + 1));
    }
    if (asked_before) break;
    note("PWSTEAM cloud damaged app=%u files=%zu", game.app, result.damaged_cloud.size());
    std::vector<std::string> buttons{"用本机存档替换"};
    if (before_play) buttons.push_back("不同步继续游玩");
    buttons.push_back("取消");
    const int choice = CloudChoice("Steam 云端存档损坏",
                                   "Steam 云端的 " + names +
                                       " 副本与 Steam 记录的校验值不符，无法下载或备份。本机已保留其副本。\n\n用本机存档替换它？",
                                   buttons);
    if (choice == 0) {
      confirmed.insert(confirmed.end(), result.damaged_cloud.begin(), result.damaged_cloud.end());
      auto replace = plan;
      replace.replace_damaged = confirmed;
      note("PWSTEAM cloud damaged app=%u replace=1 files=%zu", game.app, confirmed.size());
      result = apply(replace);
      log_apply(result);
    } else if (before_play && choice == 1) {
      // as PLAY WITHOUT SYNC everywhere else: no sync after play either (*allow_post_play_sync stays false)
      note("PWSTEAM cloud damaged app=%u replace=0 play-without-sync=1", game.app);
      return true;
    } else {
      note("PWSTEAM cloud damaged app=%u replace=0", game.app);
      return false;
    }
  }
  if (!result.ok) {
    if (notify_errors) CloudNotice("云存档同步失败", result.message, true);
    if (!before_play) return false;
    return CloudChoice("云存档同步失败", result.message + "\n\n不同步继续游玩？",
                       {"不同步继续游玩", "取消"}) == 0;
  }
  if (allow_post_play_sync) *allow_post_play_sync = true;
  if (notify_success) {
    CloudNotice("云存档已同步", result.message + "\n\n已下载：" + std::to_string(result.downloaded) +
                                              "  已上传：" + std::to_string(result.uploaded));
  }
  return true;
}

// After a start from Play: the last run on the page, and, when the game closed within 30 s, a word and the way to
// another launch mode (every mode, the approved review's decision 4).
void AfterPlay(Shell& shell, const Game& game, const std::string& root, const orbisdesk::InstalledRecord& record,
               const LaunchOutcome& outcome, bool allow_post_play_sync = true,
               const char* post_play_sync_skip_reason = "play-without-sync") {
  if (!outcome.started) ReleaseSteamHost();
  auto state = ReadColdClient(root);
  state.last_seconds = outcome.seconds;
  state.last_code = outcome.state == 2 ? outcome.value : 0;
  WriteColdClient(root, state);
  const int mode = CurrentLaunchMode(root);
  note("PWSTEAM play ended mode=%s started=%d ended=%d reply=%d code=%u seconds=%lld", kModeNames[mode], outcome.started,
       outcome.ended, outcome.state, outcome.value, outcome.seconds);
  if (outcome.started && outcome.ended && allow_post_play_sync) SyncCloudGame(shell, game, false, false, true);
  else if (outcome.started && outcome.ended)
    note("PWSTEAM cloud post-play skipped app=%u reason=%s", game.app, post_play_sync_skip_reason);
  if (!outcome.started || !outcome.ended || outcome.seconds >= 30) return;
  int focus = 0;
  for (;;) {
    Present([&](bp::Painter& p) {
      bp::MessageView view;
      view.label = "启动模式 \xc2\xb7 " + Upper(kModeLabels[mode]);
      view.warn = true;
      view.title = game.name + " closed";
      // a loader's exit code is not the game's (host Wine: a game ending with 7 left the loader's 0), so none
      view.text = "运行了 " + std::to_string(outcome.seconds) +
                  " 秒。通常表示游戏（或其所需启动器）在此模式下无法继续。换一种启动模式可能有所改善；本次运行的细节见 OrbisDesk 日志。";
      view.buttons = {"确定", "选择其他模式"};
      view.focus = focus;
      view.hints = {{bp::kNoButton, bp::kLeftRight, "选择"}, {bp::kCross, "", "确认"}, {bp::kCircle, "", "确定"}};
      bp::DrawMessage(p, view);
    });
    const unsigned button = steam_ui_wait(STEAM_UI_CROSS | STEAM_UI_CIRCLE | STEAM_UI_LEFT | STEAM_UI_RIGHT);
    if (button == STEAM_UI_LEFT || button == STEAM_UI_RIGHT) focus = 1 - focus;
    else if (button == STEAM_UI_CIRCLE || focus == 0) return;
    else {
      trace_note("PWSTEAM launch_mode menu from=short_run app=%u", game.app);
      LaunchModeMenu(game, has_picker_backdrop ? picker_backdrop : bp::GameView{}, record);
      (void)shell;
      return;
    }
  }
}

// The environment an Online game starts with: what Steam gives a game it starts on a PC. steam_api's
// RestartAppIfNecessary reads SteamAppId first (2026-12-04: Silksong, with its steam_appid.txt in place, still asked
// Steam to start it again and quit). Not for a SteamStub game: given SteamAppId/SteamGameId, its stub asked Steam to
// start it again (steam://run/<app>) and quit with status 53 (dev 04.51, Alice: Madness Returns, which has no
// steam_api.dll); without them it ran on 05.64, before the variables were added.
std::string OnlineEnvironment(std::uint32_t app, const orbisdesk::InstalledRecord& record) {
  const bool steamstub = HasSteamStub(record);
  note("PWSTEAM online environment app=%u steamstub=%d set=%d", app, steamstub, !steamstub);
  if (steamstub) return "";
  return "SteamAppId=" + std::to_string(app) + "\tSteamGameId=" + std::to_string(app);
}

// Valve Steam (Online) up to a signed-in host, as Play and an Online request (ServeOnlineRequest) both need it: the
// entry to start, its steam_appid.txt files, and the host ready. False when it said on screen why not.
bool PrepareOnline(Shell& shell, const Game& game, const orbisdesk::InstalledRecord& record, const std::string& root,
                   orbisdesk::LaunchEntry* entry) {
  trace_note("PWSTEAM online prepare begin app=%u", game.app);
  *entry = orbisdesk::ChooseLaunchEntry(record.launches, record.checks, root, record.language, true);
  trace_note("PWSTEAM online entry app=%u ok=%d chosen=%d", game.app, entry->ok, entry->chosen);
  if (!entry->ok) {
    StorageMessage("开始\n" + game.name + "\n没有可启动的 Windows 可执行文件：" + Upper(entry->skipped) + "。");
    return false;
  }
  // the game in Valve's library list (appmanifest), for games that ask the client whether they are installed. Online
  // started without it before (SteamStub games pass through the host), so a failure is logged and Play goes on
  std::string registration_error;
  trace_note("PWSTEAM valve registration begin app=%u", game.app);
  const bool registered = orbisdesk::RegisterValveSteamGame(root, kValveClientFolder,
                                                            orbisdesk::StorageWindowsPath(kValveClientFolder, ""),
                                                            &registration_error, note);
  note("PWSTEAM valve registration app=%u ok=%d depots=%zu reason=%s", game.app, registered, record.depots.size(),
       registered ? "none" : registration_error.c_str());
  if (!ColdClientCompatibilityProfile(*entry, false) || !WriteSteamAppIdFiles(*entry, game.app)) {
    StorageMessage("PLAY\n" + game.name + "\nTHE STEAM APP ID OR STARTUP PROFILE COULD NOT BE PREPARED.");
    return false;
  }
  entry->environment = OnlineEnvironment(game.app, record);
  if (ProvideLegacySteamDll(*entry, root) && !entry->environment.empty()) {
    entry->environment.clear();
    note("PWSTEAM online environment app=%u steam2 set=0", game.app);
  }
  trace_note("PWSTEAM online prepare ready app=%u", game.app);
  return StartSteamHost(shell, game);
}

// An Online game's shortcut, tile or steam://run (OnlineRequest): started here as Play starts it, through the title's
// launch requests (Explorer on the desktop, the tile's steam-open without it), with a steam://run's arguments. Why it
// can't start is said on this screen: a desktop steam-open has ended by now. Every request gets an answer in
// kOnlineReply for a tile's steam-open, "ended" once the game has gone (WaitForGame) or "failed". True when the
// client was opened for this request and the game has ended: the client closes, back to the desktop (or, from a tile,
// to the title's end).
bool ServeOnlineRequest(Shell& shell) {
  OnlineRequest request;
  if (!TakeOnlineRequest(&request)) return false;
  const bool opened = online_opened_client.exchange(false);
  const bool close_after = opened && !shell.big_picture;
  const std::string args = TakeOnlineArguments(request.token);
  note("PWSTEAM online request app=%u opened_client=%d running=%u args=%d", request.app, opened, shell.running_app,
       !args.empty());
  const auto fail = [&](const std::string& why) {
    if (!why.empty()) StorageMessage("STEAM ONLINE\n" + why);
    OnlineReply(request.token, "failed");
    return close_after && !DownloadRunning();
  };
  // an Epic or GOG game's shortcut or tile (steam-open --store): started as its page's PLAY starts it, the reply
  // from WaitForGame's end
  for (const auto& listed : shell.library.games) {
    if (listed.app != request.app || !(listed.epic || listed.gog)) continue;
    const Game store_game = listed;  // Play may refresh the library
    if (shell.running_app)
      return fail(store_game.name + "\nANOTHER GAME STARTED FROM STEAM IS STILL RUNNING. CLOSE IT FIRST.");
    note("PWSTEAM store request app=%u store=%s opened_client=%d", request.app, store_game.epic ? "epic" : "gog", opened);
    shell.online_token = request.token;
    shell.online_opened = opened;
    const bool ended = store_game.epic ? EpicPlay(shell, store_game) : GogPlay(shell, store_game);
    if (shell.online_token) {  // it never started (or was canceled): the tile's steam-open must not wait on
      shell.online_token = 0;
      OnlineReply(request.token, "failed");
    }
    return ended && close_after && !DownloadRunning();
  }
  if (request.app >= 0x20000000u)  // OrbisDesk's own Epic or GOG id, not in the library (signed out, or not listed yet)
    return fail("此 Epic 或 GOG 游戏不在库中。请在大图模式登录其商店后重试。");
  const Game* game = nullptr;
  for (const auto& g : shell.library.games)
    if (!g.non_steam && g.app == request.app) game = &g;
  if (!game || !orbisdesk::KnownInstalledGame(request.app))
    return fail("此游戏未安装在 OrbisDesk 的 Steam 库中。");
  const std::string root = GameRoot(request.app);
  orbisdesk::InstalledRecord record;
  if (!orbisdesk::ReadInstallRecord(root, &record))
    return fail(game->name + "\n无法读取游戏安装记录。请用校验与更新检查。");
  orbisdesk::WriteKnownSettings(root, request.app, note);  // as Play does, for a tile, shortcut or steam://run
  // a Cloud game in another mode (launch plan "state=client"): started as its Play starts it, Cloud check and sync
  // included, with a steam://run's arguments; the reply comes from WaitForGame's end
  const bool cloud_start = CurrentLaunchMode(root) != kModeOnline && CloudRouted(request.app);
  if (CurrentLaunchMode(root) != kModeOnline && !cloud_start) {
    RefreshLaunchPlan(request.app);
    return fail(game->name + "\n此游戏已不再设为 Valve Steam（在线）。请重新启动。");
  }
  if (cloud_start) {
    if (shell.running_app) return fail(game->name + "\n另一个从 Steam 启动的游戏仍在运行，请先关闭它。");
    note("PWSTEAM cloud request app=%u args=%d", request.app, !args.empty());
    shell.online_token = request.token;
    shell.online_opened = opened;
    const bool ended = PlayGame(shell, *game, args);
    if (shell.online_token) {  // it never started (or was canceled): the tile's steam-open must not wait on
      shell.online_token = 0;
      OnlineReply(request.token, "failed");
    }
    return ended && close_after && !DownloadRunning();
  }
  if (shell.running_app) {
    // the running game's own launcher asking Steam to start it (steam://run): started beside it, its host is up; the
    // running game's wait goes on
    if (shell.running_app == request.app && SteamHostInUse()) {
      auto entry = orbisdesk::ChooseLaunchEntry(record.launches, record.checks, root, record.language, true);
      if (entry.ok && !args.empty()) entry.arguments += (entry.arguments.empty() ? "" : " ") + args;
      entry.environment = OnlineEnvironment(request.app, record);
      if (ProvideLegacySteamDll(entry, root) && !entry.environment.empty()) {
        entry.environment.clear();
        note("PWSTEAM online environment app=%u steam2 set=0", request.app);
      }
      unsigned token = 0;
      const bool sent = entry.ok && LaunchThroughExplorer(entry, &token);
      note("PWSTEAM online request beside_running=1 sent=%d", sent);
      OnlineReply(request.token, sent ? "ended" : "failed");
      WaitForGame(shell);
      return false;
    }
    return fail(game->name + "\nANOTHER GAME STARTED FROM STEAM IS STILL RUNNING. CLOSE IT FIRST.");
  }
  bool allow_post_play_sync = false;
  if (!SyncCloudGame(shell, *game, true, false, true, &allow_post_play_sync)) {
    note("PWSTEAM online request canceled app=%u reason=cloud-gate", request.app);
    return fail("");
  }
  orbisdesk::LaunchEntry entry;
  if (!PrepareOnline(shell, *game, record, root, &entry)) return fail("");
  if (!args.empty()) entry.arguments += (entry.arguments.empty() ? "" : " ") + args;
  shell.online_token = request.token;
  shell.online_opened = opened;
  const auto outcome = LaunchAndWait(shell, *game, entry, false);
  if (!outcome.started && shell.online_token) {
    shell.online_token = 0;
    OnlineReply(request.token, "failed");
  }
  AfterPlay(shell, *game, root, record, outcome, allow_post_play_sync);
  return outcome.ended && close_after && !DownloadRunning();  // a download keeps the client open
}

enum class NonSteamSeedRoute { kNone, kReady, kError };

// Imported games use their game directory as the title root. Apply an optional registry seed
// through the same Wine helper used for Steam installs, before the imported executable starts.
NonSteamSeedRoute PrepareNonSteamRegistrySeed(const Game& game, orbisdesk::LaunchEntry* launch) {
  if (!game.non_steam || !launch) return NonSteamSeedRoute::kNone;
  const std::string root = orbisdesk::WindowsToUnix(
      game.ns.folder.empty() ? orbisdesk::WindowsFolder(game.ns.program) : game.ns.folder);
  if (root.empty()) return NonSteamSeedRoute::kNone;
  const std::string seed_path = orbisdesk::RegistrySeedPath(root);
  if (!orbisdesk::PathExists(seed_path)) return NonSteamSeedRoute::kNone;

  const std::string state = orbisdesk::RegistrySeedState(root);
  if (state.empty() && !orbisdesk::SetRegistrySeedState(root, "pending")) return NonSteamSeedRoute::kError;
  if (!RegistrySeedToApply(root))
    return state == "none" || state == "legacy" || state.rfind("applied", 0) == 0 ? NonSteamSeedRoute::kNone
                                                                                  : NonSteamSeedRoute::kError;

  const std::string seed = orbisdesk::UnixToWindows(seed_path);
  const std::string seed_state = orbisdesk::UnixToWindows(orbisdesk::RegistrySeedStatePath(root));
  if (seed.empty() || seed_state.empty()) return NonSteamSeedRoute::kError;
  const std::string plan_dir = kLaunchPlanDir;
  const std::string plan_base = plan_dir + "/" + std::to_string(game.ns.id);
  if (mkdir(plan_dir.c_str(), 0777) && errno != EEXIST) return NonSteamSeedRoute::kError;
  const std::string command = "\"" + game.ns.program + "\"" +
                              (game.ns.options.empty() ? "" : " " + game.ns.options);
  const std::string plan = "state=ok\nimage=" + game.ns.program + "\ncommand=" + command +
                           "\ndirectory=" + (game.ns.folder.empty() ? orbisdesk::WindowsFolder(game.ns.program)
                                                                        : game.ns.folder) +
                           "\nini=0\nchosen=0\nregistry_seed=" + seed + "\nregistry_state=" + seed_state + "\n";
  if (!WriteText(plan_base + ".plan", plan, 0644)) return NonSteamSeedRoute::kError;

  launch->ok = true;
  launch->image = "C:\\orbis\\steam-open.exe";
  launch->arguments = "--play " + std::to_string(game.ns.id);
  launch->directory = "C:\\orbis";
  return NonSteamSeedRoute::kReady;
}

// Play, and a Cloud game's shortcut, tile or steam://run (ServeOnlineRequest, with its arguments): true once the game
// started and ended.
#include "steam_layouts.inc.cpp"

// "store:<app>": the Steam app a non-Steam game's cover came from, for its community controller layout
std::uint32_t NonSteamStoreApp(const Game& game) {
  if (game.ns.cover.compare(0, 6, "store:") != 0) return 0;
  return static_cast<std::uint32_t>(strtoul(game.ns.cover.c_str() + 6, nullptr, 10));
}

bool PlayGame(Shell& shell, const Game& game, const std::string& extra_arguments) {
  const auto with_arguments = [&](orbisdesk::LaunchEntry entry) {
    if (!extra_arguments.empty()) entry.arguments += (entry.arguments.empty() ? "" : " ") + extra_arguments;
    return entry;
  };
  if (game.non_steam) {
    const std::string program = orbisdesk::WindowsToUnix(game.ns.program);
    if (program.empty() || !orbisdesk::PathExists(program)) {
      StorageMessage("开始\n" + game.name + "\n程序当前不在本机。请重新连接其磁盘，或编辑游戏。");
      return false;
    }
    orbisdesk::LaunchEntry entry;
    entry.ok = true;
    entry.image = game.ns.program;
    entry.arguments = game.ns.options;
    entry.directory = game.ns.folder.empty() ? orbisdesk::WindowsFolder(game.ns.program) : game.ns.folder;
    if (SteamLayoutWanted(game.ns.program)) {  // issue 278: its store app, from its cover or a search by name
      Splash("正在查找手柄布局");
      std::uint32_t app = UserLayoutApp(game.ns.program);  // KEY MAPPING's STEAM APP, when the user set it
      if (!app) app = NonSteamStoreApp(game);
      if (!app) app = StoreAppByName(shell.context.ca, game.ns.name, game.ns.program, game.ns.named);
      FetchSteamLayout(shell, app, game.ns.program);
    }
    const auto seed_route = PrepareNonSteamRegistrySeed(game, &entry);
    if (seed_route == NonSteamSeedRoute::kError) {
      StorageMessage("PLAY\n" + game.name + "\nTHE TITLE REGISTRY SEED COULD NOT BE PREPARED.");
      return false;
    }
    return LaunchAndWait(shell, game, entry).ended;
  }
  const std::string root = GameRoot(game.app);
  trace_note("PWSTEAM play begin app=%u mode=%s root=%d", game.app,
       kModeNames[CurrentLaunchMode(root)], !root.empty());
  orbisdesk::InstalledRecord record;
  if (!orbisdesk::ReadInstallRecord(root, &record)) {
    StorageMessage("开始\n" + game.name + "\n无法读取游戏安装记录。请用校验与更新检查它。");
    return false;
  }
  // a known game's settings file, when the game would otherwise write its own defaults (steam_known_games.h)
  orbisdesk::WriteKnownSettings(root, game.app, note);
  {  // issue 278: the community controller layout, named after the executable Direct mode starts
    const auto program = orbisdesk::ChooseLaunchEntry(record.launches, record.checks, root, record.language, false);
    if (program.ok) FetchSteamLayout(shell, game.app, program.image);
  }
  // 05.84: a mode the overlay's STEAM tab kept while the game ran from its tile or shortcut, not applied yet
  ApplyPendingLaunchMode(game);
  WriteLaunchModes(game);
  RefreshLaunchPlan(game.app);  // its shortcut and steam://run start what this Play does
  // An Online or Cloud game goes through steam-open only for a seed still to import (RegistrySeedArmed), as before
  // #345: steam-open hands its start back (ServeOnlineRequest), and an applied seed's missing values are written back
  // by its shortcut's and tile's steam-open (the launch plan) anyway. #345's write-back on every Play was for GOG
  // Diablo; on every Play of Skyrim SE in Online mode it left the game unstarted (06.93, 06.94).
  const bool seed_hands_back = CurrentLaunchMode(root) == kModeOnline || CloudRouted(game.app);
  if (seed_hands_back ? RegistrySeedArmed(root) : RegistrySeedToApply(root)) {
    // The helper is a Wine guest, so it can update the shared prefix with RegSetValueEx before
    // starting this title. It then runs the launch plan: a Cloud or Online game comes back here
    // (ServeOnlineRequest) with the seed applied, for its Cloud check.
    orbisdesk::LaunchEntry seeded;
    seeded.ok = true;
    seeded.image = "C:\\orbis\\steam-open.exe";
    seeded.arguments = "--play " + std::to_string(game.app);
    seeded.directory = "C:\\orbis";
    // an Online or Cloud game: steam-open applies the seed, hands the start back and ends (its launch plan, state
    // "online" or "client")
    const bool hands_back = seed_hands_back;
    const auto outcome = LaunchAndWait(shell, game, seeded);
    AfterPlay(shell, game, root, record, outcome, false, "delegated-cloud-sync");
    if (hands_back && shell.running_app == game.app) {
      // The game is ServeOnlineRequest's to start. Left as this Play's running game, its request found the game
      // "still running" and failed, and the page offered RESUME GAME (Skyrim SE in Online mode with a registry seed,
      // 06.93 runs 0249 and 0250; an applied seed goes through steam-open on every Play since #345).
      shell.running_app = 0;
      shell.running_token = 0;
      // Its request is written before steam-open ends; served now, from this page. Only Big Picture's own loop takes
      // requests, and this page doesn't go back to it: the request stayed pending, and every later Play's got "busy"
      // (06.94 run-0251).
      const bool served = ServeOnlineRequest(shell);
      note("PWSTEAM play seeded handed_back app=%u served_running=%u", game.app, shell.running_app);
      if (served) return true;
    }
    return outcome.ended;
  }
  if (CurrentLaunchMode(root) == kModeOnline) {
    // the same Cloud check as the other modes, before the host signs in (AfterPlay syncs again once it ends)
    trace_note("PWSTEAM play online cloud begin app=%u", game.app);
    bool allow_post_play_sync = false;
    const bool cloud_ok = SyncCloudGame(shell, game, true, false, true, &allow_post_play_sync);
    trace_note("PWSTEAM play online cloud end app=%u ok=%d", game.app, cloud_ok);
    if (!cloud_ok) {
      note("PWSTEAM play canceled app=%u reason=cloud-gate mode=online", game.app);
      return false;
    }
    orbisdesk::LaunchEntry entry;
    if (!PrepareOnline(shell, game, record, root, &entry)) {
      trace_note("PWSTEAM play online prepare failed app=%u", game.app);
      return false;
    }
    trace_note("PWSTEAM play online host ready app=%u", game.app);
    const auto outcome = LaunchAndWait(shell, game, with_arguments(entry), false);
    AfterPlay(shell, game, root, record, outcome, allow_post_play_sync);
    return outcome.ended;
  }
  RemoveLegacySteamDll(root);  // another mode: the copy Online made goes
  const bool full_emulation = ReadColdClient(root).on;  // the game's launch mode
  if (record.steamstub && !full_emulation && !orbisdesk::ReadLaunchOverride(root).set) {
    StorageMessage("开始\n" + game.name + "\n" WARN_LINE "SteamStub DRM：直接启动模式无法通过此校验。按三角键选择 Valve Steam（在线）。");
    return false;
  }
  const auto entry = orbisdesk::ChooseLaunchEntry(record.launches, record.checks, root, record.language, full_emulation);
  if (!entry.ok) {
    note("PWSTEAM play no_entry reason=%s", entry.skipped.c_str());
    StorageMessage("开始\n" + game.name + "\n没有可启动的 Windows 可执行文件：" + Upper(entry.skipped) + ".");
    return false;
  }
  // whether Play starts the executable chosen on the page (EXECUTABLE) or Steam's entry
  note("PWSTEAM play entry app=%u chosen=%d chosen_missing=%d coldclient=%d", game.app, entry.chosen, entry.chosen_missing,
       full_emulation);
  bool allow_post_play_sync = false;
  if (!SyncCloudGame(shell, game, true, false, true, &allow_post_play_sync)) {
    note("PWSTEAM play canceled app=%u reason=cloud-gate", game.app);
    return false;
  }
  if (!full_emulation) {
    if (!ColdClientCompatibilityProfile(entry, false)) {
      StorageMessage("PLAY\nTHE PREVIOUS STARTUP COMPATIBILITY PROFILE COULD NOT BE REMOVED.");
      return false;
    }
    const auto outcome = LaunchAndWait(shell, game, with_arguments(entry));
    AfterPlay(shell, game, root, record, outcome, allow_post_play_sync);
    return outcome.ended;
  }
  orbisdesk::LaunchEntry loader;
  if (!SetUpColdClient(game, record, with_arguments(entry), &loader)) {
    StorageMessage("开始\n" + game.name + "\n无法搭建完整模拟：缺少相关文件，或可执行文件启动配置保存失败。");
    return false;
  }
  const auto outcome = LaunchAndWait(shell, game, loader);
  AfterPlay(shell, game, root, record, outcome, allow_post_play_sync);
  return outcome.ended;
}

// native/hw_overlay.c in OrbisDesk's ELF (weak: absent from the Steam client's own builds)
extern "C" void pw_hw_share_steam(unsigned long app, const char* mode) __attribute__((weak));
// 05.84: the overlay's STEAM tab (native/hw_overlay.c)
extern "C" void pw_hw_steam_modes(unsigned long app, int current, int recommended, unsigned unavailable)
    __attribute__((weak));
extern "C" int pw_hw_steam_mode_take(unsigned long app) __attribute__((weak));

// Starts `entry` through Explorer and stays out of the way until the game ends.
LaunchOutcome LaunchAndWait(Shell& shell, const Game& game, const orbisdesk::LaunchEntry& entry,
                            bool claim_registration) {
  LaunchOutcome outcome;
  if (!InOrbisDesk()) {
    StorageMessage("开始\n" + game.name + "\n游戏在 OrbisDesk 内启动：通过其 Steam 客户端或游戏快捷方式。");
    return outcome;
  }
  // the prefix names OrbisDesk as Steam again, whatever a game's emulator wrote since
  // an Epic or GOG game's app id is OrbisDesk's own (EpicAppId, GogAppId), not a Steam one: claimed as a non-Steam game is
  const std::uint32_t steam_app = game.non_steam || game.epic || game.gog ? 0 : game.app;
  if (claim_registration) ClaimSteamRegistration(steam_app, true);
  else ClaimSteamRegistration(steam_app, true, true);
  const int baseline = OpenPrograms();
  unsigned token = 0;
  Splash("正在启动 " + Upper(game.name));
  if (!LaunchThroughExplorer(entry, &token)) {
    note("PWSTEAM play request_write=0 errno=%d", errno);
    StorageMessage("开始\n" + game.name + "\n启动请求写入失败。");
    return outcome;
  }
  const auto launched = std::chrono::steady_clock::now();
  // Explorer's watcher looks twice a second
  int state = 0;
  unsigned value = 0;
  for (int waited = 0; waited < 150 && !(state = LaunchReply(token, &value)); ++waited)
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  note("PWSTEAM play reply state=%d value=%u programs_before=%d language_args=%d", state, value, baseline,
       !entry.language_arguments.empty());
  outcome.state = state;
  outcome.value = value;
  if (state == 0) {
    StorageMessage("PLAY\n" + game.name + "\nTHE DESKTOP DID NOT ANSWER THE START REQUEST. TRY AGAIN IN A MOMENT.");
    return outcome;
  }
  if (state < 0) {
    StorageMessage("PLAY\n" + game.name + "\nWINDOWS COULD NOT START THE GAME: ERROR " + std::to_string(value) + ".");
    return outcome;
  }
  outcome.started = true;
  shell.played[game.app] = static_cast<std::uint64_t>(time(nullptr));
  SavePlayed(shell.played);
  shell.running_app = game.app;
  shell.running_token = token;
  shell.running_baseline = baseline < 0 ? 0 : baseline;
  // the overlay's SHARE SETTINGS puts a Steam game's app id and launch mode in its snippet while it runs
  if (pw_hw_share_steam && !game.non_steam && !game.epic && !game.gog) {
    const std::string root = GameRoot(game.app);
    pw_hw_share_steam(game.app, root.empty() ? "" : kModeNames[CurrentLaunchMode(root)]);
  }
  // 05.84: the overlay's STEAM tab offers the game's launch modes while it runs, those LaunchModeMenu would offer
  orbisdesk::InstalledRecord record;
  const std::string mode_root = game.non_steam || game.epic || game.gog ? "" : GameRoot(game.app);
  const bool modes = pw_hw_steam_modes && !mode_root.empty() && orbisdesk::ReadInstallRecord(mode_root, &record);
  if (modes) {
    const int current = CurrentLaunchMode(mode_root);
    unsigned unavailable = 0;
    for (int mode = 0; mode < kModeCount; ++mode)
      if (mode != current && !LaunchModeUnavailable(mode, mode_root, record).empty()) unavailable |= 1u << mode;
    pw_hw_steam_modes(game.app, current, RecommendedLaunchMode(record), unavailable);
  }
  outcome.ended = WaitForGame(shell);
  if (pw_hw_share_steam) pw_hw_share_steam(0, "");
  if (modes) {
    const int kept = pw_hw_steam_mode_take ? pw_hw_steam_mode_take(game.app) : -1;
    pw_hw_steam_modes(0, -1, -1, 0);
    // the game has closed: its files are free for the emulator to come or go
    if (kept >= 0 && kept != CurrentLaunchMode(mode_root)) {
      const bool applied = ApplyLaunchMode(game, record, kept);
      note("PWSTEAM launch_mode overlay app=%u mode=%s applied=%d", game.app, kModeNames[kept], applied);
    }
  }
  outcome.seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - launched).count();
  unsigned ended_value = 0;
  const int ended_state = LaunchReply(token, &ended_value);
  if (ended_state) outcome.state = ended_state, outcome.value = ended_value;
  return outcome;
}

// ---- PS4 Home-screen tiles (docs/HOME_TILES.md, native/home_link_manager.c in OrbisDesk's ELF, weak) ----
extern "C" int pw_home_link_available(void) __attribute__((weak));
extern "C" int pw_home_link_lookup(unsigned long appid, char tile[10], int* is_installed) __attribute__((weak));
extern "C" int pw_home_link_create_icon(unsigned long appid, const char* name, const char* exe, const char* args,
                                        const char* dir, const unsigned char* png, size_t png_size, char* message,
                                        size_t size) __attribute__((weak));
extern "C" int pw_home_link_remove(unsigned long appid, char* message, size_t size) __attribute__((weak));

bool HomeTilesAvailable() {
  return pw_home_link_available && pw_home_link_lookup && pw_home_link_create_icon && pw_home_link_remove &&
         pw_home_link_available();
}

bool HomeTileMade(std::uint32_t app) {
  char tile[10] = {0};
  return pw_home_link_lookup && pw_home_link_lookup(app, tile, nullptr);
}

// A tile starts what the game's desktop shortcut starts (orbisdesk::ShortcutLaunchEntry): the chosen program, or
// steam-open.exe --play for a SteamStub game or one started through the launcher. The manager waits for the PS4's
// installer, so the busy screen stays until it answers.
// Steam's art over HTTPS, for the covers and a tile's picture: the HTTP status, 0 when nothing answered
orbisdesk::CoverFetch ArtFetch(Shell& shell) {
  auto http = std::make_shared<steam::HttpClient>(shell.context.ca);
  return [http](const std::string& url, std::vector<std::uint8_t>* body, const std::atomic<bool>& cancel) -> long {
    steam::HttpRequest request;
    request.url = url;
    request.timeout_ms = 15'000;
    request.max_response_bytes = 4 << 20;
    auto response = http->Perform(request, cancel);
    if (!response.ok()) return 0;
    if (response.status_code == 200) *body = std::move(response.body);
    return response.status_code;
  };
}

// The new tile's picture (docs/HOME_TILES.md): the game's art made into the icon0.png of the tile's package, which
// OrbisDesk's manager makes with the game's name. A Steam game's picture is its Steam art; a non-Steam game's is only the cover the user gave it on its page (kept
// as <id>.cov), never a store lookup by its ID, which is not a Steam app.
// The tile's 512x512 icon0.png: false (and png empty) when no art was found
bool HomeTileIcon(Shell& shell, const Game& game, std::vector<std::uint8_t>* png, std::string* source) {
  const std::atomic<bool> cancel{false};
  // an Epic or GOG game's app id is OrbisDesk's own, not a Steam one: only its saved cover, never Steam's art
  const bool store = game.non_steam || game.epic || game.gog;
  const bool icon = orbisdesk::Covers::TileIcon(game.app, kArtDir, store ? orbisdesk::CoverFetch() : ArtFetch(shell),
                                                cancel, png, source);
  if (!icon) png->clear();
  return icon;
}

// REMOVE PS4 TILE, asked first when `ask`: true when the game has no tile afterwards
bool HomeTileRemove(const Game& game, bool ask) {
  char tile[10] = {0}, message[256] = {0};
  if (!HomeTileMade(game.app)) return true;
  pw_home_link_lookup(game.app, tile, nullptr);
  if (ask && !Confirm("PS4 主屏幕", game.name,
                      std::string("从 PS4 主屏幕移除此游戏的磁贴（") + tile + "）？游戏、存档及其桌面快捷方式都会保留。",
                      "移除", "取消", true, 1))
    return false;
  Splash("正在移除磁贴");
  const int rc = pw_home_link_remove(game.app, message, sizeof(message));
  note("PWSTEAM home_tile remove app=%u non_steam=%d rc=%d", game.app, game.non_steam, rc);
  if (ask || rc) StorageMessage(std::string("PS4 HOME\n") + (rc ? WARN_LINE : "") + message);
  return !rc;
}

// ADD TO PS4 HOME: a tile starting `entry` (what the page's Play starts). `prepare` runs once the user confirmed.
void HomeTileAdd(Shell& shell, const Game& game, const orbisdesk::LaunchEntry& entry, const std::function<void()>& prepare) {
  char message[256] = {0};
  if (!entry.ok) {
    StorageMessage("PS4 主屏幕\n" WARN_LINE "此游戏没有可供磁贴启动的 Windows 可执行文件。");
    return;
  }
  if (!Confirm("PS4 主屏幕", game.name,
               "为此游戏在 PS4 主屏幕添加带名称和图片的磁贴？选择它将直接在游戏中启动 OrbisDesk，退出游戏即返回主屏幕。",
               "添加", "取消", false))
    return;
  if (prepare) prepare();
  // the picture first: the tile's package carries it (without art, OrbisDesk's icon)
  std::vector<std::uint8_t> png;
  std::string source;
  Splash("正在制作磁贴图片");
  HomeTileIcon(shell, game, &png, &source);
  Splash("正在添加磁贴");
  const int rc = pw_home_link_create_icon(game.app, game.name.c_str(), entry.image.c_str(), entry.arguments.c_str(),
                                          entry.directory.c_str(), png.empty() ? nullptr : png.data(), png.size(),
                                          message, sizeof(message));
  note("PWSTEAM home_tile create app=%u non_steam=%d icon=%s bytes=%zu rc=%d", game.app, game.non_steam,
       png.empty() ? "none" : source.c_str(), png.size(), rc);
  StorageMessage(std::string("PS4 主屏幕\n") + (rc ? WARN_LINE : "") + message);
}

void HomeTileAction(Shell& shell, const Game& game, const orbisdesk::InstalledRecord& record) {
  if (HomeTileMade(game.app)) {
    HomeTileRemove(game, true);
    return;
  }
  const std::string root = GameRoot(game.app);
  orbisdesk::LaunchEntry icon;
  bool launcher = false;
  const auto entry = orbisdesk::ShortcutLaunchEntry(game.app, record.launches, record.checks, root, record.language,
                                                    ShortcutThroughLauncher(game.app, root), &icon, &launcher);
  note("PWSTEAM home_tile entry app=%u launcher=%d", game.app, launcher);
  // steam-open --play runs the plan: make it current
  HomeTileAdd(shell, game, entry, [&] { if (launcher) RefreshLaunchPlan(game.app); });
}

// ---- the game page ----
enum Action { kPlay, kResumeGame, kInstall, kQueueInstall, kRemoveQueuedInstall, kVerify, kMove, kLanguage, kCloudSaves,
              kUninstall, kCheckDrives, kResumeMove, kPauseDownload, kResumeDownload, kExecutable, kHomeTile };

// Steam's entries' exes, and the one the user chose (LaunchOverride)
bool ExeRunning(const orbisdesk::InstalledRecord& record, const std::string& root) {
  if (!pw_hw_steam_exe_running) return false;
  std::vector<std::string> programs;
  for (const auto& launch : record.launches) programs.push_back(launch.executable);
  const auto chosen = orbisdesk::ReadLaunchOverride(root);
  if (chosen.set) programs.push_back(chosen.program);
  for (const auto& program : programs) {
    const auto slash = program.find_last_of("/\\");
    const auto name = program.substr(slash == std::string::npos ? 0 : slash + 1);
    if (pw_hw_steam_exe_running(name.c_str())) return true;
  }
  return false;
}

void ToggleEmulator(const Game& game, const std::string& root, const orbisdesk::InstalledRecord& record) {
  const bool emulator = orbisdesk::EmulatorEnabled(root);
  if (!(record.format >= 2 && !record.steam_api_paths.empty()) && !emulator) return;
  // the switch reads and writes the game's DLLs: say so at once, so the page doesn't sit unchanged
  steam_ui_show(("Steam API 模拟器\n" + game.name + "\n" +
                 (emulator ? "正在恢复原始 Steam API..." : "正在启用模拟器...") + "\n").c_str(),
                nullptr);
  trace_note("PWSTEAM emu %s pressed", emulator ? "restore" : "enable");
  std::string failure;
  const bool ok = emulator ? orbisdesk::RestoreEmulator(root, note, &failure)
                           : orbisdesk::EnableEmulator(root, game.app, record.steam_api_paths, record.language, note, &failure);
  note("PWSTEAM emu %s ok=%d", emulator ? "restore" : "enable", ok);
  if (!ok) StorageMessage("STEAM API EMULATOR\n" + game.name + "\n" + failure);
}

// What each mode does, under the menu.
std::string LaunchModeText(int mode, bool stub) {
  switch (mode) {
    case kModeOnline:
      return "Valve 官方 Steam 客户端以后台方式用此账号登录。游戏保留自己的 Steam 文件，在线功能与归属校验均可连接到 Valve。";
    case kModeDirect:
      return stub ? "直接启动运行游戏自身的 EXE。其 SteamStub DRM 会查找正在运行的 Steam 客户端，而 OrbisDesk 没有，因此此模式下无法开始。"
                  : "直接启动运行游戏自身的 EXE 及其 Steam 文件，如同一台未装 Steam 的电脑。";
    case kModeApi:
      return "Steam API 模拟器：用 gbe_fork 的 steam_api.dll 替换游戏自带 DLL，无需 Steam 客户端即可启动。游戏自带 DLL 会保留，切换其他模式时恢复。";
    case kModeCompat:
      return "ColdClient 外加按可执行文件启用的 SteamStub 启动兼容组件。仅在下次启动时生效且只改动内存；磁盘上的游戏 EXE 保持不变。受支持的启动情形各异，发行商启动器与在线归属校验仍无法绕过。";
    default:
      return "完整模拟通过 gbe_fork 的 ColdClient 加载器及其自带 steamclient.dll 启动游戏。它并非 Steam：不提供在线功能、成就及其他启动器（育碧、R星、EA）。";
  }
}

// Triangle on an installed Steam game's page. True when the mode changed.
bool LaunchModeMenu(const Game& game, const bp::GameView& page, const orbisdesk::InstalledRecord& record) {
  const std::string root = GameRoot(game.app);
  const bool stub = HasSteamStub(record);
  const int current = CurrentLaunchMode(root), recommended = RecommendedLaunchMode(record);
  std::string why[kModeCount];
  for (int mode = 0; mode < kModeCount; ++mode) why[mode] = LaunchModeUnavailable(mode, root, record);
  NoteLaunchMode(game.app, root, record);
  int selected = current;
  for (;;) {
    bp::ChoiceView view;
    view.backdrop = page;
    view.label = "启动模式";
    view.title = game.name;
    for (int mode = 0; mode < kModeCount; ++mode) {
      bp::ChoiceRow row;
      row.label = kModeLabels[mode];
      row.disabled = !why[mode].empty() && mode != current;
      if (!why[mode].empty()) row.value = why[mode];
      else if (mode == kModeDirect && stub) row.value = "SteamStub：无法开始", row.warn = true;
      else if (mode == kModeDirect) row.value = "游戏自带的 Steam 文件";
      if (mode == recommended) row.marks.push_back({"推荐", 0});
      if (mode == current) row.marks.push_back({"当前", 1});
      if (mode >= kModeCold && why[mode].empty()) row.marks.push_back({"实验性", 2});
      view.rows.push_back(row);
    }
    view.selected = selected;
    view.text = LaunchModeText(selected, stub) +
                (selected == recommended ? " 此为推荐模式。" : "") +
                " 开始游戏、桌面与开始菜单快捷方式、PS4 磁贴及 Steam 链接均采用此处所选模式。";
    view.hints = {{bp::kNoButton, bp::kUpDown, "选择"}, {bp::kCross, "", "使用"}, {bp::kCircle, "", "返回"}};
    Present([&](bp::Painter& p) { bp::DrawChoice(p, view); });
    const unsigned button = steam_ui_wait(STEAM_UI_UP | STEAM_UI_DOWN | STEAM_UI_CROSS | STEAM_UI_CIRCLE);
    if (button == STEAM_UI_CIRCLE) return false;
    if (button == STEAM_UI_UP || button == STEAM_UI_DOWN) {
      const int step = button == STEAM_UI_UP ? kModeCount - 1 : 1;
      do selected = (selected + step) % kModeCount;
      while (view.rows[static_cast<std::size_t>(selected)].disabled);
      continue;
    }
    if (selected == current) return false;
    if (!why[selected].empty()) continue;
    if ((selected == kModeCold || selected == kModeCompat) && (selected != current)) {
      const std::string other = SecondLauncher(root);
      std::string text = stub ? "此游戏受 SteamStub 保护。完整模拟为其提供 gbe_fork 的 Steam 客户端，可能启动成功，也可能不行。"
                              : "完整模拟通过 ColdClient 加载器为游戏提供 gbe_fork 的 Steam 客户端，可能启动成功，也可能不行。";
      if (selected == kModeCompat)
        text += " 此附加模式在内存中为所选可执行文件启用启动兼容。磁盘上的 EXE 不变，不支持的情形仍可能失败。";
      if (other == "Rockstar")
        text += " 此游戏还会启动 R星启动器，其通过 Steam 服务器校验归属：模拟器无法通过该校验，可能就此停止。若启动器提供离线模式，或许能继续。";
      else if (!other.empty())
        text += " 此游戏还需要 " + other + " 的启动器，该启动器在 OrbisDesk 上尚不可用，可能就此停止。";
      else
        text += " 游戏所需的其他启动器或 DRM 未提供。";
      if (recommended != selected)
        text += std::string(" ") + kModeLabels[recommended] + " 仍是此游戏的推荐模式。";
      text += " 可随时按三角键切回。";
      if (!Confirm("完整模拟 · 实验性", game.name, text, "使用完整模拟", "取消", true, 1))
        continue;
    }
    return ApplyLaunchMode(game, record, selected);
  }
}

// Puts `selected` in effect for the game: Triangle's choice (LaunchModeMenu, after its confirmations) or the one the
// overlay's STEAM tab kept while the game ran (05.84, LaunchAndWait). True when the mode changed.
bool ApplyLaunchMode(const Game& game, const orbisdesk::InstalledRecord& record, int selected) {
  const std::string root = GameRoot(game.app);
  if (root.empty() || selected < 0 || selected >= kModeCount) return false;
  auto cold = ReadColdClient(root);
  {
    // one emulation at a time: the API emulator only in its own mode. A restore that fails doesn't block the change:
    // the record goes, and Verify puts Steam's files back (as for Verify itself since 04.89)
    const bool api_on = orbisdesk::EmulatorEnabled(root);
    if (selected != kModeApi && api_on) {
      steam_ui_show(("启动模式\n" + game.name + "\n正在恢复原始 Steam API...\n").c_str(), nullptr);
      std::string failure;
      if (!orbisdesk::RestoreEmulator(root, note, &failure)) {
        const bool forgot = selected == kModeOnline ? false : orbisdesk::ForgetEmulator(root);
        note("PWSTEAM launch_mode restore_failed forgot=%d", forgot);
        StorageMessage("启动模式\n" + game.name + "\n" + failure +
                       (forgot ? " 模式仍已切换；可用校验与更新恢复 Steam 文件。" : ""));
        if (!forgot) return false;
      }
    }
    if (selected == kModeApi && !api_on) {
      ToggleEmulator(game, root, record);
      if (!orbisdesk::EmulatorEnabled(root)) return false;  // it said why
    }
    const bool want = selected == kModeCold || selected == kModeCompat;
    if (want != cold.on || cold.compatibility != (selected == kModeCompat)) {
      const auto previous = cold;
      const auto entry = orbisdesk::ChooseLaunchEntry(record.launches, record.checks, root, record.language, true);
      if (!entry.ok || !ColdClientCompatibilityProfile(entry, selected == kModeCompat)) {
        StorageMessage("启动模式\n可执行文件启动配置保存失败。");
        return false;
      }
      cold.on = want;
      cold.compatibility = selected == kModeCompat;
      const bool saved = WriteColdClient(root, cold);
      note("PWSTEAM coldclient set on=%d app=%u saved=%d second_launcher=%d", want, game.app, saved,
           want && !SecondLauncher(root).empty());
      if (!saved) {
        const bool profile_restored = ColdClientCompatibilityProfile(entry, previous.on && previous.compatibility);
        const bool state_restored = WriteColdClient(root, previous);
        note("PWSTEAM coldclient profile_restored=%d", profile_restored);
        note("PWSTEAM coldclient save_failed state_restored=%d", state_restored);
        StorageMessage("完整模拟\n" + game.name + "\n选择未能保存到游戏目录。");
        return false;
      }
    }
    // the choice, kept in the game's folder; then the plan and the shortcuts follow it. 05.87: an older choice the
    // overlay kept in <app>.next goes, so the next Play does not put it back over this one
    const bool written = WriteText(root + "/" + kLaunchModeFile, std::string(kModeNames[selected]) + "\n", 0644);
    if (selected != kModeOnline) RemoveLegacySteamDll(root);
    unlink(LaunchModesPath(game.app, ".next").c_str());
    RefreshLaunchPlan(game.app);
    orbisdesk::InstallResult installed;
    installed.ok = true;
    installed.launches = record.launches;
    installed.checks = record.checks;
    const auto links =
        orbisdesk::WriteGameShortcuts(game.app, game.name, installed, root, record.language, "", ShortcutThroughLauncher(game.app, root));
    note("PWSTEAM launch_mode set app=%u mode=%s saved=%d shortcut_launcher=%d", game.app, kModeNames[selected], written,
         links.launcher);
    NoteLaunchMode(game.app, root, record);
    WriteLaunchModes(game);
    return true;
  }
}

std::string ArchName(const std::string& arch) {
  return arch == "x86" ? "32-bit" : arch == "x64" ? "64-bit" : arch.empty() ? "not read" : arch;
}

std::string Basename(const std::string& path) {
  const auto slash = path.find_last_of("/\\");
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

// ---- 05.84: the overlay's STEAM tab for a game started from its tile or shortcut ----
// Big Picture tells the overlay a game's modes when it starts it (LaunchAndWait). A tile or a Desktop shortcut starts
// the game without it: <app>.modes beside its launch plan names the game, its modes as LaunchModeMenu offers them and
// the executables that are the game, and the overlay knows the game by the program that opens (native/hw_overlay.c
// steam_find). What X keeps there goes to <app>.next, applied when the game closes, at its tile, or at Play here.
std::string LaunchModesPath(std::uint32_t app, const char* suffix) {
  return std::string(kLaunchPlanDir) + "/" + std::to_string(app) + suffix;
}

void WriteLaunchModes(const Game& game) {
  if (game.non_steam || !game.app) return;
  const std::string path = LaunchModesPath(game.app, ".modes");
  const std::string root = GameRoot(game.app);
  orbisdesk::InstalledRecord record;
  if (root.empty() || !orbisdesk::ReadInstallRecord(root, &record)) {
    unlink(path.c_str());
    return;
  }
  const int current = CurrentLaunchMode(root);
  unsigned unavailable = 0;
  for (int mode = 0; mode < kModeCount; ++mode)
    if (mode != current && !LaunchModeUnavailable(mode, root, record).empty()) unavailable |= 1u << mode;
  std::string name = game.name;
  for (auto& c : name)
    if (c == '\n' || c == '\r') c = ' ';
  std::string text = "name=" + name + "\ncurrent=" + std::to_string(current) +
                     "\nrecommended=" + std::to_string(RecommendedLaunchMode(record)) +
                     "\nunavailable=" + std::to_string(unavailable) + "\n";
  std::set<std::string> seen;
  const auto exe = [&](const std::string& program) {
    std::string base = Basename(program);
    for (auto& c : base) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    if (base.size() < 5 || base.size() > 63 || base.compare(base.size() - 4, 4, ".exe") || !seen.insert(base).second)
      return;
    text += "exe=" + base + "\n";
  };
  for (const auto& launch : record.launches) exe(launch.executable);
  const auto chosen = orbisdesk::ReadLaunchOverride(root);
  if (chosen.set) exe(chosen.program);
  std::string have;
  int error = 0;
  if (ReadAll(path, &have, &error) && have == text) return;
  mkdir(kLaunchPlanDir, 0777);
  if (!WriteText(path, text, 0644)) note("PWSTEAM launch_modes app=%u saved=0 errno=%d", game.app, errno);
}

// the game's name in <app>.modes, "" without one
std::string LaunchModesName(std::uint32_t app) {
  std::string text;
  int error = 0;
  if (!ReadAll(LaunchModesPath(app, ".modes"), &text, &error) || text.compare(0, 5, "name=")) return "";
  const auto end = text.find('\n');
  return text.substr(5, end == std::string::npos ? std::string::npos : end - 5);
}

// the mode <app>.next holds, once (the file goes): -1 without one
int TakePendingLaunchMode(std::uint32_t app) {
  const std::string path = LaunchModesPath(app, ".next");
  std::string text;
  int error = 0;
  if (!ReadAll(path, &text, &error)) return -1;
  unlink(path.c_str());
  while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
  for (int mode = 0; mode < kModeCount; ++mode)
    if (text == kModeNames[mode]) return mode;
  return -1;
}

// 05.85: the mode a game starts in when nobody chose one. Direct, unless the game calls the Steam API: its own
// steam_api then finds no Steam client and the game closes by itself (Balatro after ~9 s), so the API emulator, the
// recommended mode, goes in. Online (SteamStub games) needs Valve's sign-in and stays a choice, except for a game
// listed in steam_known_games.h: its mode goes in whatever the mode in effect, when it can apply (Online: a Windows
// executable to start). -1 keeps the current mode.
int DefaultLaunchMode(const std::string& root, const orbisdesk::InstalledRecord& record) {
  if (UserChoseLaunchMode(root)) return -1;
  if (const int known = KnownLaunchMode(record.app); known >= 0)
    return known != CurrentLaunchMode(root) && LaunchModeUnavailable(known, root, record).empty() ? known : -1;
  if (CurrentLaunchMode(root) != kModeDirect || RecommendedLaunchMode(record) != kModeApi) return -1;
  return LaunchModeUnavailable(kModeApi, root, record).empty() ? kModeApi : -1;
}

// The end of an install whose executables have SteamStub (FinishInstall, on the download's thread): the result page's
// SteamStub lines. Nobody chose a mode: Valve Steam (Online) goes in, so Play starts the game. A mode chosen before
// stays, with how to change it. Online that can't apply says why.
std::string SteamStubInstallLines(const Game& game, const std::string& root) {
  std::string lines = WARN_LINE "此游戏受 SteamStub DRM 保护：直接启动模式无法启动。Valve Steam（在线）会用你已登录的 Steam 账号启动，游戏仍会校验归属。\n";
  const std::string how = "在游戏页面按三角键 - 启动模式 - Valve Steam（在线）。";
  orbisdesk::InstalledRecord record;
  if (!orbisdesk::ReadInstallRecord(root, &record)) {
    note("PWSTEAM steamstub_install app=%u record=0", game.app);
    return lines + WARN_LINE "启动模式未更改：无法读取安装记录。" + how + "\n";
  }
  const int current = CurrentLaunchMode(root);
  const bool chosen = UserChoseLaunchMode(root);
  if (current == kModeOnline) {
    note("PWSTEAM steamstub_install app=%u mode=online chosen=%d set=0", game.app, chosen);
    return lines + "启动模式：Valve Steam（在线）。按开始即可启动。\n";
  }
  if (chosen) {
    note("PWSTEAM steamstub_install app=%u mode=%s chosen=1 set=0", game.app, kModeNames[current]);
    return lines + WARN_LINE "启动模式：" + Upper(kModeLabels[current]) + "，你的选择已保留。 " +
           (current == kModeCompat ? "对 SteamStub 游戏属实验性" : "无法启动此游戏") +
           "。更改方式：" + how + "\n";
  }
  const std::string unavailable = LaunchModeUnavailable(kModeOnline, root, record);
  if (!unavailable.empty()) {
    note("PWSTEAM steamstub_install app=%u mode=%s chosen=0 set=0 online_unavailable=1", game.app, kModeNames[current]);
    return lines + WARN_LINE "无法设为 Valve Steam（在线）：" + unavailable + "。\n";
  }
  const bool set = ApplyLaunchMode(game, record, kModeOnline);
  note("PWSTEAM steamstub_install app=%u mode=%s chosen=0 set=%d", game.app, kModeNames[current], set);
  if (!set) return lines + WARN_LINE "启动模式未能设为 Valve Steam（在线）。" + how + "\n";
  lines += "启动模式已设为 Valve Steam（在线）：按开始即可启动。在游戏页面按三角键可更改。\n";
  // Online needs Valve's Steam client on the console; Play checks it whole and offers it (OfferValveClientDownload).
  // Here only whether its DLLs are there: InstalledValveClient hashes and may replace the host, on this thread.
  const bool client = orbisdesk::PathExists(std::string(kValveClientFolder) + "/steamclient64.dll") &&
                      orbisdesk::PathExists(std::string(kValveClientFolder) + "/steamclient.dll");
  note("PWSTEAM steamstub_install app=%u valve_client=%d", game.app, client);
  if (!client)
    lines += WARN_LINE "本机尚未安装 Valve 的 Steam 客户端：没有它无法启动在线游戏。按开始时会提示下载一次（约 60 MB）。\n";
  return lines;
}

// 1 when a pending mode (or, without one and with_default, the default above) was put in effect, 0 when there was
// none (or it is the one in effect), -1 when it failed
int ApplyPendingLaunchMode(const Game& game, bool with_default) {
  if (game.non_steam || !game.app) return 0;
  int pending = TakePendingLaunchMode(game.app);
  const std::string root = GameRoot(game.app);
  orbisdesk::InstalledRecord record;
  const bool readable = !root.empty() && orbisdesk::ReadInstallRecord(root, &record);
  if (pending < 0) {
    if (!with_default || !readable || (pending = DefaultLaunchMode(root, record)) < 0) return 0;
    const bool applied = ApplyLaunchMode(game, record, pending);
    note("PWSTEAM launch_mode default app=%u mode=%s applied=%d quiet=%d", game.app, kModeNames[pending], applied,
         steam_ui_quiet);
    return applied ? 1 : -1;
  }
  if (!readable) {
    note("PWSTEAM launch_mode pending app=%u mode=%s applied=0 record=0", game.app, kModeNames[pending]);
    return -1;
  }
  if (pending == CurrentLaunchMode(root)) return 0;
  const bool applied = ApplyLaunchMode(game, record, pending);
  note("PWSTEAM launch_mode pending app=%u mode=%s applied=%d quiet=%d", game.app, kModeNames[pending], applied,
       steam_ui_quiet);
  return applied ? 1 : -1;
}

#include "steam_nonsteam_ui.inc.cpp"
#include "../epic/epic_ui.inc.cpp"  // native/epic: the Epic Games Store (by path: the S4 build has no -I native/epic)
#include "../gog/gog_ui.inc.cpp"    // native/gog: GOG (by path, as Epic's)

// One queued game, from the queue's front or Cross in Downloads: its saved choices, no pages of its own. Whatever
// stops it before its download starts (no plan, the drive or a move, a failed check) takes it out of the queue with
// a line under FINISHED, so the queue never waits on it.
void RunQueuedInstall(Shell& shell, const Game& game) {
  const std::uint32_t app = game.app;
  const auto saved = queued_install_options.find(app);
  const bool has_options = saved != queued_install_options.end();  // none when its options file failed to save
  bool skipped = false;
  if (has_options && game.epic) {
    skipped = !EpicRunQueued(shell, game, saved->second.storage_id);  // epic_ui.inc.cpp: nothing asked
  } else if (has_options && game.gog) {
    skipped = !GogRunQueued(shell, game, saved->second.storage_id);  // gog_ui.inc.cpp: nothing asked
  } else if (has_options) {
    const QueuedInstallOptions options = saved->second;
    InstallGame(shell.context, shell.session, shell.library, game, shell.installs, options.language, false, false,
                &options, &skipped);
  }
  const bool started = DownloadingApp(app);
  RemoveQueuedInstall(app);
  if (!started) {
    finished_downloads.insert(finished_downloads.begin(),
                              {app, game.name, !has_options
                                                   ? "NOT QUEUED WITH INSTALL CHOICES - ADD IT AGAIN"
                                                   : "SKIPPED - THE INSTALL PLAN OR SAVED DESTINATION IS NO LONGER VALID",
                               false});
    note("PWSTEAM install_queue not_started app=%u skipped=%d", app, skipped);
  }
}

void StartNextQueuedInstall(Shell& shell) {
  if (!queued_install_auto_start || DownloadRunning() || queued_installs.empty() || steam_client_queued) return;
  const std::uint32_t app = queued_installs.front();
  const auto found = std::find_if(shell.library.games.begin(), shell.library.games.end(),
                                  [app](const Game& game) { return game.app == app && !game.non_steam; });
  if (found == shell.library.games.end() && (EpicQueueWaiting(app) || GogQueueWaiting(app)))
    return;  // Epic's or GOG's list is still being read
  queued_install_auto_start = false;
  if (found == shell.library.games.end()) RemoveQueuedInstall(app);
  else RunQueuedInstall(shell, *found);
  // the next one, unless this one is downloading now (CollectDownload arms the queue again when it ends)
  if (!DownloadRunning()) queued_install_auto_start = !queued_installs.empty();
}

// the page's view and the action behind each button
bp::GameView GameViewFor(Shell& shell, const Game& game, std::vector<Action>* actions, orbisdesk::InstalledRecord* out_record) {
  bp::GameView view;
  view.frame = FrameFor(shell, bp::kLibrary);
  view.cover = CoverFor(shell, game);
  if (game.family_shared) view.status_chip = "家庭共享";
  const auto& info = Info(shell, game);
  const std::string root = GameRoot(game.app);
  orbisdesk::InstalledRecord record;
  const bool readable = info.installed && !info.offline && orbisdesk::ReadInstallRecord(root, &record);
  if (out_record) *out_record = record;
  const bool other_download = DownloadRunning() && !DownloadingApp(game.app);
  actions->clear();
  auto add = [&](const std::string& label, Action action, bool disabled = false) {
    view.buttons.push_back(label);
    view.disabled.push_back(disabled);
    actions->push_back(action);
  };
  const std::string where = info.drive_name.empty() ? "本机" : Upper(info.drive_name);
  if (orbisdesk::PendingGameMove(game.app)) {
    view.state = bp::kMovePending;
    view.status = "移动已中断 · 十字键继续";
    add("继续移动", kResumeMove);
    view.note = "副本校验完成前，原文件仍留在原处。";
  } else if (DownloadingApp(game.app)) {
    view.state = bp::kDownloading;
    download->Sample();
    const int permille = download->Permille();
    view.progress = permille;
    view.status = download->cancel.load() ? "正在暂停..."
                  : download->progress.phase.load() == 0 ? "下载中 · 正在准备..."
                  : "下载中 · " + Percent(permille) +
                        (download->fetching ? " · " + Size(static_cast<std::uint64_t>(download->rate)) + "/秒" : "");
    add("暂停下载", kPauseDownload, download->cancel.load());
    view.facts = {{"安装大小", Size(download->plan.install_bytes)},
                  {"安装到", orbisdesk::StorageWindowsPath(download->root, "")},
                  {"语言", LanguageName(download->plan.language.empty() ? "english" : download->plan.language)}};
    view.note = "下载会在后台继续，可同时使用 Steam 其他功能或桌面。暂停会保留已下载内容。";
  } else if (info.installed && info.offline) {
    view.state = bp::kOffline;
    view.cover.offline = true;
    view.status = "重新连接 " + where + " 以游玩、移动或更新此游戏";
    add("重新检查磁盘", kCheckDrives);
    view.note = "游戏文件仍保留在磁盘上。快捷方式指向 " + info.letter +
                "，磁盘恢复后即可再次使用。";
    view.note_warn = true;
  } else if (info.installed) {
    const bool running = (shell.running_app == game.app) || (readable && ExeRunning(record, root));
    const bool stub = readable && HasSteamStub(record);
    const auto cold = readable ? ReadColdClient(root) : ColdClientState{};
    // Valve Steam (Online) runs Valve's own client, so SteamStub finds a Steam client there: Play takes the entry as
    // full emulation does (Play's kModeOnline branch), the SteamStub block and note are for the other modes
    const bool online = readable && CurrentLaunchMode(root) == kModeOnline;
    const auto entry =
        orbisdesk::ChooseLaunchEntry(record.launches, record.checks, root, record.language, cold.on || online);
    if (running) {
      view.state = bp::kRunning;
      view.status = "运行中 · 从 Steam 启动";
      add(shell.running_app == game.app ? "继续游戏" : "运行中", kResumeGame, shell.running_app != game.app);
      add("校验与更新", kVerify, true);
      add("移动", kMove, true);
      view.note = "校验、移动或卸载前请先关闭游戏（OPTIONS）。覆盖层菜单的 Steam 项可在运行中的游戏上方回到本页。";
    } else {
      view.state = bp::kInstalled;
      view.status = "已安装于 " + where;
      view.cross_hint = InOrbisDesk();  // #217: CROSS TO <the selected button>
      if (InOrbisDesk()) add("开始游戏", kPlay, !entry.ok);
      add("校验与更新", kVerify, other_download);
      add("移动", kMove);
      add("语言", kLanguage, other_download);
      if (readable && InOrbisDesk()) add("可执行文件", kExecutable);
      if (InOrbisDesk() && HomeTilesAvailable()) {
        const bool tile = HomeTileMade(game.app);
        add(tile ? "移除 PS4 磁贴" : "添加到 PS4 主屏幕", kHomeTile, !tile && !entry.ok);
      }
      if (game.info.cloud.declared) add("云存档", kCloudSaves, other_download);
      if (cold.on) {
        view.status_chip = "ColdClient · 实验性";
        view.note = "开始游戏会通过 gbe_fork 的 ColdClient 加载器及其自带 Steam 客户端启动。"
                    "实验性：可能无法启动，游戏所需的其他启动器未提供。";
      } else if (online && entry.ok) {
        view.note = "开始游戏会先登录 Valve 的 Steam 客户端，再打开 " + Basename(entry.image) +
                    "。其快捷方式与 PS4 磁贴也会先以同样方式登录。";
      } else if (entry.chosen_missing) {
        view.note = "通过可执行文件所选的程序已不在游戏目录，开始时改用 Steam 的入口。可在可执行文件项中另选。";
        view.note_warn = true;
      } else if (stub && !(entry.ok && entry.chosen)) {
        view.note = "SteamStub DRM：此模式无法启动。按三角键选择推荐模式 Valve Steam（在线），开始时会先用你的账号登录 Valve 的 Steam 客户端。";
        view.note_warn = true;
      } else if (entry.ok) {
        view.note = "开始游戏会通过桌面打开 " + Basename(entry.image) + (entry.chosen ? "（可执行文件所选）" : "") +
                    "，与其桌面快捷方式相同。游戏将独占屏幕，关闭后返回大图模式。";
      } else {
        view.note = "此游戏没有可启动的 Windows 可执行文件：" + entry.skipped + ".";
        view.note_warn = true;
      }
    }
    view.chip = info.drive_name.empty() ? "" : Upper(info.drive_name);
    view.facts.push_back({"大小", Size(readable ? record.bytes : info.bytes)});
    view.facts.push_back({"位置", orbisdesk::StorageWindowsPath(root, "")});
    if (readable && (!record.executable.empty() || entry.chosen)) {
      // the arch of Steam's entry, or of the exe the user chose (read from it when Steam has no entry for it)
      std::string arch = entry.ok && entry.index < record.checks.size() ? record.checks[entry.index].arch : record.arch;
      if (entry.ok && entry.chosen && entry.index >= record.checks.size())
        arch = orbisdesk::ReadExeInfo(root + "/" + orbisdesk::ReadLaunchOverride(root).program).arch;
      view.facts.push_back({"启动", Basename(entry.ok ? entry.image : record.executable) + " \xc2\xb7 " + ArchName(arch) +
                                          (entry.ok && entry.chosen ? " \xc2\xb7 你的选择" : "") +
                                          (cold.on && entry.ok ? " \xc2\xb7 经 ColdClient 加载器" : "")});
    }
    view.facts.push_back({"语言", LanguageName(record.language.empty() ? "english" : record.language)});
    if (readable) {
      const int mode = CurrentLaunchMode(root), recommended = RecommendedLaunchMode(record);
      std::string value = kModeLabels[mode];
      if (mode != recommended && UserChoseLaunchMode(root))
        value += std::string("  \xc2\xb7  你的选择 \xc2\xb7 推荐：") + Upper(kModeLabels[recommended]);
      else if (mode == recommended)
        value += "  \xc2\xb7  推荐";
      view.facts.push_back({"启动模式", value + "  \xc2\xb7  三角键更改"});
      if (cold.last_seconds >= 0)
        view.facts.push_back({"上次运行", "运行 " + std::to_string(cold.last_seconds) + " 秒后关闭"});
    }
  } else {
    view.state = info.paused ? bp::kPaused : bp::kNotInstalled;
    view.cross_hint = true;  // #217: CROSS TO <the selected button>
    if (IsInstallQueued(game.app)) {
      view.status = "排队中 · 当前下载后开始";
      add("移出队列", kRemoveQueuedInstall);
    } else {
      view.status = info.paused ? "已暂停" : "未安装  \xc2\xb7  需 " + Size(game.windows_bytes);
      add(info.paused ? "继续下载" : "安装", info.paused ? kResumeDownload : kInstall, other_download);
      add("加入队列", kQueueInstall);
    }
    add("语言", kLanguage, other_download);
    const std::string id = DefaultStorageId();
    std::string to = "每次询问  \xc2\xb7  可在设置中更改";
    if (!id.empty()) {
      to = id == "internal" ? "Z: 内置" : "默认 USB 磁盘";
      for (const auto& drive : shell.drives)
        if (drive.id == id) to = DriveShort(drive);
    }
    view.facts = {{"安装大小", Size(game.windows_bytes)}, {"安装到", to}, {"语言", LanguageName(SteamLanguage())},
                  {"Windows", "此账号找到的 Windows 资源包"}};
    view.note = other_download ? download->name + " 正在下载。可将游戏加入队列，Steam 将按顺序安装。"
                               : "安装后会在桌面和开始菜单创建快捷方式，在此按开始即可启动。";
  }
  // the hints follow the state
  if (view.state == bp::kInstalled) {
    view.hints = {{bp::kCross, "", InOrbisDesk() ? "开始游戏" : "校验"}, {bp::kNoButton, bp::kLeftRight, "操作"},
                  {bp::kNoButton, "R1", "移动"}, {bp::kSquare, "", "语言"}};
    if (readable) view.hints.push_back({bp::kTriangle, "", "启动模式"});
    view.hints.push_back({bp::kNoButton, "OPTIONS", "卸载"});
    view.hints.push_back({bp::kCircle, "", "返回"});
  } else {
    view.hints = {{bp::kCross, "", view.buttons.empty() ? "" : view.buttons[0]}};
    if (view.buttons.size() > 1) view.hints.push_back({bp::kNoButton, bp::kLeftRight, "操作"});
    if (view.state == bp::kNotInstalled || view.state == bp::kPaused) view.hints.push_back({bp::kSquare, "", "语言"});
    view.hints.push_back({bp::kCircle, "", "返回"});
  }
  return view;
}

void GameScreen(Shell& shell, const Game& game) {
  if (game.non_steam) {
    NonSteamScreen(shell, game);
    return;
  }
  if (game.epic) {
    EpicGameScreen(shell, game);
    return;
  }
  if (game.gog) {
    GogGameScreen(shell, game);
    return;
  }
  int focus = 0;
  trace_note("PWSTEAM bigpicture game_page open");
  for (;;) {
    if (CollectDownload(shell.installs, true)) RefreshGame(shell, game);
    // 05.87: a mode the overlay's STEAM tab chose for this closed game goes in now, so the page and the overlay agree
    // (not while one of its programs runs: its Steam files may be in use; the overlay applies it when it closes)
    if (!shell.running_app && orbisdesk::PathExists(LaunchModesPath(game.app, ".next"))) {
      const std::string pending_root = GameRoot(game.app);
      orbisdesk::InstalledRecord pending_record;
      if (!pending_root.empty() && orbisdesk::ReadInstallRecord(pending_root, &pending_record) &&
          !ExeRunning(pending_record, pending_root))
        note("PWSTEAM launch_mode overlay page app=%u applied=%d", game.app, ApplyPendingLaunchMode(game, false));
    }
    StartNextQueuedInstall(shell);
    std::vector<Action> actions;
    orbisdesk::InstalledRecord record;
    bp::GameView view = GameViewFor(shell, game, &actions, &record);
    if (focus >= static_cast<int>(actions.size())) focus = 0;
    view.focus = focus;
    picker_backdrop = view;
    has_picker_backdrop = true;
    Present([&](bp::Painter& p) { bp::DrawGame(p, view); });
    const unsigned button =
        steam_ui_wait_for(STEAM_UI_CROSS | STEAM_UI_CIRCLE | STEAM_UI_TRIANGLE | STEAM_UI_SQUARE | STEAM_UI_OPTIONS |
                              STEAM_UI_R1 | STEAM_UI_LEFT | STEAM_UI_RIGHT,
                          DownloadingApp(game.app) ? 500 : 1000);
    if (!button) continue;
    if (button == STEAM_UI_CIRCLE) break;
    if (button == STEAM_UI_LEFT || button == STEAM_UI_RIGHT) {
      const int n = static_cast<int>(actions.size());
      if (n) focus = (focus + (button == STEAM_UI_RIGHT ? 1 : n - 1)) % n;
      continue;
    }
    Action action;
    if (button == STEAM_UI_CROSS) {
      if (actions.empty() || view.disabled[static_cast<std::size_t>(focus)]) continue;
      action = actions[static_cast<std::size_t>(focus)];
    } else if (button == STEAM_UI_SQUARE) {
      if (view.state != bp::kInstalled && view.state != bp::kNotInstalled && view.state != bp::kPaused) continue;
      action = kLanguage;
    } else if (button == STEAM_UI_R1) {
      if (view.state != bp::kInstalled) continue;
      action = kMove;
    } else if (button == STEAM_UI_OPTIONS) {
      if (view.state != bp::kInstalled) continue;
      action = kUninstall;
    } else {  // triangle: the launch mode
      if (view.state != bp::kInstalled || record.app != game.app) continue;
      LaunchModeMenu(game, view, record);
      continue;
    }
    switch (action) {
      case kPlay: PlayGame(shell, game); break;
      case kResumeGame: WaitForGame(shell); break;
      case kInstall:
      case kResumeDownload:
      case kVerify:
        InstallGame(shell.context, shell.session, shell.library, game, shell.installs, "", false);
        break;
      case kLanguage: InstallGame(shell.context, shell.session, shell.library, game, shell.installs, "", true); break;
      case kQueueInstall: InstallGame(shell.context, shell.session, shell.library, game, shell.installs, "", false, true); break;
      case kRemoveQueuedInstall: RemoveQueuedInstall(game.app); break;
      case kCloudSaves: SyncCloudGame(shell, game, false, true); break;
      case kMove:
        if (MoveGame(game)) {
          RefreshGame(shell, game);
          PlayGame(shell, game);
        }
        break;
      case kResumeMove: MoveGame(game); break;
      case kUninstall:
        if (UninstallGame(game, record)) focus = 0;
        break;
      case kCheckDrives: break;
      case kExecutable: SteamExecutableScreen(shell, game, record); break;
      case kHomeTile: HomeTileAction(shell, game, record); break;
      case kPauseDownload:
        if (download) download->cancel = true;
        break;
    }
    RefreshGame(shell, game);
    shell.drives_loaded = false;
  }
  has_picker_backdrop = false;
}

// ---- the power menu and leaving ----
enum ShellExit { kStay, kLeave, kSignOut };

// Restarts the title into `mode` ("desktop" or "bigpicture"); returns only when that failed.
void RestartInto(Shell& shell, const char* mode) {
  if (!pw_hw_restart_mode) {
    StorageMessage("RESTART\nTHIS ORBISDESK CANNOT SWITCH MODES. UPDATE IT.");
    return;
  }
  if (DownloadRunning()) PauseDownload(shell.installs);
  Splash(!strcmp(mode, "desktop") ? "正在打开桌面" : "正在打开 Steam 大图模式");
  // the library still loading in the background: stopped before the title restarts under it
  JoinLibraryRefresh(true);
  note("PWSTEAM bigpicture restart to=%s", mode);
  const char* reply = pw_hw_restart_mode(mode);
  note("PWSTEAM bigpicture restart failed reply=%s", reply ? reply : "(none)");
  StorageMessage(std::string("RESTART\nORBISDESK COULD NOT RESTART.\n") + (reply ? reply : ""));
}

// A game still in front: close it with the switch, go back to it, or stay. 0 cancel, 1 go on, 2 back to the game.
int GameStillRunning(Shell& shell, const std::string& label, const std::string& action, const HomeShelves& shelves) {
  const int programs = OpenPrograms();
  if (programs <= 0) return 1;
  std::string name = "一个程序";
  for (const auto& game : shell.library.games)
    if (game.app == shell.running_app) name = game.name;
  int selected = 1;  // the safe choice
  for (;;) {
    Present([&](bp::Painter& p) {
      bp::MenuView view;
      view.home = HomeViewFor(shell, shelves);
      view.home.shelf = -1;
      view.right_panel = false;
      view.label = label;
      view.title = name + " 仍在运行";
      view.text = "OrbisDesk 将重启，游戏会被关闭。游戏未保存的进度将会丢失。";
      view.rows = {action, "返回游戏", "取消"};
      view.selected = selected;
      view.hints = {{bp::kNoButton, bp::kUpDown, "选择"}, {bp::kCross, "", "确认"}, {bp::kCircle, "", "取消"}};
      bp::DrawMenu(p, view);
    });
    const unsigned button = steam_ui_wait(STEAM_UI_UP | STEAM_UI_DOWN | STEAM_UI_CROSS | STEAM_UI_CIRCLE);
    if (button == STEAM_UI_UP && selected > 0) --selected;
    else if (button == STEAM_UI_DOWN && selected < 2) ++selected;
    else if (button == STEAM_UI_CIRCLE) return 0;
    else if (button == STEAM_UI_CROSS) return selected == 0 ? 1 : selected == 1 ? 2 : 0;
  }
}

// Leaving the client with a download running pauses it, after the user agrees.
bool LeaveWithDownload(Shell& shell) {
  if (!DownloadRunning()) return true;
  if (!Confirm("下载", download->name + " 正在下载",
               "退出 Steam 会暂停下载。已下载的内容保留，下次安装时续传。",
               "暂停并退出", "留在 Steam", false, 1))
    return false;
  PauseDownload(shell.installs);
  return true;
}

ShellExit PowerMenu(Shell& shell) {
  const HomeShelves shelves = Shelves(shell);
  std::vector<std::string> rows;
  std::vector<int> icons;
  enum { kExitDesktop, kBackToDesktop, kCloseTitle, kExitClient, kCancel };
  std::vector<int> ids;
  if (InOrbisDesk() && shell.big_picture) rows.push_back("退出到桌面"), icons.push_back(SD_ICON_MONITOR), ids.push_back(kExitDesktop);
  if (InOrbisDesk() && !shell.big_picture) rows.push_back("返回桌面"), icons.push_back(SD_ICON_MONITOR), ids.push_back(kBackToDesktop);
  if (InOrbisDesk()) rows.push_back("关闭 OrbisDesk"), icons.push_back(SD_ICON_POWER), ids.push_back(kCloseTitle);
  if (!InOrbisDesk()) rows.push_back("退出"), icons.push_back(SD_ICON_POWER), ids.push_back(kExitClient);
  rows.push_back("取消"), icons.push_back(-1), ids.push_back(kCancel);
  int selected = 0;
  for (;;) {
    Present([&](bp::Painter& p) {
      bp::MenuView view;
      view.home = HomeViewFor(shell, shelves);
      view.home.frame.power_focus = true;
      view.home.shelf = -1;
      view.label = "电源";
      view.rows = rows;
      view.icons = icons;
      view.selected = selected;
      view.note = InOrbisDesk() ? "关闭 OrbisDesk 将返回 PS4 主屏幕。" : "";
      view.hints = {{bp::kNoButton, bp::kUpDown, "选择"}, {bp::kCross, "", "确认"}, {bp::kCircle, "", "关闭"}};
      bp::DrawMenu(p, view);
    });
    const unsigned button = steam_ui_wait(STEAM_UI_UP | STEAM_UI_DOWN | STEAM_UI_CROSS | STEAM_UI_CIRCLE | STEAM_UI_OPTIONS);
    if (button == STEAM_UI_UP && selected > 0) --selected;
    else if (button == STEAM_UI_DOWN && selected + 1 < static_cast<int>(rows.size())) ++selected;
    else if (button == STEAM_UI_CIRCLE || button == STEAM_UI_OPTIONS) return kStay;
    else if (button == STEAM_UI_CROSS) {
      const int id = ids[static_cast<std::size_t>(selected)];
      note("PWSTEAM bigpicture power choice=%d", id);
      if (id == kCancel) return kStay;
      if (id == kBackToDesktop || id == kExitClient) return LeaveWithDownload(shell) ? kLeave : kStay;
      if (id == kExitDesktop) {
        const int go = GameStillRunning(shell, "退出到桌面", "关闭游戏并退出到桌面", shelves);
        if (go == 2) {
          WaitForGame(shell);
          return kStay;
        }
        if (go == 1) RestartInto(shell, "desktop");
        return kStay;
      }
      if (id == kCloseTitle) {
        if (!Confirm("电源", "关闭 OrbisDesk",
                     "OrbisDesk 将关闭并返回 PS4 主屏幕。打开的程序会未保存关闭" +
                         std::string(DownloadRunning() ? "，下载也会暂停。" : "。"),
                     "关闭 OrbisDesk", "取消", true, 1))
          return kStay;
        if (DownloadRunning()) PauseDownload(shell.installs);
        note("PWSTEAM bigpicture close_title");
        if (pw_hw_close_title) pw_hw_close_title();
        StorageMessage("电源\nOrbisDesk 无法自行关闭，请按 PS 键。");
        return kStay;
      }
    }
  }
}

// O on a tab: inside the desktop it closes the client; in Big Picture it is the power menu
ShellExit Back(Shell& shell) {
  if (shell.big_picture) return PowerMenu(shell);
  return LeaveWithDownload(shell) ? kLeave : kStay;
}

// ---- the tabs ----
void DrawTab(Shell& shell) {
  switch (shell.tab) {
    case bp::kHome: {
      const auto shelves = Shelves(shell);
      auto view = HomeViewFor(shell, shelves);
      const int n = static_cast<int>(shell.home_shelf == 0 ? shelves.first.size() : shelves.second.size());
      if (shell.home_index[shell.home_shelf] >= n) shell.home_index[shell.home_shelf] = n ? n - 1 : 0;
      view.index = shell.home_index[shell.home_shelf];
      Present([&](bp::Painter& p) { bp::DrawHome(p, view); });
      break;
    }
    case bp::kLibrary: {
      const auto views = Views(shell);
      if (shell.lib_view >= static_cast<int>(views.names.size())) shell.lib_view = kViewAll;
      bp::LibraryView view;
      view.frame = FrameFor(shell, bp::kLibrary);
      std::size_t non_steam = 0, epic = 0;
      for (const auto& game : shell.library.games) non_steam += game.non_steam, epic += game.epic || game.gog;
      view.subtitle = std::to_string(shell.library.games.size() - non_steam - epic) + " STEAM GAMES WITH WINDOWS CONTENT \xc2\xb7 " +
                      std::to_string(shell.library.owned) + " OWNED" + EpicSubtitle() + GogSubtitle() +
                      (non_steam ? " \xc2\xb7 " + std::to_string(non_steam) + " LOCAL" : "");
      if (shell.library_refresh_asked) view.subtitle += " \xc2\xb7 ASKING STEAM AGAIN...";
      else if (!shell.library_refresh_note.empty()) view.subtitle += " \xc2\xb7 " + shell.library_refresh_note;
      view.add_tile = AddTileShown(shell, views);
      for (std::size_t i = 0; i < views.names.size(); ++i)
        view.views.push_back({views.names[i], static_cast<int>(views.games[i].size())});
      view.separator = views.separator;
      view.view = shell.lib_view;
      view.views_focus = shell.lib_views_focus;
      const auto& list = views.games[static_cast<std::size_t>(shell.lib_view)];
      const int cells = static_cast<int>(list.size()) + (view.add_tile ? 1 : 0);
      if (shell.lib_index >= cells) shell.lib_index = cells ? cells - 1 : 0;
      // covers for the twelve shown only
      const int first = std::max(0, shell.lib_index / 6 - 1) * 6;
      for (int i = 0; i < static_cast<int>(list.size()); ++i) {
        if (i >= first && i < first + 12) view.games.push_back(CoverFor(shell, *list[static_cast<std::size_t>(i)]));
        else {
          bp::Cover cover;
          cover.app = list[static_cast<std::size_t>(i)]->app;
          cover.name = list[static_cast<std::size_t>(i)]->name;
          view.games.push_back(cover);
        }
      }
      view.index = shell.lib_index;
      view.sort = SortName(shell.sort);
      view.store = FilterName(shell.store_filter);
      const std::string& shown = views.names[static_cast<std::size_t>(shell.lib_view)];
      const std::string narrowed = shell.store_filter < 0 ? "" : std::string(" 来自 ") + FilterName(shell.store_filter);
      view.empty = shell.lib_view == kViewInstalled ? "尚未安装游戏" + narrowed + "。"
                   : shown == "收藏"                ? "尚无收藏" + narrowed + "。在游戏上按方块键即可收藏。"
                   : shown == kEpicView             ? "尚无 Epic 游戏。请在设置 » Epic Games 账号中登录。"
                   : shown == kGogView              ? "尚无 GOG 游戏。请在设置 » GOG 账号中登录。"
                   : shown == kLocalView            ? "尚无本地游戏。"
                                                    : "尚无" + narrowed + "含 Windows 内容的游戏。";
      Present([&](bp::Painter& p) { bp::DrawLibrary(p, view); });
      break;
    }
    case bp::kDownloads: {
      bp::DownloadsView view;
      view.frame = FrameFor(shell, bp::kDownloads);
      int paused = 0;
      if (download) {
        download->Sample();
        view.active = true;
        for (const auto& game : shell.library.games)
          if (game.app == download->app) view.current.cover = CoverFor(shell, game);
        view.current.name = download->name;
        view.current.detail = download->steam_client
                                  ? std::string("Valve 官方文件，来自 Valve 服务器 \xc2\xb7 Z:\\orbisdesk\\steam-client")
                                  : "到 " + download->drive + " \xc2\xb7 " + orbisdesk::StorageWindowsPath(download->root, "");
        view.permille = download->Permille();
        const auto total = download->progress.total_bytes.load(), placed = download->progress.done_bytes.load();
        const int phase = download->progress.phase.load();
        view.percent_line = phase == 0 ? (download->steam_client ? "正在向 Valve 获取当前客户端..." : "正在准备...")
                            : phase == 2 ? "正在校验可执行文件..."
                            : phase == 3 ? "正在校验下载并解压..."
                            : Percent(view.permille) + "  \xc2\xb7  " + Size(placed) + " / " + Size(total);
        if (download->fetching && download->rate > 0) {
          const auto left = total > placed ? total - placed : 0;
          const auto minutes = static_cast<std::uint64_t>(static_cast<double>(left) / download->rate / 60.0) + 1;
          view.speed_line = Size(static_cast<std::uint64_t>(download->rate)) + "/秒 \xc2\xb7 约剩 " + std::to_string(minutes) +
                            " 分钟";
        } else if (phase == 1 && !download->steam_client) {
          view.speed_line = "正在校验本机已有内容";
        }
        if (download->cancel.load()) view.state_line = download->steam_client ? "正在停止..." : "正在暂停...";
        else if (download->done.load()) view.state_line = "正在完成...";
      }
      if (steam_client_queued) {
        view.queued.push_back({bp::Cover{}, kValveClientName, "排队中 · 当前下载后开始",
                               "方块键移除"});
      }
      for (const auto app : queued_installs) {
        const auto game = std::find_if(shell.library.games.begin(), shell.library.games.end(),
                                       [app](const Game& value) { return value.app == app; });
        if (game != shell.library.games.end())
          view.queued.push_back({CoverFor(shell, *game), game->name, "排队中 · 按顺序安装", "方块键移除"});
      }
      for (const auto& game : shell.library.games) {
        const auto& info = Info(shell, game);
        if (!info.paused || DownloadingApp(game.app)) continue;
        // Square resumes the selected paused game; while a download runs, Square pauses that one instead
        view.paused.push_back({CoverFor(shell, game), game.name, "已暂停", download ? "" : "方块键继续"});
        ++paused;
      }
      for (const auto& f : finished_downloads) view.finished.push_back({bp::Cover{}, f.name, f.detail, ""});
      view.subtitle = std::string(download ? "1 个下载中" : "无下载中") + " · " + std::to_string(paused) + " 已暂停" +
                      " · " + std::to_string(queued_installs.size() + (steam_client_queued ? 1 : 0)) + " 排队中";
      const int rows = (view.active ? 1 : 0) + static_cast<int>(view.queued.size() + view.paused.size() + view.finished.size());
      if (shell.dl_selected >= rows) shell.dl_selected = rows ? rows - 1 : 0;
      view.selected = shell.dl_selected;
      Present([&](bp::Painter& p) { bp::DrawDownloads(p, view); });
      break;
    }
    case bp::kStorage: {
      if (!shell.drives_loaded) LoadDrives(shell);
      bp::StorageView view;
      view.frame = FrameFor(shell, bp::kStorage);
      int installed = 0;
      for (const auto& [app, info] : shell.info) installed += info.installed;
      view.subtitle = std::to_string(shell.drives.size()) + (shell.drives.size() == 1 ? " 个磁盘" : " 个磁盘") + " · " +
                      std::to_string(installed) + " 个已安装游戏";
      if (shell.st_drive >= static_cast<int>(shell.drives.size())) shell.st_drive = 0;
      std::vector<std::vector<const Game*>> games(shell.drives.size());
      for (std::size_t d = 0; d < shell.drives.size(); ++d)
        for (const auto& game : shell.library.games) {
          const auto& info = Info(shell, game);
          if (info.installed && !info.offline && info.library == shell.drives[d].library) games[d].push_back(&game);
        }
      for (std::size_t d = 0; d < shell.drives.size(); ++d)
        view.drives.push_back({DriveShort(shell.drives[d]), static_cast<int>(games[d].size())});
      view.drive = shell.st_drive;
      view.games_focus = shell.st_games_focus;
      if (!shell.drives.empty()) {
        const auto& drive = shell.drives[static_cast<std::size_t>(shell.st_drive)];
        const auto& list = games[static_cast<std::size_t>(shell.st_drive)];
        view.name = DriveName(drive);
        if (!drive.id.empty() && drive.id == DefaultStorageId()) view.chip = "默认安装位置";
        view.paths = orbisdesk::StorageWindowsPath(drive.library, "") + " \xc2\xb7 " + drive.library;
        std::uint64_t steam = 0, epic = 0, gog = 0;
        for (const auto* game : list) {
          const auto bytes = Info(shell, *game).bytes;
          if (game->epic) epic += bytes;
          else if (game->gog) gog += bytes;
          else steam += bytes;
          view.games.push_back({game->name, Size(bytes)});
        }
        const auto total = drive.free.total_bytes, free = drive.free.bytes;
        if (drive.free.ok && total) {
          const auto used = total > free ? total - free : 0;
          view.steam_permille = static_cast<int>(std::min<std::uint64_t>(1000, steam * 1000 / total));
          view.epic_permille = static_cast<int>(std::min<std::uint64_t>(1000, epic * 1000 / total));
          view.gog_permille = static_cast<int>(std::min<std::uint64_t>(1000, gog * 1000 / total));
          const auto known_games = steam + epic + gog;
          const auto other = used > known_games ? used - known_games : 0;
          view.other_permille = static_cast<int>(std::min<std::uint64_t>(1000, other * 1000 / total));
          view.other_label = "其他文件 " + Size(other);
          view.free_label = Size(free) + " 可用 / 共 " + Size(total);
        } else {
          view.other_label = "其他文件未知";
          view.free_label = drive.free.ok ? Size(free) + " 可用" : "可用空间未知";
        }
        view.steam_label = "Steam 游戏 " + Size(steam);
        view.epic_label = "Epic 游戏 " + Size(epic);
        view.gog_label = "GOG 游戏 " + Size(gog);
        if (shell.st_game >= static_cast<int>(list.size())) shell.st_game = list.empty() ? 0 : static_cast<int>(list.size()) - 1;
        view.game = shell.st_game;
        view.note = drive.external ? "拔下此磁盘后，其上游戏将标记为磁盘离线，直到重新接回。数据不会丢失。"
                                   : "主机内置存储。方块键可将磁盘设为默认安装位置。";
      }
      Present([&](bp::Painter& p) { bp::DrawStorage(p, view); });
      break;
    }
    case bp::kSettings: {
      if (!shell.drives_loaded) LoadDrives(shell);
      bp::SettingsView view;
      view.frame = FrameFor(shell, bp::kSettings);
      view.subtitle = shell.session.account_name.empty() ? "已登录" : "已登录：" + shell.session.account_name;
      const std::string id = DefaultStorageId();
      std::string location = "每次询问";
      if (!id.empty()) {
        location = id == "internal" ? "Z: 内置" : "USB 驱动器（未连接）";
        for (const auto& drive : shell.drives)
          if (drive.id == id) location = Upper(DriveShort(drive));
      }
      std::vector<int> kinds;  // 0 startup, 1 location, 2 language, 3 switch, 4 account, 5 non-Steam, 6 shortcuts, 7 Steam Online, 10 release updates, 11 download connections, 12 Epic account, 13 GOG account (8 and 9: #171)
      if (InOrbisDesk()) {
        view.rows.push_back({"OrbisDesk 启动方式", StartupBigPicture() ? "Steam 大图模式" : "桌面", true, false});
        kinds.push_back(0);
      }
      view.rows.push_back({"安装位置", location, true, false});
      kinds.push_back(1);
      view.rows.push_back({"Steam 语言", LanguageName(SteamLanguage()), false, false});
      kinds.push_back(2);
      view.rows.push_back({"下载连接数", std::to_string(DownloadWorkers()), true, false});
      kinds.push_back(11);
      if (InOrbisDesk()) {
        view.rows.push_back({shell.big_picture ? "退出到桌面" : "重启进入 Steam 大图模式", "CROSS", false, true});
        kinds.push_back(3);
        view.rows.push_back({"添加非 Steam 游戏", "CROSS", false, true});
        kinds.push_back(5);
        view.rows.push_back({"创建快捷方式", "CROSS", false, true});
        kinds.push_back(6);
        bool host_active = false, host_in_use = false;
        {
          std::lock_guard<std::mutex> hold(steam_host_lock);
          host_active = steam_host.active, host_in_use = steam_host.in_use;
        }
        view.rows.push_back({"Steam 在线", host_in_use ? "使用中" : host_active ? "已登录 · 十字键停止" : "未运行",
                             false, !host_active});
        kinds.push_back(7);
        const auto update = ReleaseUpdateStatus();
        view.rows.push_back({"OrbisDesk 更新", ReleaseUpdateValue(update), false,
                             update.phase == ReleaseUpdatePhase::kChecking || update.phase == ReleaseUpdatePhase::kDownloading});
        kinds.push_back(10);
      }
      if (EpicAvailable()) {
        view.rows.push_back({"Epic Games 账号", EpicSettingValue(), false, true});
        kinds.push_back(12);
      }
      if (GogAvailable()) {
        view.rows.push_back({"GOG 账号", GogSettingValue(), false, true});
        kinds.push_back(13);
      }
      view.rows.push_back({"Steam 账号", shell.session.account_name.empty() ? "退出登录" : shell.session.account_name, false, false});
      kinds.push_back(4);
      if (shell.set_row >= static_cast<int>(view.rows.size())) shell.set_row = 0;
      view.selected = shell.set_row;
      switch (kinds[static_cast<std::size_t>(shell.set_row)]) {
        case 0:
          if (StartupBigPicture()) {
            view.lead = "OrbisDesk 启动时打开 Steam 大图模式。";
            view.detail = "通过“退出到桌面”可一步进入桌面。若大图模式无法打开，OrbisDesk 将改为启动桌面。";
          } else {
            view.lead = "OrbisDesk 启动时打开 Windows 桌面。";
            view.detail = "大图模式保留在启动项中，桌面的“打开 Steam 客户端”在桌面环境下仍可使用。";
          }
          view.saved = "下次启动时生效。已保存在主机 /data/orbisdesk/startup.ini。";
          break;
        case 1:
          view.lead = "新安装游戏的存放位置。";
          view.detail = "选择“每次询问”时，每次安装都会列出磁盘。选定某磁盘后，只要它处于连接状态，安装将直接存入该磁盘而不再询问；断开时重新列出磁盘。";
          break;
        case 2:
          view.lead = "新安装游戏向 Steam 请求的语言。";
          view.detail = "缺少该语言的游戏将以英文安装。已安装游戏保留原有语言，可在其页面的“语言”项更改。";
          break;
        case 11:
          view.lead = "Steam 或 Epic 下载同时获取的分片数量。";
          view.detail = "连接较远的服务器时单条连接传输量较小，增加连接数可加快下载，上限受网络与磁盘限制。减少连接数可给其他程序让出更多网络资源。多数情况 8 条即可。";
          view.saved = "下次下载时生效。已保存在主机 /data/orbisdesk/steam/download-workers.txt。";
          break;
        case 3:
          view.lead = shell.big_picture ? "OrbisDesk 将重启进入 Windows 桌面。" : "OrbisDesk 将重启进入 Steam 大图模式。";
          view.detail = "已打开的程序将关闭。上方的启动设置不会改变。";
          break;
        case 5:
          view.lead = "将主机上已有的 Windows 游戏添加到游戏库。";
          view.detail = "会列出在桌面、开始菜单快捷方式及游戏文件夹中找到的游戏，也可浏览选择 exe 文件。列表仅保存在本机，不会上传到 Steam。";
          break;
        case 6:
          view.lead = "为所有已安装的 Steam、Epic、GOG 游戏重新生成桌面与开始菜单快捷方式。";
          view.detail = "适用于重装 OrbisDesk 后保留下来的游戏：一步为全部游戏重建快捷方式，无需逐个验证。SteamStub、Epic、GOG 游戏的快捷方式与“开始游戏”效果相同。";
          break;
        case 7:
          view.lead = "Valve 的 Steam 客户端在多个在线游戏之间保持登录，下一个游戏可立即启动。";
          view.detail = "在没有在线游戏时，15 分钟后、退出登录或关闭 OrbisDesk 时会停止。十字键可立即停止；下一个在线游戏会重新登录。";
          break;
        case 10:
          DescribeReleaseUpdate(ReleaseUpdateStatus(), &view);
          break;
        case 12:
          EpicSettingText(&view);
          break;
        case 13:
          GogSettingText(&view);
          break;
        default:
          view.lead = "退出登录将删除本机保存的 Steam 会话。";
          view.detail = "已安装的游戏及其快捷方式保留。重新登录需使用手机上的 Steam 应用扫码。";
      }
      Present([&](bp::Painter& p) { bp::DrawSettings(p, view); });
      break;
    }
  }
}

// one button on the tab in front; kLeave or kSignOut to end the client
ShellExit TabButton(Shell& shell, unsigned button) {
  const unsigned directions = STEAM_UI_UP | STEAM_UI_DOWN | STEAM_UI_LEFT | STEAM_UI_RIGHT;
  switch (shell.tab) {
    case bp::kHome: {
      const auto shelves = Shelves(shell);
      const auto& list = shell.home_shelf == 0 ? shelves.first : shelves.second;
      int& index = shell.home_index[shell.home_shelf];
      if (button == STEAM_UI_UP) shell.home_shelf = 0;
      else if (button == STEAM_UI_DOWN && !shelves.second.empty()) shell.home_shelf = 1;
      else if (button == STEAM_UI_LEFT && index > 0) --index;
      else if (button == STEAM_UI_RIGHT && index + 1 < static_cast<int>(list.size())) ++index;
      else if (button == STEAM_UI_CROSS && index < static_cast<int>(list.size())) GameScreen(shell, *list[static_cast<std::size_t>(index)]);
      else if (button == STEAM_UI_SQUARE && index < static_cast<int>(list.size())) {
        const auto app = list[static_cast<std::size_t>(index)]->app;
        if (!shell.favorites.erase(app)) shell.favorites.insert(app);
        SaveFavorites(shell.favorites);
      } else if (button == STEAM_UI_CIRCLE) return Back(shell);
      return kStay;
    }
    case bp::kLibrary: {
      const auto views = Views(shell);
      const auto& list = views.games[static_cast<std::size_t>(std::min<int>(shell.lib_view, static_cast<int>(views.games.size()) - 1))];
      const int games_n = static_cast<int>(list.size());
      const bool tile = AddTileShown(shell, views);
      const int n = games_n + (tile ? 1 : 0);  // the add tile is the last cell
      if (shell.lib_views_focus) {
        if (button == STEAM_UI_UP && shell.lib_view > 0) --shell.lib_view, shell.lib_index = 0;
        else if (button == STEAM_UI_DOWN && shell.lib_view + 1 < static_cast<int>(views.names.size())) ++shell.lib_view, shell.lib_index = 0;
        else if ((button == STEAM_UI_RIGHT || button == STEAM_UI_CROSS) && n) shell.lib_views_focus = false;
        else if (button == STEAM_UI_SQUARE) {
          // the store filter: every store, then each one with games
          const auto stores = FilterStores(shell);
          std::size_t at = 0;
          for (std::size_t k = 0; k < stores.size(); ++k)
            if (stores[k] == shell.store_filter) at = k;
          shell.store_filter = stores[(at + 1) % stores.size()];
          shell.lib_index = 0;
          trace_note("PWSTEAM library store_filter=%s", FilterName(shell.store_filter));
        } else if (button == STEAM_UI_TRIANGLE && views.names[static_cast<std::size_t>(shell.lib_view)] == kEpicView)
          EpicRefresh();
        else if (button == STEAM_UI_TRIANGLE && views.names[static_cast<std::size_t>(shell.lib_view)] == kGogView)
          GogRefresh();
        else if (button == STEAM_UI_TRIANGLE) AskLibraryRefresh(shell);
        else if (button == STEAM_UI_CIRCLE) return Back(shell);
      } else {
        int& i = shell.lib_index;
        if (button == STEAM_UI_LEFT) {
          if (i % 6 == 0) shell.lib_views_focus = true;
          else --i;
        } else if (button == STEAM_UI_RIGHT && i + 1 < n) ++i;
        else if (button == STEAM_UI_UP && i >= 6) i -= 6;
        else if (button == STEAM_UI_DOWN && i + 6 < n) i += 6;
        else if (button == STEAM_UI_DOWN && i / 6 < (n - 1) / 6) i = n - 1;
        else if (button == STEAM_UI_CROSS && tile && i == games_n) AddNonSteam(shell);
        else if (button == STEAM_UI_CROSS && i < games_n) GameScreen(shell, *list[static_cast<std::size_t>(i)]);
        else if (button == STEAM_UI_SQUARE && i < games_n) {
          const auto app = list[static_cast<std::size_t>(i)]->app;
          if (!shell.favorites.erase(app)) shell.favorites.insert(app);
          SaveFavorites(shell.favorites);
        } else if (button == STEAM_UI_TRIANGLE) {
          shell.sort = (shell.sort + 1) % 3;
          shell.lib_index = 0;
        } else if (button == STEAM_UI_CIRCLE) shell.lib_views_focus = true;
      }
      return kStay;
    }
    case bp::kDownloads: {
      std::vector<const Game*> rows;  // active, queued, paused, finished; null is the Valve client
      if (download)
        for (const auto& game : shell.library.games)
          if (game.app == download->app) rows.push_back(&game);
      if (download && rows.empty()) rows.push_back(nullptr);
      const int valve_row = steam_client_queued ? static_cast<int>(rows.size()) : -1;
      if (steam_client_queued) rows.push_back(nullptr);
      const int game_queue_begin = static_cast<int>(rows.size());
      for (const auto app : queued_installs) {
        const auto found = std::find_if(shell.library.games.begin(), shell.library.games.end(),
                                       [app](const Game& game) { return game.app == app; });
        if (found != shell.library.games.end()) rows.push_back(&*found);
      }
      const int game_queue_end = static_cast<int>(rows.size());
      for (const auto& game : shell.library.games)
        if (Info(shell, game).paused && !DownloadingApp(game.app)) rows.push_back(&game);
      for (const auto& f : finished_downloads) {
        const Game* found = nullptr;
        for (const auto& game : shell.library.games)
          if (game.app == f.app) found = &game;
        rows.push_back(found);
      }
      const int n = static_cast<int>(rows.size());
      int& s = shell.dl_selected;
      if (button == STEAM_UI_UP && s > 0) --s;
      else if (button == STEAM_UI_DOWN && s + 1 < n) ++s;
      else if (button == STEAM_UI_CROSS && s >= game_queue_begin && s < game_queue_end && !DownloadRunning() &&
               rows[static_cast<std::size_t>(s)]) {
        const Game& game = *rows[static_cast<std::size_t>(s)];
        RunQueuedInstall(shell, game);  // Cross starts a queued game now, with the choices it was queued with
        RefreshGame(shell, game);
      } else if (button == STEAM_UI_CROSS && s < n && rows[static_cast<std::size_t>(s)])
        GameScreen(shell, *rows[static_cast<std::size_t>(s)]);
      else if (button == STEAM_UI_SQUARE) {
        if (s == valve_row) {
          steam_client_queued = nullptr;
          note("PWSTEAM valve_client queued_removed=1");
        } else if (s >= game_queue_begin && s < game_queue_end) {
          RemoveQueuedInstall(rows[static_cast<std::size_t>(s)]->app);
        } else if (DownloadRunning()) download->cancel = true;
        else if (s < n && rows[static_cast<std::size_t>(s)] && rows[static_cast<std::size_t>(s)]->epic &&
                 Info(shell, *rows[static_cast<std::size_t>(s)]).paused) {
          EpicResume(shell, *rows[static_cast<std::size_t>(s)]);
          RefreshGame(shell, *rows[static_cast<std::size_t>(s)]);
        } else if (s < n && rows[static_cast<std::size_t>(s)] && rows[static_cast<std::size_t>(s)]->gog &&
                   Info(shell, *rows[static_cast<std::size_t>(s)]).paused) {
          GogResume(shell, *rows[static_cast<std::size_t>(s)]);
          RefreshGame(shell, *rows[static_cast<std::size_t>(s)]);
        } else if (s < n && rows[static_cast<std::size_t>(s)] && Info(shell, *rows[static_cast<std::size_t>(s)]).paused) {
          InstallGame(shell.context, shell.session, shell.library, *rows[static_cast<std::size_t>(s)], shell.installs, "", false);
          RefreshGame(shell, *rows[static_cast<std::size_t>(s)]);
        }
      } else if (button == STEAM_UI_CIRCLE) return Back(shell);
      return kStay;
    }
    case bp::kStorage: {
      if (!shell.drives_loaded) LoadDrives(shell);
      const int drives = static_cast<int>(shell.drives.size());
      std::vector<const Game*> list;
      if (shell.st_drive < drives)
        for (const auto& game : shell.library.games) {
          const auto& info = Info(shell, game);
          if (info.installed && !info.offline && info.library == shell.drives[static_cast<std::size_t>(shell.st_drive)].library)
            list.push_back(&game);
        }
      const int n = static_cast<int>(list.size());
      if (button == STEAM_UI_TRIANGLE) {
        LoadDrives(shell);
        Refresh(shell);
      } else if (button == STEAM_UI_SQUARE && shell.st_drive < drives) {
        auto drive = shell.drives[static_cast<std::size_t>(shell.st_drive)];
        std::string error;
        if (orbisdesk::PrepareGameStorage(&drive, &error)) {
          SaveDefaultStorageId(drive.id == DefaultStorageId() ? "" : drive.id);
          shell.drives[static_cast<std::size_t>(shell.st_drive)].id = drive.id;
        } else {
          StorageMessage("STORAGE\n" + error);
        }
      } else if (shell.st_games_focus) {
        if (button == STEAM_UI_UP && shell.st_game > 0) --shell.st_game;
        else if (button == STEAM_UI_DOWN && shell.st_game + 1 < n) ++shell.st_game;
        else if (button == STEAM_UI_LEFT || button == STEAM_UI_CIRCLE) shell.st_games_focus = false;
        else if (button == STEAM_UI_CROSS && shell.st_game < n) GameScreen(shell, *list[static_cast<std::size_t>(shell.st_game)]);
      } else {
        if (button == STEAM_UI_UP && shell.st_drive > 0) --shell.st_drive, shell.st_game = 0;
        else if (button == STEAM_UI_DOWN && shell.st_drive + 1 < drives) ++shell.st_drive, shell.st_game = 0;
        else if ((button == STEAM_UI_RIGHT || button == STEAM_UI_CROSS) && n) shell.st_games_focus = true;
        else if (button == STEAM_UI_CIRCLE) return Back(shell);
      }
      return kStay;
    }
    case bp::kSettings: {
      std::vector<int> kinds;
      if (InOrbisDesk()) kinds.push_back(0);
      kinds.push_back(1);
      kinds.push_back(2);
      kinds.push_back(11);
      if (InOrbisDesk()) kinds.push_back(3), kinds.push_back(5), kinds.push_back(6), kinds.push_back(7), kinds.push_back(10);
      if (EpicAvailable()) kinds.push_back(12);
      if (GogAvailable()) kinds.push_back(13);
      kinds.push_back(4);
      const int n = static_cast<int>(kinds.size());
      int& row = shell.set_row;
      const int kind = kinds[static_cast<std::size_t>(std::min(row, n - 1))];
      if (button == STEAM_UI_UP && row > 0) --row;
      else if (button == STEAM_UI_DOWN && row + 1 < n) ++row;
      else if (button == STEAM_UI_CIRCLE) return Back(shell);
      else if (kind == 0 && (button & (STEAM_UI_LEFT | STEAM_UI_RIGHT | STEAM_UI_CROSS))) {
        if (!SaveStartupMode(!StartupBigPicture())) StorageMessage("SETTINGS\nTHE STARTUP MODE COULD NOT BE SAVED.");
      } else if (kind == 1 && (button & (STEAM_UI_LEFT | STEAM_UI_RIGHT | STEAM_UI_CROSS))) {
        std::vector<std::string> ids = {""};
        for (const auto& drive : shell.drives) ids.push_back(drive.id.empty() ? "?" + drive.library : drive.id);
        const std::string current = DefaultStorageId();
        int at = 0;
        for (std::size_t i = 0; i < ids.size(); ++i)
          if (ids[i] == current) at = static_cast<int>(i);
        const int count = static_cast<int>(ids.size());
        at = (at + (button == STEAM_UI_LEFT ? count - 1 : 1)) % count;
        std::string id = ids[static_cast<std::size_t>(at)];
        if (!id.empty() && id[0] == '?') {
          // a USB drive without its library id yet: preparing it writes one
          for (auto& drive : shell.drives)
            if ("?" + drive.library == id) {
              std::string error;
              if (orbisdesk::PrepareGameStorage(&drive, &error)) id = drive.id;
              else {
                StorageMessage("STORAGE\n" + error);
                id.clear();
              }
            }
        }
        SaveDefaultStorageId(id);
      } else if (kind == 2 && button == STEAM_UI_CROSS) {
        const std::string current = SteamLanguage();
        const std::string chosen = ChooseLanguage(
            "Steam 语言\n新安装游戏向 Steam 请求此语言。缺少该语言的游戏将以英文安装。已安装游戏保留原有语言，可在其页面的“语言”项更改。\n",
            kSteamLanguages, current, "使用此语言");
        if (!chosen.empty() && chosen != current) {
          const bool saved = WriteText(kSteamLanguageFile, chosen + "\n", 0644);
          note("PWSTEAM steam_language set=%s saved=%d errno=%d", chosen.c_str(), saved, saved ? 0 : errno);
          if (!saved) StorageMessage("Steam 语言\n语言保存失败。");
        }
      } else if (kind == 11 && (button & (STEAM_UI_LEFT | STEAM_UI_RIGHT | STEAM_UI_CROSS))) {
        const int count = static_cast<int>(kDownloadWorkerChoices.size());
        int at = 0;
        for (int i = 0; i < count; ++i)
          if (kDownloadWorkerChoices[static_cast<std::size_t>(i)] == DownloadWorkers()) at = i;
        at = (at + (button == STEAM_UI_LEFT ? count - 1 : 1)) % count;
        const int chosen = kDownloadWorkerChoices[static_cast<std::size_t>(at)];
        const bool saved = WriteText(kDownloadWorkersFile, std::to_string(chosen) + "\n", 0644);
        note("PWSTEAM download_workers set=%d saved=%d errno=%d", chosen, saved, saved ? 0 : errno);
        if (!saved) StorageMessage("下载连接数\n设置保存失败。");
      } else if (kind == 3 && button == STEAM_UI_CROSS) {
        if (shell.big_picture) {
          const int go = GameStillRunning(shell, "退出到桌面", "关闭游戏并退出到桌面", Shelves(shell));
          if (go == 2) WaitForGame(shell);
          else if (go == 1) RestartInto(shell, "desktop");
        } else if (Confirm("Steam 大图模式", "重启进入 Steam 大图模式",
                           "桌面关闭后，OrbisDesk 将重启进入 Steam 大图模式。已打开的程序将在未保存的情况下关闭。",
                           "重启", "取消", true, 1)) {
          RestartInto(shell, "bigpicture");
        }
      } else if (kind == 5 && button == STEAM_UI_CROSS) {
        AddNonSteam(shell);
      } else if (kind == 6 && button == STEAM_UI_CROSS) {
        CreateAllShortcuts(shell);
      } else if (kind == 7 && button == STEAM_UI_CROSS) {
        if (SteamHostInUse()) {
          StorageMessage("Steam 在线\n仍有在线游戏在运行，请先关闭。");
        } else {
          Splash("正在停止 Steam 在线");
          StopSteamHostNow("settings");
        }
      } else if (kind == 10 && button == STEAM_UI_CROSS) {
        const auto update = ReleaseUpdateStatus();
        if (update.phase == ReleaseUpdatePhase::kAvailable) {
          const std::string prompt = "下载 OrbisDesk " + update.version + "?\n\n" + Size(update.size) +
                                     "将保存到 /DATA/PKG。安装包已做 SHA-256 校验，不会自动安装。";
          if (Confirm("OrbisDesk 更新", "下载已发布版本", prompt, "下载", "取消", false))
            StartReleaseUpdateJob(shell.context.ca, true);
        } else if (update.phase == ReleaseUpdatePhase::kDownloaded) {
          StorageMessage("OrbisDesk 更新\n安装包已校验，路径：\n" + update.path + "\n请使用 GoldHEN 安装器安装。");
        } else if (update.phase != ReleaseUpdatePhase::kChecking && update.phase != ReleaseUpdatePhase::kDownloading) {
          StartReleaseUpdateJob(shell.context.ca, false);
        }
      } else if (kind == 12 && button == STEAM_UI_CROSS) {
        EpicAccountScreen(shell);
      } else if (kind == 13 && button == STEAM_UI_CROSS) {
        GogAccountScreen(shell);
      } else if (kind == 4 && button == STEAM_UI_CROSS) {
        if (DownloadRunning()) StorageMessage("SIGN OUT\nPAUSE THE DOWNLOAD FIRST.");
        else if (ConfirmSignOut()) return kSignOut;
      }
      (void)directions;
      return kStay;
    }
  }
  return kStay;
}

// The covers, installed games first.
void StartCovers(Shell& shell) {
  std::vector<std::uint32_t> apps;
  for (const auto& game : shell.library.games)
    if (!game.non_steam && !game.epic && !game.gog && Info(shell, game).installed) apps.push_back(game.app);
  for (const auto& game : shell.library.games)
    if (!game.non_steam && !game.epic && !game.gog && !Info(shell, game).installed) apps.push_back(game.app);
  shell.covers.Start(kArtDir, apps, ArtFetch(shell), [] { steam_ui_poke(); }, note);
}

// The background load came back: a complete one replaces the cached list (a game bought since shows
// up, one gone leaves), an incomplete one leaves it. Only here, between screens, where nothing holds
// a reference into the old list.
void TakeLibraryRefresh(Shell& shell) {
  if (!library_refresh || !(library_refresh->done.load() || library_refresh->joined)) return;
  const bool complete = JoinLibraryRefresh(false);
  std::size_t added = 0;
  if (complete) {
    std::set<std::uint32_t> before, after;
    for (const auto& game : shell.library.games)
      if (!game.non_steam && !game.epic && !game.gog) before.insert(game.app);
    for (const auto& game : library_refresh->result.games) after.insert(game.app);
    for (const auto app : after) added += before.count(app) == 0;
    shell.library = std::move(library_refresh->result);
    MergeNonSteam(&shell.library);
    MergeEpic(&shell.library);
    MergeGog(&shell.library);
    shell.info.clear();
    Refresh(shell);
    if (before != after) StartCovers(shell);
    trace_note("PWSTEAM library refresh applied games=%zu changed=%d", shell.library.games.size(), before != after);
  }
  if (shell.library_refresh_asked) {
    shell.library_refresh_asked = false;
    shell.library_refresh_note = !complete ? "STEAM DID NOT ANSWER: THE LIST STAYS"
                                 : added   ? "UPDATED: " + std::to_string(added) + " NEW"
                                           : "UPDATED: NOTHING NEW";
    note("PWSTEAM library refresh asked complete=%d games=%zu new=%zu", complete, shell.library.games.size(), added);
  }
  library_refresh.reset();
  steam_ui_poke();
}

// 05.84: Library's REFRESH (Triangle on its views): Big Picture's own start load again, for a game bought since.
// One load at a time: asking while the start's is still out waits for that one. TakeLibraryRefresh applies it.
void AskLibraryRefresh(Shell& shell) {
  shell.library_refresh_asked = true;
  shell.library_refresh_note.clear();
  if (library_refresh) return;
  StartLibraryRefresh(shell.context, shell.session);
  note("PWSTEAM library refresh asked threaded=%d", library_refresh->threaded);
  if (!library_refresh->threaded) {  // no thread: in front of the user
    steam_ui_show("LIBRARY\nASKING STEAM FOR YOUR GAMES AGAIN...\n", nullptr);
    JoinLibraryRefresh(false);
  }
}

// The client's screens. True when the user signed out.
bool BigPictureShell(Context& context, const playden::StoredSession& session, Library& library, Installs* installs) {
  MergeNonSteam(&library);
  Shell shell(context, session, library, installs);
  frame_covers = &shell.covers;
  struct FrameCoversReset {
    ~FrameCoversReset() { frame_covers = nullptr; }  // before the shell (and its covers) goes
  } frame_covers_reset;
  shell.big_picture = BigPictureBoot();
  shell.favorites = LoadFavorites();
  shell.played = LoadPlayed();
  LoadQueuedInstalls();
  queued_install_auto_start = !queued_installs.empty();
  background_installs = true;
  picker_default_id = DefaultStorageId;
  steam_ui_started();  // past network, session and library: a Big Picture start that worked
  ClaimSteamRegistration(0, false);
  trace_note("PWSTEAM bigpicture open mode=%s games=%zu favorites=%zu", shell.big_picture ? "bigpicture" : "client",
       library.games.size(), shell.favorites.size());
  StartEpic(shell);
  MergeEpic(&shell.library);
  StartGog(shell);
  MergeGog(&shell.library);
  Refresh(shell);
  StartCovers(shell);
  // Big Picture's own start: the client in front of a desktop without a shell
  if (shell.big_picture) shell.tab = bp::kHome;
  ShellExit exit = kStay;
  const unsigned all = STEAM_UI_CROSS | STEAM_UI_CIRCLE | STEAM_UI_TRIANGLE | STEAM_UI_SQUARE | STEAM_UI_UP | STEAM_UI_DOWN |
                       STEAM_UI_LEFT | STEAM_UI_RIGHT | STEAM_UI_L1 | STEAM_UI_R1 | STEAM_UI_OPTIONS;
  while (exit == kStay) {
    if (CollectDownload(installs, true)) Refresh(shell);
    StartNextQueuedInstall(shell);
    TakeLibraryRefresh(shell);
    TakeEpic(shell);
    TakeGog(shell);
    if (shell.nonsteam_dirty) {
      shell.nonsteam_dirty = false;
      MergeNonSteam(&shell.library);
      MergeEpic(&shell.library);
      MergeGog(&shell.library);
      shell.info.clear();
      Refresh(shell);
    }
    // an Online game's shortcut, tile or steam://run (OnlineRequest)
    if (ServeOnlineRequest(shell)) {
      exit = kLeave;
      break;
    }
    // the overlay or Start asked for Steam while it was already up: nothing to do
    steam_ui_show_requested();
    DrawTab(shell);
    const unsigned button = steam_ui_wait_for(all, download ? 1000 : 5000);
    if (!button) continue;
    if (button == STEAM_UI_L1 || button == STEAM_UI_R1) {
      shell.tab = (shell.tab + (button == STEAM_UI_R1 ? 1 : bp::kTabs - 1)) % bp::kTabs;
      if (shell.tab == bp::kStorage || shell.tab == bp::kSettings) shell.drives_loaded = false;
      if (shell.tab == bp::kDownloads || shell.tab == bp::kHome) Refresh(shell);
      trace_note("PWSTEAM bigpicture tab=%d", shell.tab);
      continue;
    }
    if (button == STEAM_UI_OPTIONS) {
      exit = PowerMenu(shell);
      continue;
    }
    exit = TabButton(shell, button);
  }
  if (exit == kSignOut && DownloadRunning()) PauseDownload(installs);
  shell.covers.Stop();
  StopEpicCovers();
  StopGogCovers();
  background_installs = false;
  picker_default_id = nullptr;
  trace_note("PWSTEAM bigpicture close reason=%s", exit == kSignOut ? "sign_out" : "leave");
  return exit == kSignOut;
}
