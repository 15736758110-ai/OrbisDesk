// SPDX-License-Identifier: GPL-3.0-or-later
// The GOG account worker and installer glue (native/gog) against a fake GOG: Playden's stub transport and CDN
// (tests/gog, synthetic data only). Signs in with a code, reads the library, installs a gen 2 build (its info file, a
// registry script, a stop and a resume, its redistributables from the dependency store) and a gen 1 build, updates an
// installed game to a second build (stopped and resumed, waiting for the game, put in place offline, with a DLC bought
// since), discards an update, updates a gen 1 build, checks what the first Play runs of the redistributables, and
// checks no token reaches a log line. Run by tests/test_gog_host.py.

#include "gog/gog_cdn_stub.h"
#include "gog/gog_synthetic_game.h"
#include "gog/gog_stub_transport.h"
#include "gog/info_file.h"

#include "gog_account.h"
#include "gog_details.h"
#include "gog_install.h"
#include "gog_library.h"
#include "gog/installer.h"
#include "gog/plan_file.h"
#include "installs/install_record.h"
#include "gog_redist.h"
#include "steam_nonsteam_redist.h"
#include "gog/content.h"

#include <fstream>
#include <sys/stat.h>

#include <atomic>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <filesystem>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
namespace og = orbisdesk::gog;
using namespace gog_test;
using namespace std::chrono_literals;

namespace {

std::string g_fixtures;
fs::path g_scratch;

const std::string kExe = RandomBytes(150 * 1024, 21);
const std::string kData = RandomBytes(3 * 64 * 1024 + 999, 22);
const std::string kMusic = RandomBytes(40 * 1024, 23);
const std::string kBig = RandomBytes(5 * 1024 * 1024 + 4321, 24);  // spans many 64 KB blocks and two batches
// HKLM and HKCU values, with {app}: the seed carries them. The roots are spelled both ways GOG's scripts do: Diablo's
// (1412601690) writes "HKLM" and "HKCU", which were dropped before.
const std::string kScript = R"({"actions":[
 {"install":{"action":"setRegistry","arguments":{"root":"HKEY_LOCAL_MACHINE","subkey":"Software\\GOG.com\\Games\\{productID}","valueName":"PATH","valueData":"{app}","valueType":"string"}},"languages":["*"],"name":"path"},
 {"install":{"action":"setRegistry","arguments":{"root":"HKCU","subkey":"Software\\Synthetic","valueName":"Volume","valueData":"16","valueType":"dword"}},"languages":["*"],"name":"volume"},
 {"install":{"action":"setRegistry","arguments":{"deleteSubkeys":true,"root":"HKLM","subkey":"Software\\Blizzard Entertainment\\Archives","valueName":"DiabloCD","valueData":"{app}\\","valueType":"string"}},"languages":["*"],"name":"cd"}
],"productId":"1900000001"})";
// GOG Galaxy's key (GalaxyGameKey): path, gameID, productID, gameName, buildId, langCode, and with a program exe,
// exeFile, workingDir, launchCommand, launchParam; then the script's three
constexpr std::size_t kSeedValues = 11 + 3;

// GOG's public dependency store (content-system.gog.com/dependencies/repository?generation=2, 2026-12-13): IDs,
// programs and switches as it lists them; the files are synthetic.
const std::string kVc2008 = RandomBytes(40 * 1024, 31);
const std::string kDxSetup = RandomBytes(30 * 1024, 32);
const std::string kDxCab = RandomBytes(70 * 1024, 33);
const std::string kPhysxMsi = RandomBytes(50 * 1024, 34);
const std::string kOalinst = RandomBytes(20 * 1024, 35);

std::vector<StoreDependency> DependencyStore() {
  StoreDependency vc2008;
  vc2008.id = "MSVC2008";
  vc2008.exe_path = "__redist/MSVC2008/vcredist_x86.exe";
  vc2008.arguments_json = "\"/q\"";
  vc2008.files.push_back({"DepotFile", "__redist/MSVC2008/vcredist_x86.exe", kVc2008});
  StoreDependency directx;
  directx.id = "DirectX";
  directx.exe_path = "__redist/DirectX/DXSETUP.exe";
  directx.arguments_json = "\"/silent\"";
  directx.files.push_back({"DepotFile", "__redist\\DirectX\\DXSETUP.exe", kDxSetup});
  directx.files.push_back({"DepotFile", "__redist/DirectX/Jun2010_d3dx9_43_x86.cab", kDxCab, {32 * 1024, 38 * 1024}});
  StoreDependency physx;
  physx.id = "PHYSXLEGACY";
  physx.exe_path = "__redist/PHYSXLEGACY/PhysX-9.13.0604-SystemSoftware-Legacy.msi";
  physx.arguments_json = "\"/passive /norestart\"";
  physx.files.push_back({"DepotFile", "__redist/PHYSXLEGACY/PhysX-9.13.0604-SystemSoftware-Legacy.msi", kPhysxMsi});
  StoreDependency openal;
  openal.id = "openAL";
  openal.exe_path = "__redist/openAL/oalinst.exe";
  openal.arguments_json = "\"/S\"";
  openal.files.push_back({"DepotFile", "__redist/openAL/oalinst.exe", kOalinst});
  return {vc2008, directx, physx, openal};
}

std::string Text(const fs::path& path) {
  std::error_code error;
  return fs::exists(path, error) ? ReadFile(path.string()) : std::string();
}

void WaitFor(const std::function<bool()>& done, const char* what) {
  const auto until = std::chrono::steady_clock::now() + 30s;
  while (!done()) {
    if (std::chrono::steady_clock::now() > until) {
      std::fprintf(stderr, "timed out waiting for %s\n", what);
      std::exit(1);
    }
    std::this_thread::sleep_for(2ms);
  }
}

std::string Hash(std::uint64_t id, char kind) {
  char digits[65];
  std::snprintf(digits, sizeof(digits), "%064" PRIx64, id);
  std::string hash(digits);
  hash[0] = kind;
  return hash;
}

std::string ProductJson(std::uint64_t id) {
  const std::string text = std::to_string(id);
  const std::string art = "https://images.gog.com/" + Hash(id, 'a') + "{formatter}.{ext}?namespace=gamesdb";
  return R"({"external_id":")" + text + R"(","type":"game","title":{"*":"Default","en-US":"Synthetic Game )" + text +
         R"("},"supported_operating_systems":[{"slug":"windows","name":"Windows"}],"dlcs":[],)" +
         R"("game":{"visible_in_library":true,"developers":[{"name":"Synthetic Studio"}],)" +
         R"("vertical_cover":{"url_format":")" + art + R"("},"background":{"url_format":")" + art + R"("}}})";
}

Game SyntheticGame() {
  Game game;
  GameDepot main;
  main.files.push_back({"DepotFile", "bin\\Game.exe", kExe, {50 * 1024, 50 * 1024, 50 * 1024}});
  main.files.push_back({"DepotFile", "data\\level.dat", kData, {64 * 1024, 64 * 1024, 64 * 1024, 999}});
  main.files.push_back({"DepotFile", "Music/theme.ogg", kMusic});
  std::vector<std::size_t> pieces;
  for (std::size_t left = kBig.size(); left; left -= std::min<std::size_t>(left, 333 * 1024))
    pieces.push_back(std::min<std::size_t>(left, 333 * 1024));  // unaligned chunks
  main.files.push_back({"DepotFile", "data\\big.pak", kBig, pieces});
  game.depots.push_back(main);
  GameDepot gog;
  gog.languages = {"en-US"};
  gog.gog = true;
  gog.files.push_back({"DepotFile", "goggame-1900000001.info", ReadFile(g_fixtures + "/goggame-1900000001.info")});
  gog.files.push_back({"DepotFile", "goggame-1900000001.script", kScript});
  game.depots.push_back(gog);
  return game;
}

struct World {
  fs::path base;
  CdnStub cdn;
  Stub auth;
  std::mutex log_mutex;
  std::vector<std::string> logs;
  std::unique_ptr<og::Account> account;
  std::atomic<int> chunks{0};
  std::atomic<int> stop_after{-1};  // chunk requests past it fail as canceled once `cancel` is set
  std::atomic<bool> cancel{false};
  std::atomic<bool> offline{false};  // every content request fails as if GOG couldn't be reached

