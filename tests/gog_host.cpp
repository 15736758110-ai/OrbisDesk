// SPDX-License-Identifier: GPL-3.0-or-later
// The GOG account worker and installer glue (native/gog) against a fake GOG: Playden's stub transport and CDN
// (tests/gog, synthetic data only). Signs in with a code, reads the library, installs a gen 2 build (its info file, a
// registry script, a stop and a resume, its redistributables from the dependency store) and a gen 1 build, checks
// what the first Play runs of the redistributables, and checks no token reaches a log line. Run by
// tests/test_gog_host.py.

#include "gog/gog_cdn_stub.h"
#include "gog/gog_synthetic_game.h"
#include "gog/gog_stub_transport.h"

#include "gog_account.h"
#include "gog_details.h"
#include "gog_install.h"
#include "gog_library.h"
#include "gog_redist.h"

#include <sys/stat.h>

#include <atomic>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <filesystem>
#include <mutex>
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
// HKLM and HKCU values, with {app}: the seed carries them
const std::string kScript = R"({"actions":[
 {"install":{"action":"setRegistry","arguments":{"root":"HKEY_LOCAL_MACHINE","subkey":"Software\\GOG.com\\Games\\{productID}","valueName":"PATH","valueData":"{app}","valueType":"string"}},"languages":["*"],"name":"path"},
 {"install":{"action":"setRegistry","arguments":{"root":"HKEY_CURRENT_USER","subkey":"Software\\Synthetic","valueName":"Volume","valueData":"16","valueType":"dword"}},"languages":["*"],"name":"volume"}
],"productId":"1900000001"})";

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
  CHECK(record->registry_values == 2);  // one HKLM value (written to both views) and one HKCU
  const std::string seed = Text(root / "registry.seed");
  CHECK(seed.find("[HKLM32\\Software\\GOG.com\\Games\\1900000001]") != std::string::npos);
  CHECK(seed.find("[HKLM\\Software\\GOG.com\\Games\\1900000001]") != std::string::npos);
  CHECK(seed.find("\"PATH\"=string:\"D:\\\\GOG Games\\\\1900000001\"") != std::string::npos ||
        seed.find("\"PATH\"=string:\"D:\\GOG Games\\1900000001\"") != std::string::npos);
  CHECK(seed.find("[HKCU\\Software\\Synthetic]") != std::string::npos && seed.find("\"Volume\"=dword:16") != std::string::npos);
  world.NoSecretsLogged();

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

}  // namespace

int main(int argc, char** argv) {
  CHECK(argc == 3);
  g_fixtures = argv[1];
  g_scratch = argv[2];
  RecordsRoundTrip();
  RedistChoices();
  Gen2Installs();
  Gen2Resumes();
  Gen1Installs();
  RedistInstalls();
  std::printf("gog host: ok\n");
  return 0;
}
