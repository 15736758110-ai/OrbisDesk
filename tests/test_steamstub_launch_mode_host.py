#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Actual ColdClient state/menu/plan code with simulated pad and temporary game files."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
text = (root/'native/steam/steam_bigpicture.inc.cpp').read_text()
def part(start, end):
    begin = text.index(start)
    return text[begin:text.index(end, begin)]

code = r'''
#include <cassert>
#include <cerrno>
#include <cstdint>
#include <cstdarg>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <vector>
#include <unistd.h>
#include "steam_ui.h"
#include "steam_bp.h"
#include "pw_steamstub_profile.h"
#include "steam_known_games.h"
namespace fs=std::filesystem;
static std::string game_root;
static std::string failure;
static std::deque<unsigned> pad;
static unsigned refreshed;
static std::string registry_seed_state;
static std::string registry_seed_prefix;
struct Game {uint32_t app=0;std::string name;bool non_steam=false;
 struct NonSteam {uint32_t id=0;std::string program,folder,options;} ns;};
static std::string GameRoot(uint32_t) {return game_root;}
static void note(const char*,...) {}
static void trace_note(const char*,...) {}
static bool ReadAll(const std::string& p,std::string* out,int* error) {
    std::ifstream f(p);if(!f){*error=ENOENT;return false;}
    *out=std::string(std::istreambuf_iterator<char>(f),{});return true;
}
static bool WriteText(const std::string& p,const std::string& s,int) {
    if(!failure.empty()&&p.find(failure)!=std::string::npos){failure.clear();return false;}
    std::ofstream f(p);f<<s;return bool(f);
}
namespace orbisdesk {
struct Check {bool present=true,pe=true,steamstub=true;std::string arch="x86";};
struct InstalledRecord {uint32_t app=0;bool steamstub=true,steam_api=true;int format=2;std::vector<std::string> steam_api_paths={"steam_api.dll"};
 std::vector<Check> checks={{}};std::vector<int> launches;std::string language="english",arch="x86";};
struct LaunchEntry {bool ok=true;size_t index=0;std::string image,directory,arguments,skipped;bool chosen=false,chosen_missing=false;};
struct InstallResult {bool ok;std::vector<int> launches;std::vector<Check> checks;};
struct Shortcuts {bool launcher;};
static bool emulated;
static bool restore_fail;
static unsigned forgotten_emulators;
static bool PathExists(const std::string& p){return fs::exists(p);}
static std::string WindowsToUnix(const std::string& p){return p;}
static bool EmulatorEnabled(const std::string&){return emulated;}
struct LaunchOverride {bool set=false;};  // no executable chosen on the game's page (steam_shortcut.h)
static LaunchOverride ReadLaunchOverride(const std::string&){return {};}
static std::string RegistrySeedPath(const std::string& p){return p+"/registry.seed";}
static std::string RegistrySeedStatePath(const std::string& p){return p+"/registry.seed.state";}
static std::string RegistrySeedState(const std::string&){return registry_seed_state;}
static std::string RegistrySeedPrefixId(){return registry_seed_prefix;}
static bool SetRegistrySeedState(const std::string&,const std::string& state){registry_seed_state=state;return true;}
static std::string UnixToWindows(const std::string& p){return p;}
static std::string WindowsFolder(const std::string& p){auto i=p.find_last_of("/\\");return i==std::string::npos?std::string():p.substr(0,i);}
static bool RestoreEmulator(const std::string&,void(*)(const char*,...),std::string*){if(restore_fail)return false;emulated=false;return true;}
static bool ForgetEmulator(const std::string&){++forgotten_emulators;emulated=false;return true;}
static bool EnableEmulator(const std::string&,uint32_t,const std::vector<std::string>&,const std::string&,
                           void(*)(const char*,...),std::string*){emulated=true;return true;}
static LaunchEntry ChooseLaunchEntry(const std::vector<int>&,const std::vector<Check>&,const std::string& p,
                                    const std::string&,bool){LaunchEntry e;e.image=p+"/game.exe";e.directory=p;return e;}
static Shortcuts WriteGameShortcuts(uint32_t,const std::string&,const InstallResult&,const std::string&,
                                    const std::string&,const std::string&,bool cold){return {cold};}
}
constexpr const char* kColdClientFile=".orbisdesk-coldclient.txt";
constexpr const char* kLaunchModeFile=".orbisdesk-launch-mode.txt";
static std::string kLaunchPlanDir;
static std::string cold_dir;
#define kColdClientDir cold_dir
constexpr const char* kColdClientWindows="C:\\orbis\\steam\\coldclient";
static void StorageMessage(const std::string&){}
static std::string SecondLauncher(const std::string&){return "";}
static bool Confirm(const std::string&,const std::string&,const std::string&,const std::string&,
                    const std::string&,bool,int){return true;}
static void ToggleEmulator(const Game&,const std::string&,const orbisdesk::InstalledRecord&){orbisdesk::emulated=true;}
template<class F>static void Present(F){} // rendering has its own gallery; exercise the actual menu's state transitions
extern "C" unsigned steam_ui_wait(unsigned mask){assert(!pad.empty());unsigned b=pad.front();pad.pop_front();assert(mask&b);return b;}
extern "C" int steam_ui_show(const char*,const char*){return 0;}
static bool RefreshLaunchPlan(uint32_t){++refreshed;return true;}
static bool CloudRouted(uint32_t){return false;}  // steam_bigpicture_state.inc.cpp: no Steam Cloud game here
static void RemoveLegacySteamDll(const std::string&){}  // the Online steam.dll copy (ProvideLegacySteamDll) has its own check
#define WARN_LINE "\x03"  // steam_client.cpp
static std::string valve_folder;  // steam_bigpicture.inc.cpp kValveClientFolder
#define kValveClientFolder valve_folder.c_str()
static std::string Upper(std::string s){for(auto& c:s)c=static_cast<char>(toupper(static_cast<unsigned char>(c)));return s;}
namespace orbisdesk {
static InstalledRecord installed_record;  // what the install just wrote (SteamStubInstallLines reads it)
static bool record_readable=true;
static bool ReadInstallRecord(const std::string&,InstalledRecord* r){if(!record_readable)return false;*r=installed_record;return true;}
}
namespace orbisdesk::rockstar {
static bool CredentialPath(const std::string& root,std::string* path,std::string*) {
    *path=root+"/.playden-rockstar/test-credential";
    return true;
}
}
''' + part('struct ColdClientState {','// a second launcher') + part('bool ColdClientFilesReady(',"// The loader's ini")
code += part("// The loader's ini",'// ---- each installed game')
code += part('struct LaunchPlan {','bool RefreshLaunchPlan(')
code += part('enum class NonSteamSeedRoute {','#include "steam_layouts.inc.cpp"')
code += part('enum LaunchMode {','bool LaunchModeMenu(const Game& game, const bp::GameView& page, const orbisdesk::InstalledRecord& record);')
code += part('std::string LaunchModeText(', '// Triangle on an installed')
code += 'bool ApplyLaunchMode(const Game& game, const orbisdesk::InstalledRecord& record, int selected);\n'  # 05.84
code += 'void WriteLaunchModes(const Game&) {}\n'  # 05.84: the overlay's file, not part of this check
code += ('std::string LaunchModesPath(std::uint32_t app, const char* suffix) '
         '{return kLaunchPlanDir+"/"+std::to_string(app)+suffix;}\n')  # 05.87: ApplyLaunchMode drops <app>.next