  explicit World(const char* name) {
    base = g_scratch / name;
    fs::remove_all(base);
    fs::create_directories(base / "gog");
    cdn.SetOwned("{\"owned\":[1900000001]}");
    cdn.SetSecureLink(ReadFile(g_fixtures + "/secure-link-200.json"));
    cdn.SetSecureLinkV1(ReadFile(g_fixtures + "/secure-link-gen1-200.json"));
    auth.SetProducts([](std::uint64_t id, const std::string&) { return Stub::Step{Answer(200, ProductJson(id)), nullptr}; });
  }
  ~World() {
    account.reset();
    fs::remove_all(base);
  }
  void Log(const std::string& line) {
    std::lock_guard<std::mutex> lock(log_mutex);
    logs.push_back(line);
  }
  void StartAccount() {
    og::Account::Options options;
    options.dir = (base / "gog").string();
    options.transport = auth.Transport();
    options.log = [this](const std::string& line) { Log(line); };
    account = std::make_unique<og::Account>(std::move(options));
    account->Start();
  }
  void SignIn() {
    StartAccount();
    WaitFor([&] { return account->View().state == og::AccountState::kSignedOut; }, "signed out at start");
    auth.Script(Endpoint::kToken, Tokens(1));
    auth.Script(Endpoint::kUser, Answer(200, ReadFile(g_fixtures + "/user-data.json")));
    auth.Script(Endpoint::kOwned, Answer(200, "{\"owned\":[1900000001]}"));
    account->BeginSignIn();
    CHECK(account->View().state == og::AccountState::kWaiting);
    CHECK(account->SubmitCode("SyntheticCode-host-0123456789"));
    WaitFor([&] {
      const auto view = account->View();
      return view.state == og::AccountState::kSignedIn && !view.loading && !view.games.empty();
    }, "signed in with the library");
    const auto view = account->View();
    CHECK(view.username == kUsername);
    CHECK(view.games.size() == 1 && view.games[0].product_id == kBase && view.games[0].title == "Synthetic Game 1900000001");
    CHECK(og::IsGogImageUrl(view.games[0].cover_url));
  }
  playden::gog::Transport Content() {
    auto inner = cdn.Transport();
    return [this, inner](const HttpRequest& request, const std::atomic<bool>& stop) mutable {
      if (offline) return Failure(playden::steam::HttpError::kConnectionFailed);
      if (request.url.find("/content-system/v2/store/") != std::string::npos) {
        const int n = chunks++;
        if (stop_after >= 0 && n >= stop_after) {
          cancel = true;
          return Failure(playden::steam::HttpError::kCanceled);
        }
      }
      return inner(request, stop);
    };
  }
  og::InstallOutcome Install(const fs::path& root, const std::atomic<bool>& stop) {
    og::InstallJob job;
    job.product_id = kBase;
    job.title = "Synthetic Game";
    job.root = root.string();
    job.language = "english";
    job.windows_root = "D:\\GOG Games\\1900000001";
    og::InstallHooks hooks;
    hooks.make_transport = [this] { return Content(); };
    hooks.free_bytes = [](const std::string&) { return std::uint64_t{1} << 40; };
    hooks.log = [this](const std::string& line) { Log(line); };
    hooks.unix_seconds = [] { return std::int64_t{1900000000}; };
    hooks.parallel = 4;
    return og::RunInstall(*account, job, hooks, stop);
  }
  og::UpdateOutcome Update(const fs::path& root, const std::atomic<bool>& stop, bool game_running = false) {
    og::InstallHooks hooks;
    hooks.make_transport = [this] { return Content(); };
    hooks.free_bytes = [](const std::string&) { return std::uint64_t{1} << 40; };
    hooks.log = [this](const std::string& line) { Log(line); };
    hooks.unix_seconds = [] { return std::int64_t{1900000100}; };
    hooks.parallel = 4;
    return og::RunUpdate(*account, root.string(), "D:\\GOG Games\\1900000001", hooks, stop, {},
                         [game_running] { return !game_running; });
  }
  og::GameDetails Details() {
    const std::atomic<bool> no_cancel{false};
    return og::FetchGameDetails(*account, kBase, "english", (base / "measure").string(), [this] { return Content(); },
                                no_cancel, [this](const std::string& line) { Log(line); });
  }
  bool Logged(const std::string& start) {
    std::lock_guard<std::mutex> lock(log_mutex);
    for (const auto& line : logs)
      if (line.rfind(start, 0) == 0) return true;
    return false;
  }
  void NoSecretsLogged() {
    std::lock_guard<std::mutex> lock(log_mutex);
    CHECK(!logs.empty());
    for (const auto& line : logs) {
      CHECK(line.rfind("PWGOG ", 0) == 0);
      for (const char* secret : {"synthetic-access", "synthetic-refresh", "SyntheticCode", "synthetic-fastly-signature",
                                 "synthetic-gcore-signature", "token="})
        if (line.find(secret) != std::string::npos) {
          std::fprintf(stderr, "secret in a log line: %s\n", line.c_str());
          std::exit(1);
        }
    }
  }
};

void CheckGen2Files(const fs::path& root) {
  CHECK(Text(root / "bin/Game.exe") == kExe);
  CHECK(Text(root / "data/level.dat") == kData);
  CHECK(Text(root / "Music/theme.ogg") == kMusic);
  CHECK(Text(root / "data/big.pak") == kBig);
}

// Sign in, read the library, install: the files, the record (its program from the info file), the registry seed.
void Gen2Installs() {
  World world("gen2");
  world.SignIn();
  Publish(world.cdn, SyntheticGame());
  const fs::path root = world.base / "games/1900000001";
  const std::atomic<bool> no_cancel{false};

  og::GameDetails details = og::FetchGameDetails(*world.account, kBase, "english", (world.base / "measure").string(),
                                                 [&] { return world.Content(); }, no_cancel,
                                                 [&](const std::string& line) { world.Log(line); });
  CHECK(details.status == og::GameDetails::Status::kOk);
  CHECK(details.generation == 2 && details.install_bytes >= kExe.size() + kData.size() + kMusic.size() + kBig.size());
  CHECK(!fs::exists(world.base / "measure"));

  const auto outcome = world.Install(root, no_cancel);
  if (outcome.error != og::InstallOutcome::Error::kNone)
    std::fprintf(stderr, "install: %s\n", og::InstallErrorName(outcome.error));
  CHECK(outcome.error == og::InstallOutcome::Error::kNone && outcome.record_saved);
  CheckGen2Files(root);
  CHECK(!og::IsPartialInstall(root.string()));
  const auto record = og::ReadInstallRecord(root.string());
  CHECK(record && record->product_id == kBase && record->generation == 2 && record->language == "en-US");
  CHECK(record->launch_exe == "SyntheticLauncher.exe");
  {
    // the record keeps GOG's primary task (the launcher); Play starts the game it launches
    auto older = *record;
    CHECK(og::WithInfoLaunch(root.string(), older).launch_exe == "syntheticHR.exe");
    older.product_id = 0;
    CHECK(og::WithInfoLaunch(root.string(), older).launch_exe == "SyntheticLauncher.exe");
  }
  CHECK(record->registry_values == kSeedValues);
  const std::string seed = Text(root / "registry.seed");
  // Galaxy's key, which a game's launcher reads (DiabloLauncher.exe: "PATH"), before the script's values
  CHECK(seed.find("\"path\"=string:\"D:\\\\GOG Games\\\\1900000001\"") != std::string::npos);
  CHECK(seed.find("\"exe\"=string:\"D:\\\\GOG Games\\\\1900000001\\\\SyntheticLauncher.exe\"") != std::string::npos);
  CHECK(seed.find("\"gameID\"=string:\"1900000001\"") != std::string::npos);
  CHECK(seed.find("\"path\"=string:") < seed.find("\"PATH\"=string:"));  // the script's own value wins
  // the short roots: HKLM to both views, HKCU
  CHECK(seed.find("[HKLM32\\Software\\Blizzard Entertainment\\Archives]\n\"DiabloCD\"=string:\"D:\\\\GOG Games\\\\1900000001\\\\\"") !=
        std::string::npos);
  CHECK(seed.find("[HKLM\\Software\\Blizzard Entertainment\\Archives]") != std::string::npos);
  CHECK(seed.find("[HKLM32\\Software\\GOG.com\\Games\\1900000001]") != std::string::npos);
  CHECK(seed.find("[HKLM\\Software\\GOG.com\\Games\\1900000001]") != std::string::npos);
  CHECK(seed.find("\"PATH\"=string:\"D:\\\\GOG Games\\\\1900000001\"") != std::string::npos ||
        seed.find("\"PATH\"=string:\"D:\\GOG Games\\1900000001\"") != std::string::npos);
  CHECK(seed.find("[HKCU\\Software\\Synthetic]") != std::string::npos && seed.find("\"Volume\"=dword:16") != std::string::npos);
  world.NoSecretsLogged();

  // A game an older OrbisDesk installed (its seed without Galaxy's key or the short-root values, the count 0): Play's
  // refresh writes the seed this one would, once.
  {
    auto old = *record;
    old.registry_values = 0;
    CHECK(og::WriteInstallRecord(root.string(), old));
    { std::ofstream(root / "registry.seed", std::ios::binary | std::ios::trunc) << "; older\n"; }
    CHECK(og::RefreshRegistrySeed(root.string(), "D:\\GOG Games\\1900000001\\", &old));
    CHECK(old.registry_values == kSeedValues && Text(root / "registry.seed") == seed);
    const auto saved = og::ReadInstallRecord(root.string());
    CHECK(saved && saved->registry_values == kSeedValues);
    CHECK(!og::RefreshRegistrySeed(root.string(), "D:\\GOG Games\\1900000001", &old));  // nothing to change now
    CHECK(!og::RefreshRegistrySeed(root.string(), "", &old));
  }

  // a sign-out forgets the saved sign-in; a new account starts signed out
  world.account->SignOut();
  WaitFor([&] { return world.account->View().state == og::AccountState::kSignedOut; }, "signed out");
  world.account.reset();
  world.StartAccount();
  WaitFor([&] { return world.account->View().state == og::AccountState::kSignedOut; }, "still signed out");
}

// Stopped partway: a partial install (no record), then a resume finishes it and fetches less than everything again.
void Gen2Resumes() {
  World world("resume");
  world.SignIn();
  Publish(world.cdn, SyntheticGame());
  const fs::path root = world.base / "games/1900000001";
  world.stop_after = 8;
  const auto stopped = world.Install(root, world.cancel);
  CHECK(stopped.error == og::InstallOutcome::Error::kCanceled);
  CHECK(og::IsPartialInstall(root.string()) && !og::ReadInstallRecord(root.string()));
  const int first = world.chunks.load();
  world.stop_after = -1;
  world.cancel = false;
  world.chunks = 0;
  const auto resumed = world.Install(root, world.cancel);
  CHECK(resumed.error == og::InstallOutcome::Error::kNone);
  CheckGen2Files(root);
  CHECK(world.chunks.load() > 0 && first > 0);
  int total = 0;
  for (const auto& depot : SyntheticGame().depots)
    for (const auto& file : depot.files) total += file.pieces.empty() ? (file.bytes.empty() ? 0 : 1) : static_cast<int>(file.pieces.size());
  CHECK(world.chunks.load() < total);  // the chunks kept from the stopped install aren't fetched again
  world.NoSecretsLogged();
}

// A gen 1 build: byte ranges of main.bin, its info file from the language depot.
void Gen1Installs() {
  World world("gen1");
  world.SignIn();
  GameV1 game;
  GameDepotV1 main;
  main.files.push_back({"bin\\Game.exe", kExe});
  main.files.push_back({"data\\level.dat", kData});
  main.files.push_back({"data\\big.pak", kBig});
  game.depots.push_back(main);
  GameDepotV1 english;
  english.languages = {"English"};
  english.files.push_back({"goggame-1900000001.info", ReadFile(g_fixtures + "/goggame-1900000001.info")});
  game.depots.push_back(english);
  PublishV1(world.cdn, game);
  const fs::path root = world.base / "games/1900000001";
  const std::atomic<bool> no_cancel{false};
  const auto outcome = world.Install(root, no_cancel);
  if (outcome.error != og::InstallOutcome::Error::kNone)
    std::fprintf(stderr, "gen 1 install: %s\n", og::InstallErrorName(outcome.error));
  CHECK(outcome.error == og::InstallOutcome::Error::kNone);
  CHECK(Text(root / "bin/Game.exe") == kExe && Text(root / "data/level.dat") == kData && Text(root / "data/big.pak") == kBig);
  const auto record = og::ReadInstallRecord(root.string());
  CHECK(record && record->generation == 1 && record->launch_exe == "SyntheticLauncher.exe");
  world.NoSecretsLogged();
}

// ---- Updates ----

const std::string kDataB = RandomBytes(4 * 64 * 1024 + 77, 31);
const std::string kNewFile = RandomBytes(6 * 64 * 1024 + 5, 32);
const std::string kDlcFile = RandomBytes(70 * 1024, 33);
const std::string kDataC = RandomBytes(2 * 64 * 1024 + 3, 34);
constexpr char kBuildB[] = "1000000000000000202";
constexpr char kBuildC[] = "1000000000000000303";

// A's info file with another program: the record takes B's.
std::string InfoB() {
  std::string info = ReadFile(g_fixtures + "/goggame-1900000001.info");
  const auto at = info.find("SyntheticLauncher.exe");
  CHECK(at != std::string::npos);
  return info.replace(at, std::string("SyntheticLauncher.exe").size(), "bin/SyntheticLauncherB.exe");
}

// B against A: bin/Game.exe and data/big.pak the same, data/level.dat changed, Music/theme.ogg dropped, data/new.dat
// added, a new info file; and the DLC (owned since A was installed) brings dlc/extra.dat.
Game SyntheticGameB() {
  Game game = SyntheticGame();
  game.build_id = kBuildB;
  auto& files = game.depots[0].files;
  files[1].bytes = kDataB;
  files[1].pieces = {64 * 1024, 64 * 1024, 64 * 1024, 64 * 1024, 77};
  files.erase(files.begin() + 2);  // Music/theme.ogg
  files.push_back({"DepotFile", "data\\new.dat", kNewFile, {64 * 1024, 64 * 1024, 64 * 1024, 64 * 1024, 64 * 1024, 64 * 1024, 5}});
  game.depots[1].files[0].bytes = InfoB();
  GameDepot dlc;
  dlc.product = kDlc;
  dlc.files.push_back({"DepotFile", "dlc\\extra.dat", kDlcFile});
  game.depots.push_back(dlc);
  return game;
}

// C against B: only data/level.dat changes again.
Game SyntheticGameC() {
  Game game = SyntheticGameB();
  game.build_id = kBuildC;
  game.depots[0].files[1].bytes = kDataC;
  game.depots[0].files[1].pieces = {64 * 1024, 64 * 1024, 3};
  return game;
}

// The chunks of `paths` in `published`, by compressed MD5.
std::set<std::string> ChunksOf(const Published& published, const std::vector<std::string>& paths) {
  std::set<std::string> out;
  for (const auto& path : paths)
    for (const auto& chunk : published.chunks.at(path)) out.insert(chunk.compressed_md5);
  return out;
}

void CheckA(const fs::path& root) {
  CheckGen2Files(root);
  CHECK(!fs::exists(root / "data/new.dat") && !fs::exists(root / "dlc"));
  const auto record = og::ReadInstallRecord(root.string());
  CHECK(record && record->build_id == "1000000000000000101" && record->launch_exe == "SyntheticLauncher.exe");
  CHECK((record->products == std::vector<std::uint64_t>{kBase}));
}

void CheckB(const fs::path& root) {
  CHECK(Text(root / "bin/Game.exe") == kExe && Text(root / "data/big.pak") == kBig);
  CHECK(Text(root / "data/level.dat") == kDataB && Text(root / "data/new.dat") == kNewFile);
  CHECK(Text(root / "dlc/extra.dat") == kDlcFile && Text(root / "goggame-1900000001.info") == InfoB());
  CHECK(!fs::exists(root / "Music"));  // the dropped file, and the folder it left empty
  CHECK(!fs::exists(root / ".playden-update"));
  CHECK(og::PendingUpdate(root.string()) == og::UpdateStep::kNone);
  const auto listed = Text(root / ".playden-files");
  CHECK(listed.find("f\tdata/new.dat\n") != std::string::npos && listed.find("Music") == std::string::npos);
  const auto header = playden::gog::ReadPlanHeader((root / playden::gog::kPlanPath).string());
  CHECK(header && header->build_id == kBuildB);
  const auto record = og::ReadInstallRecord(root.string());
  CHECK(record && record->build_id == kBuildB && record->generation == 2 && record->language == "en-US");
  CHECK((record->products == std::vector<std::uint64_t>{kBase, kDlc}));
  CHECK(record->launch_exe == "bin/SyntheticLauncherB.exe" && record->title == "Synthetic Game");
  CHECK(record->install_bytes == kExe.size() + kDataB.size() + kBig.size() + kNewFile.size() + kDlcFile.size() +
                                     InfoB().size() + kScript.size());
  CHECK(record->installed_at == 1900000100);
  // The script ran again on the new files: the seed still holds its values.
  CHECK(record->registry_values == kSeedValues &&
        Text(root / "registry.seed").find("\"Volume\"=dword:16") != std::string::npos);
  // Galaxy's key follows the new build's program
  CHECK(Text(root / "registry.seed").find("\"exeFile\"=string:\"SyntheticLauncherB.exe\"") != std::string::npos);
}