code += part('bool LaunchModeMenu(const Game& game, const bp::GameView& page, const orbisdesk::InstalledRecord& record) {',
             'std::string ArchName(')
code += part('int DefaultLaunchMode(', '// 1 when a pending mode')  # 05.85
code += r'''
int main(int argc,char** argv){
 assert(argc==2);game_root=std::string(argv[1])+"/one";cold_dir=std::string(argv[1])+"/cold";
 kLaunchPlanDir=std::string(argv[1])+"/launch";
 fs::create_directories(game_root);fs::create_directories(cold_dir);
 for(auto n:{"steamclient.dll","steamclient64.dll","steamclient_loader_x86.exe","steamclient_loader_x64.exe",
              "orbisdesk_steamstub_x86.dll","orbisdesk_steamstub_x64.dll"})std::ofstream(cold_dir+"/"+n)<<"fixture";
 std::ofstream(game_root+"/game.exe")<<"EXE unchanged";
 Game game;game.app=19680;game.name="fixture";orbisdesk::InstalledRecord record;bp::GameView page;
 assert(CurrentLaunchMode(game_root)==kModeDirect);
 assert(RecommendedLaunchMode(record)==kModeOnline);
 assert(WriteText(game_root+"/"+kColdClientFile,"on\n",0644));
 assert(CurrentLaunchMode(game_root)==kModeCold&&!ReadColdClient(game_root).compatibility);
 pad={STEAM_UI_DOWN,STEAM_UI_CROSS};assert(LaunchModeMenu(game,page,record));
 assert(CurrentLaunchMode(game_root)==kModeCompat&&ReadColdClient(game_root).compatibility);
 auto marker=game_root+"/game.exe"+PW_STEAMSTUB_SUFFIX;
 std::string contents;int error=0;assert(ReadAll(marker,&contents,&error)&&contents==PW_STEAMSTUB_MAGIC);
 auto plan=PlanLaunch(game.app,record,game_root);assert(plan.ok&&plan.start.image.find("loader_x86.exe")!=std::string::npos);
 fs::remove(marker);orbisdesk::LaunchEntry loader,entry;entry.image=game_root+"/game.exe";
 assert(SetUpColdClient(game,record,entry,&loader)&&fs::exists(marker)); // Play restores the same per-EXE marker
 pad={STEAM_UI_UP,STEAM_UI_CROSS};assert(LaunchModeMenu(game,page,record));
 assert(CurrentLaunchMode(game_root)==kModeCold&&!fs::exists(marker));
 failure=kColdClientFile;unsigned before=refreshed;
 pad={STEAM_UI_DOWN,STEAM_UI_CROSS};assert(!LaunchModeMenu(game,page,record));
 assert(CurrentLaunchMode(game_root)==kModeCold&&!fs::exists(marker)&&refreshed==before);
 failure=PW_STEAMSTUB_SUFFIX;pad={STEAM_UI_DOWN,STEAM_UI_CROSS};assert(!LaunchModeMenu(game,page,record));
 assert(CurrentLaunchMode(game_root)==kModeCold&&refreshed==before);
 pad={STEAM_UI_DOWN,STEAM_UI_CROSS};assert(LaunchModeMenu(game,page,record));
 pad={STEAM_UI_DOWN,STEAM_UI_CROSS};assert(LaunchModeMenu(game,page,record));
 pad={STEAM_UI_DOWN,STEAM_UI_CROSS};assert(LaunchModeMenu(game,page,record));
 assert(CurrentLaunchMode(game_root)==kModeDirect&&!fs::exists(marker));
 pad={STEAM_UI_UP,STEAM_UI_CROSS};assert(LaunchModeMenu(game,page,record));
 assert(CurrentLaunchMode(game_root)==kModeOnline);
 assert(LaunchModeUnavailable(kModeOnline,game_root,record).empty());
 assert(ShortcutThroughLauncher(game.app,game_root));  // its shortcuts and tile: steam-open --play, which asks Big Picture
 auto online_plan=PlanLaunch(game.app,record,game_root);
 assert(online_plan.ok&&online_plan.online&&online_plan.start.image==game_root+"/game.exe"&&online_plan.ini.empty());
 pad={STEAM_UI_DOWN,STEAM_UI_CROSS};assert(LaunchModeMenu(game,page,record));
 assert(CurrentLaunchMode(game_root)==kModeDirect&&!ShortcutThroughLauncher(game.app,game_root));
 std::ofstream(game_root+"/registry.seed")<<"[HKCU\\Software\\Example]\\n\"Key\"=string:\"value\"\\n";
 record.steamstub=false;for(auto& check:record.checks)check.steamstub=false;
 registry_seed_state="pending";
 auto seeded_plan=PlanLaunch(game.app,record,game_root);
 assert(seeded_plan.ok&&seeded_plan.registry_seed==game_root+"/registry.seed");
 assert(seeded_plan.registry_state==game_root+"/registry.seed.state");
 assert(ShortcutThroughLauncher(game.app,game_root));
 registry_seed_prefix="0123456789abcdef";registry_seed_state="applied 0123456789abcdef";
 // applied to this prefix: still read on Play, so values the registry lost since are written back
 assert(ShortcutThroughLauncher(game.app,game_root)&&PlanLaunch(game.app,record,game_root).registry_seed==game_root+"/registry.seed");
 registry_seed_prefix="fedcba9876543210";assert(ShortcutThroughLauncher(game.app,game_root));
 registry_seed_prefix.clear();assert(ShortcutThroughLauncher(game.app,game_root));registry_seed_prefix="0123456789abcdef";
 registry_seed_state="failed";assert(ShortcutThroughLauncher(game.app,game_root));
 fs::remove(game_root+"/registry.seed");assert(!ShortcutThroughLauncher(game.app,game_root));
 registry_seed_state.clear();
 Game imported;imported.app=0x80000001u;imported.name="imported";imported.non_steam=true;
 imported.ns.id=imported.app;imported.ns.program=game_root+"/game.exe";imported.ns.folder=game_root;imported.ns.options="-windowed";
 std::ofstream(game_root+"/registry.seed")<<"[HKCU\\Software\\Example]\n\"Key\"=string:\"value\"\n";
 orbisdesk::LaunchEntry imported_launch;registry_seed_state.clear();
 assert(PrepareNonSteamRegistrySeed(imported,&imported_launch)==NonSteamSeedRoute::kReady);
 assert(imported_launch.image=="C:\\orbis\\steam-open.exe"&&imported_launch.arguments=="--play "+std::to_string(imported.app));
 std::string imported_plan;assert(ReadAll(kLaunchPlanDir+"/"+std::to_string(imported.app)+".plan",&imported_plan,&error));
 assert(imported_plan.find("registry_seed="+game_root+"/registry.seed\n")!=std::string::npos);
 assert(imported_plan.find("command=\""+game_root+"/game.exe\" -windowed\n")!=std::string::npos);
 assert(registry_seed_state=="pending");registry_seed_state="applied 0123456789abcdef";
 orbisdesk::LaunchEntry applied_launch;
 assert(PrepareNonSteamRegistrySeed(imported,&applied_launch)==NonSteamSeedRoute::kReady&&registry_seed_state=="applied 0123456789abcdef");
 registry_seed_state="none";orbisdesk::LaunchEntry none_launch;
 assert(PrepareNonSteamRegistrySeed(imported,&none_launch)==NonSteamSeedRoute::kNone);
 registry_seed_state="applied 0123456789abcdef";
 registry_seed_prefix="fedcba9876543210";orbisdesk::LaunchEntry other_prefix;
 assert(PrepareNonSteamRegistrySeed(imported,&other_prefix)==NonSteamSeedRoute::kReady&&registry_seed_state=="applied 0123456789abcdef");
 registry_seed_prefix="0123456789abcdef";
 registry_seed_state="failed";orbisdesk::LaunchEntry retry_launch;
 assert(PrepareNonSteamRegistrySeed(imported,&retry_launch)==NonSteamSeedRoute::kReady&&registry_seed_state=="failed");
 assert(retry_launch.image=="C:\\orbis\\steam-open.exe");
 fs::remove(game_root+"/registry.seed");registry_seed_state.clear();
 record.steamstub=true;for(auto& check:record.checks)check.steamstub=true;
 orbisdesk::emulated=true;orbisdesk::restore_fail=true;
 pad={STEAM_UI_DOWN,STEAM_UI_DOWN,STEAM_UI_DOWN,STEAM_UI_CROSS};
 assert(!LaunchModeMenu(game,page,record));
 assert(orbisdesk::emulated&&orbisdesk::forgotten_emulators==0);
 orbisdesk::restore_fail=false;orbisdesk::emulated=false;
 record.steamstub=false;for(auto& check:record.checks)check.steamstub=false;
 assert(!LaunchModeUnavailable(kModeCompat,game_root,record).empty());
 record.steamstub=true;fs::remove(cold_dir+"/orbisdesk_steamstub_x86.dll");
 assert(!LaunchModeUnavailable(kModeCompat,game_root,record).empty());
 assert(ColdClientFilesReady()&&!ColdClientFilesReady(true));
 assert(ReadAll(game_root+"/game.exe",&contents,&error)&&contents=="EXE unchanged");
 {/* 05.85: unchosen, a Steam API game (Balatro) starts with the emulator; a SteamStub one (Online) or a chosen mode stays */
  std::string fresh=std::string(argv[1])+"/fresh";fs::create_directories(fresh);std::string kept=game_root;game_root=fresh;
  orbisdesk::InstalledRecord api;api.steamstub=false;for(auto& check:api.checks)check.steamstub=false;
  assert(RecommendedLaunchMode(api)==kModeApi&&DefaultLaunchMode(fresh,api)==kModeApi);
  assert(DefaultLaunchMode(fresh,record)==-1);  /* SteamStub: Online is the recommended one, not put in by itself */
  orbisdesk::InstalledRecord old=api;old.format=1;assert(DefaultLaunchMode(fresh,old)==-1);  /* Verify first */
  assert(ApplyLaunchMode(game,api,kModeApi)&&orbisdesk::emulated&&CurrentLaunchMode(fresh)==kModeApi);
  assert(DefaultLaunchMode(fresh,api)==-1);
  fs::create_directories(kLaunchPlanDir);std::ofstream(kLaunchPlanDir+"/19680.next")<<"coldclient\n";
  pad={STEAM_UI_UP,STEAM_UI_CROSS};assert(LaunchModeMenu(game,page,api)&&CurrentLaunchMode(fresh)==kModeDirect);
  assert(!fs::exists(kLaunchPlanDir+"/19680.next"));  /* 05.87: Triangle's choice drops the overlay's older one */
  assert(UserChoseLaunchMode(fresh)&&DefaultLaunchMode(fresh,api)==-1);  /* Direct chosen by hand stays */
  game_root=kept;}
 {/* a known game (steam_known_games.h, Skyrim SE): its mode is recommended and goes in, from any unchosen mode */
  std::string fresh=std::string(argv[1])+"/known";fs::create_directories(fresh);std::string kept=game_root;game_root=fresh;
  orbisdesk::InstalledRecord skyrim;skyrim.app=489830;skyrim.steamstub=false;for(auto& check:skyrim.checks)check.steamstub=false;
  assert(RecommendedLaunchMode(skyrim)==kModeOnline&&DefaultLaunchMode(fresh,skyrim)==kModeOnline);
  assert(ApplyLaunchMode(game,skyrim,kModeApi)&&CurrentLaunchMode(fresh)==kModeApi);
  assert(!UserChoseLaunchMode(fresh)||DefaultLaunchMode(fresh,skyrim)==-1);
  if(!UserChoseLaunchMode(fresh))assert(DefaultLaunchMode(fresh,skyrim)==kModeOnline);
  assert(ApplyLaunchMode(game,skyrim,kModeOnline)&&CurrentLaunchMode(fresh)==kModeOnline&&DefaultLaunchMode(fresh,skyrim)==-1);
  orbisdesk::InstalledRecord other=skyrim;other.app=12345;assert(RecommendedLaunchMode(other)==kModeApi);
  game_root=kept;}
 {/* PR 295: SteamStub found by the install. Nobody chose a mode: Online goes in; a mode chosen before stays */
  const auto has=[](const std::string& s,const char* x){return s.find(x)!=std::string::npos;};
  std::string fresh=std::string(argv[1])+"/stub";fs::create_directories(fresh);std::string kept=game_root;game_root=fresh;
  valve_folder=std::string(argv[1])+"/valve";
  orbisdesk::installed_record=orbisdesk::InstalledRecord{};orbisdesk::emulated=false;
  std::string page=SteamStubInstallLines(game,fresh);
  assert(has(page,"STEAMSTUB DRM")&&has(page,"LAUNCH MODE SET TO VALVE STEAM (ONLINE)")&&CurrentLaunchMode(fresh)==kModeOnline);
  assert(has(page,"VALVE'S STEAM CLIENT IS NOT ON THE CONSOLE YET"));
  page=SteamStubInstallLines(game,fresh);  /* a verify later: Online stays, nothing set again */
  assert(has(page,"LAUNCH MODE: VALVE STEAM (ONLINE). PLAY STARTS IT.")&&!has(page,"SET TO"));
  /* chosen by hand before: kept, with how to change it */
  assert(ApplyLaunchMode(game,orbisdesk::installed_record,kModeDirect)&&UserChoseLaunchMode(fresh));
  page=SteamStubInstallLines(game,fresh);
  assert(has(page,"YOUR CHOICE, KEPT")&&has(page,"CANNOT START THIS GAME")&&CurrentLaunchMode(fresh)==kModeDirect);
  fs::remove(fresh+"/"+kLaunchModeFile);fs::create_directories(valve_folder);  /* client there: no client line */
  std::ofstream(valve_folder+"/steamclient64.dll")<<"x";std::ofstream(valve_folder+"/steamclient.dll")<<"x";
  page=SteamStubInstallLines(game,fresh);
  assert(has(page,"SET TO VALVE STEAM (ONLINE)")&&!has(page,"NOT ON THE CONSOLE"));
  fs::remove(fresh+"/"+kLaunchModeFile);orbisdesk::record_readable=false;  /* no record: nothing changed */
  page=SteamStubInstallLines(game,fresh);
  assert(has(page,"WAS NOT CHANGED")&&CurrentLaunchMode(fresh)==kModeDirect);
  orbisdesk::record_readable=true;
  game_root=kept;}
 assert(!fs::exists(std::string(argv[1])+"/two/game.exe"+PW_STEAMSTUB_SUFFIX));
 puts("PASS actual launch modes: old ColdClient unchanged, Online Steam mode and its online launch plan, protected DLL restore failure, opt-in, Play and plan, disable, failures/rollback, missing payload, EXE unchanged");
}
'''
with tempfile.TemporaryDirectory(prefix='orbisdesk-compat-menu-') as temporary:
    path=Path(temporary)
    (path/'check.cpp').write_text(code)
    subprocess.run(['clang++-19','-fuse-ld=lld','-std=c++17','-O1','-g','-Wall','-Wextra','-Werror',
                    '-Wno-unused-function','-fsanitize=address,undefined','-no-pie',
                    '-I'+str(root/'native/steam'),'-I'+str(root/'platform/ps4'),
                    str(path/'check.cpp'),'-o',str(path/'check')],check=True)
    subprocess.run([str(path/'check'),str(path)],check=True,timeout=20)