// An installed game, then a second build with a DLC bought since: the page sees the update, a stopped staging goes on
// from what it had, the staged update waits while the game runs (nothing changes), then goes in place with no network.
// A third build's staging is discarded, then staged again and finished after its files were half put in place.
void Gen2Updates() {
  World world("update");
  world.SignIn();
  Publish(world.cdn, SyntheticGame());
  const fs::path root = world.base / "games/1900000001";
  const std::atomic<bool> no_cancel{false};
  CHECK(world.Install(root, no_cancel).error == og::InstallOutcome::Error::kNone);
  CheckA(root);
  {
    const auto details = world.Details();
    CHECK(details.status == og::GameDetails::Status::kOk);
    CHECK(!og::UpdateAvailable(*og::ReadInstallRecord(root.string()), details.build_id, details.generation,
                               details.product_ids));
  }
  CHECK(og::PendingUpdate(root.string()) == og::UpdateStep::kNone);

  // B is published and the DLC is owned now: the page offers the update.
  const auto published = Publish(world.cdn, SyntheticGameB());
  world.cdn.SetOwned("{\"owned\":[1900000001,1900000002]}");
  {
    const auto details = world.Details();
    CHECK(details.status == og::GameDetails::Status::kOk && details.build_id == kBuildB);
    CHECK((details.product_ids == std::vector<std::uint64_t>{kBase, kDlc}));
    CHECK(og::UpdateAvailable(*og::ReadInstallRecord(root.string()), details.build_id, details.generation,
                              details.product_ids));
  }
  // The same build with a DLC bought since is an update too; the same build and DLC isn't.
  {
    auto record = *og::ReadInstallRecord(root.string());
    CHECK(og::UpdateAvailable(record, record.build_id, record.generation, {kBase, kDlc}));
    CHECK(!og::UpdateAvailable(record, record.build_id, record.generation, {kBase}));
  }
  const auto changed = ChunksOf(published, {"data\\level.dat", "data\\new.dat", "dlc\\extra.dat",
                                            "goggame-1900000001.info"});
  world.cdn.ClearRequests();

  // Stopped while staging: the game stays as A, the update waits to go on.
  world.chunks = 0;
  world.stop_after = 6;
  const auto stopped = world.Update(root, world.cancel);
  CHECK(stopped.error == og::InstallOutcome::Error::kCanceled && !stopped.waiting_for_game);
  CHECK(og::PendingUpdate(root.string()) == og::UpdateStep::kStaging);
  CheckA(root);
  CHECK(fs::exists(root / "Music/theme.ogg"));

  // Going on while the game runs: everything staged, nothing put in place, fewer chunks than all the changed ones.
  world.stop_after = -1;
  world.cancel = false;
  world.chunks = 0;
  const auto waiting = world.Update(root, world.cancel, /*game_running=*/true);
  CHECK(waiting.error == og::InstallOutcome::Error::kCanceled && waiting.waiting_for_game);
  CHECK(waiting.removed_files == 1);  // Music/theme.ogg
  CHECK(world.chunks.load() > 0 && world.chunks.load() < static_cast<int>(changed.size()));
  CHECK(og::PendingUpdate(root.string()) == og::UpdateStep::kReady);
  CheckA(root);
  // Only the changed files' chunks were fetched (one the stop caught in flight is fetched again).
  std::map<std::string, int> fetched;
  for (const auto& request : world.cdn.requests())
    if (request.kind == Kind::kChunk) {
      if (!changed.count(request.hash)) {
        std::fprintf(stderr, "update fetched an unchanged chunk\n");
        std::exit(1);
      }
      ++fetched[request.hash];
    }
  CHECK(fetched.size() == changed.size());

  // The game closed: put in place with no network and no session needed.
  world.offline = true;
  const auto applied = world.Update(root, no_cancel);
  world.offline = false;
  if (applied.error != og::InstallOutcome::Error::kNone)
    std::fprintf(stderr, "update: %s\n", og::InstallErrorName(applied.error));
  CHECK(applied.error == og::InstallOutcome::Error::kNone && !applied.waiting_for_game);
  CHECK(applied.replaced == 4 && applied.deleted == 1 && applied.record.build_id == kBuildB);
  CheckB(root);
  CHECK(world.Logged("PWGOG update step=stage result=ready"));
  CHECK(world.Logged("PWGOG update step=apply result=ok replaced=4 deleted=1"));
  {
    const auto details = world.Details();
    CHECK(!og::UpdateAvailable(*og::ReadInstallRecord(root.string()), details.build_id, details.generation,
                               details.product_ids));
  }

  // C: a staging stopped at once, then discarded: the game stays as B.
  Publish(world.cdn, SyntheticGameC());
  world.stop_after = 0;
  world.chunks = 0;
  CHECK(world.Update(root, world.cancel).error == og::InstallOutcome::Error::kCanceled);
  CHECK(og::PendingUpdate(root.string()) == og::UpdateStep::kStaging);
  std::string failure;
  CHECK(og::DiscardUpdate(root.string(), &failure) && failure.empty());
  CHECK(og::PendingUpdate(root.string()) == og::UpdateStep::kNone && !fs::exists(root / ".playden-update"));
  CheckB(root);

  // C staged in full while the game runs, then stopped as its files go in place: no discard then, and Play would be
  // refused (PendingUpdate kApplying); the next run finishes it, offline too.
  world.stop_after = -1;
  world.cancel = false;
  const auto ready = world.Update(root, world.cancel, /*game_running=*/true);
  CHECK(ready.waiting_for_game && og::PendingUpdate(root.string()) == og::UpdateStep::kReady);
  {
    auto state = playden::installs::ReadUpdateState(root.string());
    CHECK(state && state->phase == playden::installs::UpdatePhase::kStaging);
    state->phase = playden::installs::UpdatePhase::kReplacing;
    std::FILE* file = std::fopen((root / ".playden-update/update.json").string().c_str(), "wb");
    CHECK(file);
    const auto text = playden::installs::FormatUpdateState(*state);
    CHECK(std::fwrite(text.data(), 1, text.size(), file) == text.size());
    std::fclose(file);
  }
  CHECK(og::PendingUpdate(root.string()) == og::UpdateStep::kApplying);
  CHECK(!og::DiscardUpdate(root.string(), &failure) && !failure.empty());
  // still running: it waits, nothing changes
  const auto held = world.Update(root, no_cancel, /*game_running=*/true);
  CHECK(held.waiting_for_game && Text(root / "data/level.dat") == kDataB);
  world.offline = true;
  const auto finished = world.Update(root, no_cancel);
  world.offline = false;
  CHECK(finished.error == og::InstallOutcome::Error::kNone && finished.replaced == 1 && finished.deleted == 0);
  CHECK(Text(root / "data/level.dat") == kDataC && Text(root / "data/new.dat") == kNewFile);
  const auto record = og::ReadInstallRecord(root.string());
  CHECK(record && record->build_id == kBuildC && !fs::exists(root / ".playden-update"));
  world.NoSecretsLogged();
}

// A gen 1 build updated to another gen 1 build: byte ranges of the changed file only, the dropped file deleted.
void Gen1Updates() {
  World world("gen1update");
  world.SignIn();
  const auto build = [](const std::string& id, std::uint64_t timestamp, bool b) {
    GameV1 game;
    game.build_id = id;
    game.timestamp = timestamp;
    GameDepotV1 main;
    main.files.push_back({"bin\\Game.exe", kExe});
    main.files.push_back({"data\\level.dat", b ? kDataB : kData});
    if (!b) main.files.push_back({"data\\big.pak", kBig});
    game.depots.push_back(main);
    GameDepotV1 english;
    english.languages = {"English"};
    english.files.push_back({"goggame-1900000001.info", ReadFile(g_fixtures + "/goggame-1900000001.info")});
    game.depots.push_back(english);
    return game;
  };
  PublishV1(world.cdn, build("15751", kTimestampV1, false));
  const fs::path root = world.base / "games/1900000001";
  const std::atomic<bool> no_cancel{false};
  CHECK(world.Install(root, no_cancel).error == og::InstallOutcome::Error::kNone);
  PublishV1(world.cdn, build("15752", kTimestampV1 + 1, true));
  world.cdn.ClearRequests();
  const auto updated = world.Update(root, no_cancel);
  if (updated.error != og::InstallOutcome::Error::kNone)
    std::fprintf(stderr, "gen 1 update: %s\n", og::InstallErrorName(updated.error));
  CHECK(updated.error == og::InstallOutcome::Error::kNone && updated.replaced == 1 && updated.deleted == 1);
  CHECK(Text(root / "bin/Game.exe") == kExe && Text(root / "data/level.dat") == kDataB);
  CHECK(!fs::exists(root / "data/big.pak") && !fs::exists(root / ".playden-update"));
  // only level.dat's bytes came down: far less than the game
  CHECK(world.cdn.Sent(Kind::kRange) < kExe.size() + kDataB.size());
  const auto record = og::ReadInstallRecord(root.string());
  CHECK(record && record->generation == 1 && record->build_id == "15752");
  CHECK(record->launch_exe == "SyntheticLauncher.exe");
  world.NoSecretsLogged();
}

// A build naming redistributables: each is downloaded from the dependency store under .playden-gog/redist/, the
// record lists them (an ID the store doesn't have as skipped), and the first Play's plan runs only the ones the Wine
// prefix lacks, once per prefix.
void RedistInstalls() {
  World world("redist");
  world.SignIn();
  auto game = SyntheticGame();
  game.dependencies = {"MSVC2008", "DirectX", "PHYSXLEGACY", "openAL", "NotInTheStore", "MSVC2008"};
  world.cdn.SetOpenLink(ReadFile(g_fixtures + "/dependencies-open-link.json"));
  PublishDependencyStore(world.cdn, DependencyStore());
  Publish(world.cdn, game);
  const fs::path root = world.base / "games/1900000001";
  const std::atomic<bool> no_cancel{false};
  const auto outcome = world.Install(root, no_cancel);
  if (outcome.error != og::InstallOutcome::Error::kNone)
    std::fprintf(stderr, "redist install: %s\n", og::InstallErrorName(outcome.error));
  CHECK(outcome.error == og::InstallOutcome::Error::kNone && outcome.record_saved);
  CheckGen2Files(root);
  CHECK(Text(root / ".playden-gog/redist/MSVC2008/vcredist_x86.exe") == kVc2008);
  CHECK(Text(root / ".playden-gog/redist/DirectX/DXSETUP.exe") == kDxSetup);
  CHECK(Text(root / ".playden-gog/redist/DirectX/Jun2010_d3dx9_43_x86.cab") == kDxCab);
  CHECK(Text(root / ".playden-gog/redist/PHYSXLEGACY/PhysX-9.13.0604-SystemSoftware-Legacy.msi") == kPhysxMsi);
  CHECK(Text(root / ".playden-gog/redist/openAL/oalinst.exe") == kOalinst);

  const auto record = og::ReadInstallRecord(root.string());
  CHECK(record && record->redist.size() == 5);
  const auto find = [&](const std::string& id) {
    for (const auto& redist : record->redist)
      if (redist.id == id) return redist;
    std::fprintf(stderr, "no redist %s in the record\n", id.c_str());
    std::exit(1);
  };
  CHECK(find("MSVC2008").program == ".playden-gog/redist/MSVC2008/vcredist_x86.exe" &&
        find("MSVC2008").arguments == "/q" && find("MSVC2008").skip.empty());
  CHECK(find("DirectX").program == ".playden-gog/redist/DirectX/DXSETUP.exe" && find("DirectX").arguments == "/silent");
  CHECK(find("NotInTheStore").skip == "missing" && find("NotInTheStore").program.empty());

  // the first Play: MSVC2008, PhysX and OpenAL run; DirectX is Wine's; the missing one can't
  const auto steps = og::PlanRedists(*record);
  CHECK(steps.size() == 5);
  std::size_t run = 0;
  for (const auto& step : steps) {
    run += step.run;
    if (step.id == "DirectX") CHECK(!step.run && step.reason == "builtin");
    if (step.id == "NotInTheStore") CHECK(!step.run && step.reason == "missing");
  }
  CHECK(run == 3);
  const std::string prefix = "0123456789abcdef";
  auto pending = og::PendingRedists(steps, og::ReadRedistDone(root.string()), prefix);
  CHECK(pending.size() == 3);
  CHECK(og::RedistSummary(steps, og::ReadRedistDone(root.string()), prefix) ==
        "3 at the next start  \xc2\xb7  1 not needed  \xc2\xb7  1 not run");
  const std::string plan = og::RedistPlanText(pending, "D:\\GOG Games\\1900000001\\");
  CHECK(og::WriteRedistPlan(root.string(), plan));
  const std::string dir = "D:\\GOG Games\\1900000001\\.playden-gog\\redist\\";
  CHECK(Text(root / og::kRedistPlanName) ==
        "odgog-redist-plan 1\n"
        "run\tMSVC2008\t" + dir + "MSVC2008\\vcredist_x86.exe\t\"" + dir + "MSVC2008\\vcredist_x86.exe\" /q\t" + dir +
        "MSVC2008\n"
        "run\tPHYSXLEGACY\tC:\\windows\\system32\\msiexec.exe\tmsiexec.exe /i \"" + dir +
        "PHYSXLEGACY\\PhysX-9.13.0604-SystemSoftware-Legacy.msi\" /passive /norestart\t" + dir + "PHYSXLEGACY\n"
        "run\topenAL\t" + dir + "openAL\\oalinst.exe\t\"" + dir + "openAL\\oalinst.exe\" /S\t" + dir + "openAL\n");

  // steam-open's results (orbis_steam_open.c run_gog_redists): OpenAL failed, PhysX found msiexec busy
  {
    FILE* file = std::fopen((root / og::kRedistDoneName).c_str(), "wb");
    CHECK(file);
    const std::string done = "odgog-redist-done 1\nprefix=" + prefix +
                             "\nMSVC2008\tinstalled\t0\nPHYSXLEGACY\tbusy\t1618\nopenAL\tfailed\t1603\n";
    CHECK(std::fwrite(done.data(), 1, done.size(), file) == done.size());
    std::fclose(file);
  }
  const auto done = og::ReadRedistDone(root.string());
  CHECK(done && done->prefix_id == prefix && done->results.size() == 3);
  pending = og::PendingRedists(steps, done, prefix);
  CHECK(pending.size() == 1 && pending[0].id == "PHYSXLEGACY");  // busy is tried again; a failure is not
  CHECK(og::RedistSummary(steps, done, prefix) ==
        "1 installed  \xc2\xb7  1 failed  \xc2\xb7  1 at the next start  \xc2\xb7  1 not needed  \xc2\xb7  1 not run");
  // in another prefix (OrbisDesk's data deleted), everything runs again; with none yet, too
  CHECK(og::PendingRedists(steps, done, "fedcba9876543210").size() == 3);
  CHECK(og::PendingRedists(steps, done, "").size() == 3);
  world.NoSecretsLogged();
}

// What OrbisDesk does with each package GOG's dependency store lists, and the files Play and steam-open share.
void RedistChoices() {
  const auto runs = [](const char* id, const char* arguments, const char* expected) {
    const auto choice = og::ChooseRedist(id, arguments);
    if (!choice.run || choice.arguments != expected) {
      std::fprintf(stderr, "%s should run with %s\n", id, expected);
      std::exit(1);
    }
  };
  const auto skips = [](const char* id, const char* reason) {
    const auto choice = og::ChooseRedist(id, "/q");
    if (choice.run || choice.reason != reason) {
      std::fprintf(stderr, "%s should be skipped as %s\n", id, reason);
      std::exit(1);
    }
  };
  runs("MSVC2005", "/q:a /c:\"VCREDI~3.EXE /q:a /c:\"\"msiexec /i vcredist.msi /qb\"\" \"", "/q");
  runs("MSVC2005_x64", "/q:a /c:\"VCREDI~2.EXE /q:a /c:\"\"msiexec /i vcredist.msi /qb\"\" \"", "/q");
  runs("MSVC2008", "/q", "/q");
  runs("MSVC2008_x64", "/q", "/q");
  for (const char* id : {"MSVC2010", "MSVC2012_x64", "MSVC2013", "MSVC2015", "MSVC2017_x64", "MSVC2019", "MSVC2022",
                         "MSVC2022_x64", "MSVC2026", "DirectX", "UE4REDIST"})
    skips(id, "builtin");
  for (const char* id : {"dotNet35", "dotNet35C", "dotNet4", "dotNet4C", "dotNet45", "dotNet46", "dotNet47", "dotNet472",
                         "XNA", "XNA_40"})
    skips(id, "mono");
  runs("dotNetCore318", "/q /norestart", "/q /norestart");
  runs("dotNetCore318_x64", "/q /norestart", "/q /norestart");
  runs("dotNetDesktopRuntime60_x64", "/quiet /norestart", "/quiet /norestart");
  runs("dotNetDesktopRuntime90", "/quiet /norestart", "/quiet /norestart");
  runs("PHYSX", "-s", "-s");
  runs("PHYSX_9100222", "/quiet", "/quiet");
  runs("PHYSXLEGACY", "/passive /norestart", "/passive /norestart");
  runs("openAL", "/S", "/S");
  skips("ISI", "native");
  for (const char* id : {"QuickTime", "AdobeAir", "Foxit", "SuspendLauncher", "MSVC", "MSVC20x5", "Something"})
    skips(id, "unknown");

  // the record keeps the list's skips beside its packages
  og::InstallRecord record;
  record.product_id = 1;
  record.redist.push_back({"MSVC2005", ".playden-gog/redist/MSVC2005/vcredist_x86.exe", "/q:a", ""});
  record.redist.push_back({"OddArgs", "", "", "refused"});
  record.redist.push_back({"DirectX", ".playden-gog/redist/DirectX/DXSETUP.exe", "/silent", ""});
  const auto back = og::DecodeInstallRecord(og::EncodeInstallRecord(record));
  CHECK(back && back->redist.size() == 3 && back->redist[1].id == "OddArgs" && back->redist[1].skip == "refused" &&
        back->redist[0].skip.empty() && back->redist[2].arguments == "/silent");
  const auto steps = og::PlanRedists(*back);
  CHECK(steps.size() == 3 && steps[0].run && steps[0].arguments == "/q" && !steps[1].run &&
        steps[1].reason == "refused" && !steps[2].run && steps[2].reason == "builtin");
  CHECK(og::RedistSummary({}, std::nullopt, "") == "");

  // a step a tab or a line break would split is left out of the plan; no Windows root, no plan lines
  og::RedistStep odd;
  odd.id = "PHYSX";
  odd.program = ".playden-gog/redist/PHYSX/setup.exe";
  odd.arguments = "-s\tmore";
  odd.run = true;
  CHECK(og::RedistPlanText({odd}, "D:\\GOG Games\\1") == std::string(og::kRedistPlanHeader) + "\n");
  odd.arguments = "-s";
  CHECK(og::RedistPlanText({odd}, "") == std::string(og::kRedistPlanHeader) + "\n");

  // the done file: a later line wins, a torn last line and bad lines are left out, another header is nothing
  const auto done = og::DecodeRedistDone("odgog-redist-done 1\nprefix=00000000000000aa\nA\tfailed\t1603\nA\tinstalled\t0\n"
                                         "B\tinstalled\tx\n\tinstalled\t0\nC\tinstalled\t0");
  CHECK(done && done->prefix_id == "00000000000000aa" && done->results.size() == 1 &&
        done->results.at("A").result == "installed");
  CHECK(!og::DecodeRedistDone("odgog-redist-done 2\n") && !og::DecodeRedistDone(""));
  CHECK(og::RedistResultFinal({"timeout", 1460}) && !og::RedistResultFinal({"busy", 1618}) &&
        og::RedistResultOk({"already", 1638}) && !og::RedistResultOk({"not-started", 2}));
}

// The library file and install record read back what was written; garbage reads as nothing.
void RecordsRoundTrip() {
  og::LibraryGame game;
  game.product_id = 1207658924;
  game.title = "A\tTitle";  // a tab can't break the line
  game.cover_url = "https://images.gog.com/" + Hash(1207658924, 'a') + ".jpg?namespace=gamesdb";
  game.fetched_at = 5;
  std::vector<og::LibraryGame> decoded;
  CHECK(og::DecodeLibrary(og::EncodeLibrary({game}), &decoded));
  CHECK(decoded.size() == 1 && decoded[0].product_id == game.product_id && decoded[0].cover_url == game.cover_url);
  CHECK(!og::DecodeLibrary("garbage\n1\t2\n", &decoded));
  og::InstallRecord record;
  record.product_id = 1207658924;
  record.title = "T";
  record.build_id = "1";
  record.launch_exe = "a b\\c.exe";
  record.redist.push_back({"MSVC2017", "__redist\\vc\\setup.exe", "/q"});
  const auto back = og::DecodeInstallRecord(og::EncodeInstallRecord(record));
  CHECK(back && back->launch_exe == record.launch_exe && back->redist.size() == 1 && back->redist[0].arguments == "/q");
  CHECK(!og::DecodeInstallRecord("odgog-install 2\n"));
}

// An imported game's installers (native/steam/steam_nonsteam_redist.h): classified by name, product and folders, found
// in the game's folder above its bin/Win64 run, one per ID, and run by GOG's rules unless Microsoft's Visual C++ is chosen.
void NonSteamRedists() {
  using orbisdesk::ClassifyRedist;
  using orbisdesk::ExeInfo;
  const ExeInfo none;
  auto id = [&](const std::string& path, const ExeInfo& info) {
    const auto guess = ClassifyRedist(path, info);
    return guess ? guess->id + " " + guess->arguments : std::string("-");
  };
  CHECK(id("_CommonRedist/vcredist/2008/vcredist_x86.exe", none) == "MSVC2008 /q");
  CHECK(id("_CommonRedist/vcredist/2008/vcredist_x64.exe", none) == "MSVC2008_x64 /q");
  CHECK(id("Redist/vcredist_2005_x86.exe", none) == "MSVC2005 /q");
  CHECK(id("_CommonRedist/vcredist/2019/VC_redist.x64.exe", none) == "MSVC2015_x64 /install /quiet /norestart");
  CHECK(id("Support/vcredist_x86.exe", none) == "-");  // no year anywhere: not guessed
  ExeInfo product;
  product.product = "Microsoft Visual C++ 2010  x86 Redistributable";
  CHECK(id("Support/vcredist_x86.exe", product) == "MSVC2010 /q /norestart");
  ExeInfo versioned;
  versioned.version = "9.0.30729.6161";
  CHECK(id("redist/vcredist.exe", versioned) == "MSVC2008 /q");
  CHECK(id("redist/x64/vcredist.exe", versioned) == "MSVC2008_x64 /q");
  CHECK(id("_CommonRedist/PhysX/9.13.0604/PhysX-9.13.0604-SystemSoftware-Legacy.msi", none) == "PHYSX /qn");
  CHECK(id("Redist/PhysX_9.10.0513_SystemSoftware.exe", none) == "PHYSX ");
  CHECK(id("Redist/oalinst.exe", none) == "openAL /s");
  CHECK(id("_CommonRedist/DirectX/Jun2010/DXSETUP.exe", none) == "DirectX /silent");
  CHECK(id("Engine/Extras/Redist/en-us/UE4PrereqSetup_x64.exe", none) == "UE4REDIST /quiet /norestart");
  CHECK(id("_CommonRedist/DotNet/windowsdesktop-runtime-6.0.36-win-x64.exe", none) ==
        "dotNetDesktopRuntime_x64 /install /quiet /norestart");
  CHECK(id("_CommonRedist/DotNet/4.7.2/NDP472-KB4054530-x86-x64-AllOS-ENU.exe", none) == "dotNet /q /norestart");
  CHECK(id("_CommonRedist/XNA/4.0/xnafx40_redist.msi", none) == "XNA ");
  CHECK(id("Game.exe", none) == "-");

  // a game whose program is in Binaries/Win64: its folder is two above, and its installers are found there
  auto& roots = orbisdesk::Roots();
  const std::string base = g_scratch.string() + "/nonsteam";
  roots.drive_c = base + "/drive_c";
  roots.z = base + "/z";
  roots.usb = {base + "/usb0"};
  const std::string game = roots.usb[0] + "/Games/Demo";
  for (const char* dir : {"/Binaries/Win64", "/_CommonRedist/vcredist/2008", "/_CommonRedist/vcredist/2015",
                          "/_CommonRedist/vcredist/2022", "/_CommonRedist/DirectX/Jun2010", "/_CommonRedist/PhysX"})
    fs::create_directories(game + dir);
  for (const char* file : {"/Binaries/Win64/Demo.exe", "/_CommonRedist/vcredist/2008/vcredist_x86.exe",
                           "/_CommonRedist/vcredist/2015/vc_redist.x64.exe", "/_CommonRedist/vcredist/2022/vc_redist.x64.exe",
                           "/_CommonRedist/DirectX/Jun2010/DXSETUP.exe", "/_CommonRedist/PhysX/PhysX_SystemSoftware.msi"}) {
    FILE* f = std::fopen((game + file).c_str(), "wb");
    CHECK(f);
    std::fputs("not a pe", f);
    std::fclose(f);
  }
  const std::string program = "D:\\Games\\Demo\\Binaries\\Win64\\Demo.exe";
  std::string root;
  const auto found = orbisdesk::FindRedistInstallers(program, &root);
  CHECK(root == game && found.size() == 5);
  auto steps = orbisdesk::PlanNonSteamRedists(program, false, &root);
  std::map<std::string, og::RedistStep> by_id;
  for (const auto& step : steps) by_id[step.id] = step;
  CHECK(steps.size() == 4);  // 2015 and 2022 x64: one ID
  CHECK(by_id["MSVC2008"].run && by_id["MSVC2008"].arguments == "/q" &&
        by_id["MSVC2008"].program == "_CommonRedist/vcredist/2008/vcredist_x86.exe");
  CHECK(!by_id["MSVC2015_x64"].run && by_id["MSVC2015_x64"].reason == "builtin");
  CHECK(!by_id["DirectX"].run && by_id["DirectX"].reason == "builtin");
  CHECK(by_id["PHYSX"].run && by_id["PHYSX"].arguments == "/qn");
  CHECK(orbisdesk::HasModernMsvc(steps));
  steps = orbisdesk::PlanNonSteamRedists(program, true, &root);
  for (const auto& step : steps) by_id[step.id] = step;
  CHECK(by_id["MSVC2015_x64"].run && by_id["MSVC2015_x64"].arguments == "/install /quiet /norestart");
  CHECK(!by_id["DirectX"].run);
  // the plan steam-open runs: Windows paths in the game's folder, an MSI through msiexec
  const auto text = og::RedistPlanText(og::PendingRedists(steps, std::nullopt, "p"), "D:\\Games\\Demo");
  CHECK(text.find("run\tMSVC2008\tD:\\Games\\Demo\\_CommonRedist\\vcredist\\2008\\vcredist_x86.exe\t") != std::string::npos);
  CHECK(text.find("msiexec.exe /i \"D:\\Games\\Demo\\_CommonRedist\\PhysX\\PhysX_SystemSoftware.msi\" /qn") != std::string::npos);

  // the shared folder: what the game lacks, for a game that chose Microsoft's Visual C++
  const std::string shared = base + "/redist";
  fs::create_directories(shared);
  for (const char* file : {"/VC_redist.x64.exe", "/vc_redist.x86.exe", "/vcredist_2008_x86.exe", "/notes.txt"}) {
    FILE* f = std::fopen((shared + file).c_str(), "wb");
    CHECK(f);
    std::fputs("not a pe", f);
    std::fclose(f);
  }
  auto extra = orbisdesk::SharedMsvcRedists(shared, {});
  CHECK(extra.size() == 2 && extra[0].id == "MSVC2015_x64" && extra[0].program == "VC_redist.x64.exe" && extra[0].run &&
        extra[1].id == "MSVC2015" && extra[1].arguments == "/install /quiet /norestart");
  extra = orbisdesk::SharedMsvcRedists(shared, steps);  // the game has its own 2015 x64
  CHECK(extra.size() == 1 && extra[0].id == "MSVC2015");
  CHECK(orbisdesk::SharedMsvcRedists(base + "/missing", {}).empty());
  // a bundle's runtime packages, taken out into folders: they replace the bundle of their ID, Minimum first
  for (const char* file : {"/vcRuntimeMinimum_amd64/vc_runtimeMinimum_x64.msi", "/vcRuntimeMinimum_amd64/cab1.cab",
                           "/vcRuntimeAdditional_amd64/vc_runtimeAdditional_x64.msi", "/vcRuntimeAdditional_amd64/cab1.cab"}) {
    fs::create_directories(fs::path(shared + file).parent_path());
    FILE* f = std::fopen((shared + file).c_str(), "wb");
    CHECK(f);
    std::fputs("not an msi", f);
    std::fclose(f);
  }
  extra = orbisdesk::SharedMsvcRedists(shared, {});
  CHECK(extra.size() == 3 && extra[0].id == "MSVC2015_x64" &&
        extra[0].program == "vcRuntimeMinimum_amd64/vc_runtimeMinimum_x64.msi" &&
        extra[0].arguments == "/qn /norestart MSIFASTINSTALL=7 NOVSUI=1" && extra[1].id == "MSVC2015_x64" &&
        extra[1].program == "vcRuntimeAdditional_amd64/vc_runtimeAdditional_x64.msi" && extra[2].id == "MSVC2015" &&
        extra[2].program == "vc_redist.x86.exe");
  const auto msi_plan = og::RedistPlanText(extra, "Z:\\orbisdesk\\redist");
  CHECK(msi_plan.find("run\tMSVC2015_x64\tC:\\windows\\system32\\msiexec.exe\tmsiexec.exe /i "
                      "\"Z:\\orbisdesk\\redist\\vcRuntimeMinimum_amd64\\vc_runtimeMinimum_x64.msi\" /qn") != std::string::npos);
  CHECK(orbisdesk::SharedMsvcRedists(shared, steps).size() == 1);  // the game has its own 2015 x64

  // the page's choice, per game
  const std::string choices = base + "/microsoft-vc.txt";
  CHECK(!orbisdesk::MicrosoftVcChosen(choices, 0x80000001u));
  CHECK(orbisdesk::SetMicrosoftVc(choices, 0x80000001u, true) && orbisdesk::SetMicrosoftVc(choices, 0x80000002u, true));
  CHECK(orbisdesk::MicrosoftVcChosen(choices, 0x80000001u) && orbisdesk::MicrosoftVcChosen(choices, 0x80000002u));
  CHECK(orbisdesk::SetMicrosoftVc(choices, 0x80000001u, false));
  CHECK(!orbisdesk::MicrosoftVcChosen(choices, 0x80000001u) && orbisdesk::MicrosoftVcChosen(choices, 0x80000002u));

  // a Visual C++ "done" stands only while Microsoft's runtime DLL is in the prefix
  const std::string windows = base + "/windows";
  fs::create_directories(windows + "/system32");
  fs::create_directories(windows + "/syswow64");
  const auto put = [](const std::string& path, const char* text) {
    FILE* f = std::fopen(path.c_str(), "wb");
    CHECK(f);
    std::fputs(text, f);
    std::fclose(f);
  };
  const char* ms = "MZ....This program cannot be run in DOS mode";
  put(windows + "/system32/vcruntime140.dll", "MZ....Wine builtin DLL....");  // Wine's x64
  for (const char* dll : {"vcruntime140.dll", "msvcp140.dll"}) put((windows + "/syswow64/" + dll).c_str(), ms);  // Microsoft's x86
  std::optional<og::RedistDone> done = og::RedistDone{};
  done->results["MSVC2015_x64"] = {"ok", 0};
  done->results["MSVC2015"] = {"ok", 0};
  done->results["MSVC2013_x64"] = {"ok", 0};  // msvcr120.dll missing
  done->results["PHYSX"] = {"ok", 0};
  CHECK(orbisdesk::ForgetUninstalledMsvc(&done, windows) == 2);
  CHECK(done->results.size() == 2 && done->results.count("MSVC2015") && done->results.count("PHYSX"));
  // Microsoft's vcruntime140.dll beside Wine's msvcp140.dll and vcruntime140_1.dll: still not done
  put(windows + "/system32/vcruntime140.dll", ms);
  put(windows + "/system32/msvcp140.dll", "MZ....Wine builtin DLL....");
  put(windows + "/system32/vcruntime140_1.dll", "MZ....Wine placeholder DLL....");
  put(windows + "/system32/vcomp140.dll", "MZ....Wine builtin DLL....");
  done->results["MSVC2015_x64"] = {"ok", 0};
  CHECK(orbisdesk::ForgetUninstalledMsvc(&done, windows) == 1 && done->results.size() == 2);

  // before the x64 package runs, Wine's copies go and Microsoft's stay; the x86 folder is left alone
  put(windows + "/syswow64/vcomp140.dll", "MZ....Wine builtin DLL....");
  std::vector<og::RedistStep> pending(1);
  pending[0].id = "MSVC2015_x64";
  CHECK(orbisdesk::RemoveWineMsvcCopies(pending, windows) == 3);
  CHECK(fs::exists(windows + "/system32/vcruntime140.dll") && !fs::exists(windows + "/system32/msvcp140.dll") &&
        !fs::exists(windows + "/system32/vcruntime140_1.dll") && !fs::exists(windows + "/system32/vcomp140.dll") &&
        fs::exists(windows + "/syswow64/vcomp140.dll"));
  pending[0].id = "PHYSX";
  CHECK(orbisdesk::RemoveWineMsvcCopies(pending, windows) == 0);
  put(windows + "/system32/msvcp140.dll", ms);
  put(windows + "/system32/vcruntime140_1.dll", ms);
  done->results["MSVC2015_x64"] = {"ok", 0};
  CHECK(orbisdesk::ForgetUninstalledMsvc(&done, windows) == 0 && done->results.size() == 3);
  std::optional<og::RedistDone> no_done;
  CHECK(orbisdesk::ForgetUninstalledMsvc(&no_done, windows) == 0);

  // Microsoft's msvcp140.dll: its version resource, then the game's registry.seed section
  const auto pe = [](const std::string& path, unsigned major, unsigned minor, unsigned build, unsigned rbuild) {
    std::string data = "MZ....This program cannot be run in DOS mode";
    data.resize(256, '\0');
    const std::uint32_t words[4] = {0xFEEF04BDu, 0x00010000u, major << 16 | minor, build << 16 | rbuild};
    for (const auto word : words)
      for (int i = 0; i < 4; ++i) data.push_back(static_cast<char>(word >> (8 * i) & 0xff));
    data.resize(512, '\0');
    FILE* f = std::fopen(path.c_str(), "wb");
    CHECK(f);
    std::fwrite(data.data(), 1, data.size(), f);
    std::fclose(f);
  };
  pe(windows + "/system32/msvcp140.dll", 14, 44, 35211, 0);
  const auto version = orbisdesk::PeFileVersion(windows + "/system32/msvcp140.dll");
  CHECK(version && (*version)[0] == 14 && (*version)[1] == 44 && (*version)[2] == 35211 && (*version)[3] == 0);
  CHECK(!orbisdesk::PeFileVersion(windows + "/syswow64/vcruntime140.dll"));

  const std::string reg = "WINE REGISTRY Version 2\n\n[Software\\\\Microsoft\\\\VisualStudio\\\\14.0\\\\VC\\\\Runtimes\\\\x64] 1797197047\n"
                          "#time=1dd8b48499db466\n\"Bld\"=dword:00008681\n\"Installed\"=dword:00000001\n"
                          "\"Major\"=dword:0000000e\n\"Minor\"=dword:0000002a\n\"Rbld\"=dword:00000000\n"
                          "\"Version\"=\"14.42.34433.0\"\n\n[Software\\\\Other] 1\n\"Bld\"=dword:1\n";
  const auto live = orbisdesk::RegistryMsvcVersion(reg, true);
  CHECK(live && (*live)[0] == 14 && (*live)[1] == 42 && (*live)[2] == 34433);
  CHECK(!orbisdesk::RegistryMsvcVersion(reg, false));
  const std::string system_reg = base + "/system.reg";
  put(system_reg, reg.c_str());

  // the user's own seed lines stay; the section is added once and the seed is armed again
  const std::string seed = base + "/registry.seed";
  put(seed, "[HKCU\\Software\\Example]\n\"Key\"=string:\"mine\"");
  auto kept = orbisdesk::KeepMsvcSeed(seed, windows, system_reg);
  CHECK(kept.written && kept.rearm && !kept.failed);
  std::string seed_text;
  {
    FILE* f = std::fopen(seed.c_str(), "rb");
    CHECK(f);
    char buffer[4096];
    seed_text.assign(buffer, std::fread(buffer, 1, sizeof(buffer), f));
    std::fclose(f);
  }
  CHECK(seed_text.rfind("[HKCU\\Software\\Example]\n\"Key\"=string:\"mine\"\n; OrbisDesk:", 0) == 0);
  CHECK(seed_text.find("[HKLM\\SOFTWARE\\Microsoft\\VisualStudio\\14.0\\VC\\Runtimes\\x64]\n\"Installed\"=dword:1\n"
                  "\"Major\"=dword:14\n\"Minor\"=dword:44\n\"Bld\"=dword:35211\n\"Rbld\"=dword:0\n"
                  "\"Version\"=string:\"v14.44.35211.00\"\n") != std::string::npos);
  CHECK(seed_text.find("Runtimes\\x86") == std::string::npos);  // syswow64's msvcp140.dll is Microsoft's but has no version
  // the registry already says 14.44: nothing to do
  put(system_reg, "WINE REGISTRY Version 2\n\n[Software\\\\Microsoft\\\\VisualStudio\\\\14.0\\\\VC\\\\Runtimes\\\\x64] 1\n"
                  "\"Bld\"=dword:0000898b\n\"Major\"=dword:0000000e\n\"Minor\"=dword:0000002c\n");
  kept = orbisdesk::KeepMsvcSeed(seed, windows, system_reg);
  CHECK(!kept.written && !kept.rearm && !kept.failed);
  // an update put Wine's 14.42 back: applied again, the file unchanged
  put(system_reg, reg.c_str());
  kept = orbisdesk::KeepMsvcSeed(seed, windows, system_reg);
  CHECK(!kept.written && kept.rearm);
  // Wine's msvcp140.dll again: the section goes, the user's lines stay
  put(windows + "/system32/msvcp140.dll", "MZ....Wine builtin DLL....");
  kept = orbisdesk::KeepMsvcSeed(seed, windows, system_reg);
  CHECK(kept.written && !kept.rearm);
  {
    FILE* f = std::fopen(seed.c_str(), "rb");
    CHECK(f);
    char buffer[4096];
    seed_text.assign(buffer, std::fread(buffer, 1, sizeof(buffer), f));
    std::fclose(f);
  }
  CHECK(seed_text == "[HKCU\\Software\\Example]\n\"Key\"=string:\"mine\"\n");
  // no seed and Wine's runtime: no file made
  fs::remove(seed);
  kept = orbisdesk::KeepMsvcSeed(seed, windows, system_reg);
  CHECK(!kept.written && !kept.rearm && !fs::exists(seed));
}

// A launcher primary task gives way to the game (Fallout 3 GOTY's info: launcher, then one visible game, a tool)
void LauncherGivesWay() {
  const auto info = playden::gog::ParseInfo(R"({"gameId":"1454315831","playTasks":[
 {"category":"launcher","isPrimary":true,"name":"Fallout 3","path":"FalloutLauncher.exe","type":"FileTask"},
 {"category":"game","name":"Fallout 3","path":"Fallout3.exe","type":"FileTask"},
 {"category":"tool","name":"G.E.C.K.","path":"Geck.exe","type":"FileTask"},
 {"category":"document","name":"Support","link":"https://example.invalid","type":"URLTask"}]})");
  CHECK(info);
  const auto launches = playden::gog::PlayLaunchesFromInfo(*info);
  CHECK(launches.size() == 3 && launches[0].executable == "Fallout3.exe" &&
        launches[1].executable == "FalloutLauncher.exe" && launches[2].executable == "Geck.exe");
  // a primary game stays first
  const auto plain = playden::gog::ParseInfo(R"({"playTasks":[
 {"category":"game","isPrimary":true,"name":"G","path":"game.exe","type":"FileTask"},
 {"category":"launcher","name":"L","path":"launcher.exe","type":"FileTask"}]})");
  CHECK(plain);
  const auto order = playden::gog::PlayLaunchesFromInfo(*plain);
  CHECK(playden::gog::LaunchesFromInfo(*info).front().executable == "FalloutLauncher.exe");  // GOG's own choice
  CHECK(order.size() == 2 && order[0].executable == "game.exe" && order[1].executable == "launcher.exe");
}

}  // namespace

// A meta without buildId, as older builds have (Fallout 3 GOTY's 2017 build): it still parses. A buildId that is
// there must be an ID.
void MetaWithoutBuildId() {
  const std::string depots = ",\"depots\":[{\"productId\":\"1900000001\",\"languages\":[\"*\"],"
                             "\"manifest\":\"0123456789abcdef0123456789abcdef\",\"size\":10,\"compressedSize\":8}]";
  const auto without = playden::gog::ParseMeta("{\"baseProductId\":\"1900000001\",\"version\":2" + depots + "}");
  CHECK(without && without->base_product == 1900000001u && without->build_id.empty() && without->depots.size() == 1);
  const auto with = playden::gog::ParseMeta("{\"baseProductId\":\"1900000001\",\"buildId\":\"42\"" + depots + "}");
  CHECK(with && with->build_id == "42");
  CHECK(!playden::gog::ParseMeta("{\"baseProductId\":\"1900000001\",\"buildId\":\"x\"" + depots + "}"));
}

int main(int argc, char** argv) {
  CHECK(argc == 3);
  g_fixtures = argv[1];
  g_scratch = argv[2];
  MetaWithoutBuildId();
  LauncherGivesWay();
  RecordsRoundTrip();
  RedistChoices();
  NonSteamRedists();
  Gen2Installs();
  Gen2Resumes();
  Gen1Installs();
  Gen2Updates();
  Gen1Updates();
  RedistInstalls();
  std::printf("gog host: ok\n");
  return 0;
}
