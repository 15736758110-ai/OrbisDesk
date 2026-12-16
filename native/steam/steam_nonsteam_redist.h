// SPDX-License-Identifier: GPL-3.0-or-later
// An imported (non-Steam) game's redistributables, run once on its first Play, as a GOG game's are
// (native/gog/gog_redist.h, whose rules, plan and results this reuses).
//
// An imported game names no dependencies, so its folder is searched for the installers games ship beside them
// (FindRedistInstallers: _CommonRedist, Redist, Support... Microsoft's vcredist/vc_redist, PhysX, OpenAL, DirectX,
// Unreal's prerequisites, .NET). Each is classified from its file name, its version resource and the folders it is in
// (ClassifyRedist) into GOG's dependency IDs, and gog::ChooseRedist decides what runs:
// - Visual C++ 2005 and 2008, PhysX, OpenAL, .NET (Core) desktop runtimes: run, silently where the installer allows;
// - Visual C++ 2010 to 2022, DirectX, Unreal's prerequisites, the .NET Framework, XNA: not run, Wine has them.
// Visual C++ 2010 to 2022 runs anyway for a game whose page turned "Microsoft's Visual C++" on: Microsoft's package
// then replaces Wine's DLLs in the shared prefix, for every game (docs/VCRUNTIME_FALLBACK.md), so it is the player's
// choice, per game, for a game that fails on Wine's.
//
// The prefix is shared, so what runs is installed for every game; each game keeps its own results (the plan and
// "done" files under DATA_DIR/nonsteam-redist/<id>/, never in the game's folder), and an installer that finds its
// package already there answers "already" at once. Logs carry IDs, counts and codes, never a path or a name.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "../gog/gog_redist.h"
#include "steam_nonsteam.h"

namespace orbisdesk {

struct RedistGuess {
  std::string id;         // GOG's dependency ID: MSVC2008, MSVC2015_x64, PHYSX, openAL, DirectX...
  std::string arguments;  // the installer's silent switches ("" when it has none known: it shows its own window)
  int msvc_year = 0;      // Visual C++: 2005..2022 (2015 for the whole 2015-2022 family)
};
// What the installer at `relative` (game-relative, '/' separators) is, from its name, folders and version resource.
std::optional<RedistGuess> ClassifyRedist(const std::string& relative, const ExeInfo& info);

// The game's packages, in path order, one per ID (the newest Visual C++ 2015-2022 of each architecture), each with
// what Play does with it. `microsoft_vc`: the page's choice to run Visual C++ 2010-2022 too. `root` gets the game's
// folder (a console path).
std::vector<gog::RedistStep> PlanNonSteamRedists(const std::string& program, bool microsoft_vc, std::string* root);
// Whether `steps` hold a Visual C++ 2010-2022 package.
bool HasModernMsvc(const std::vector<gog::RedistStep>& steps);

// The shared folder's Visual C++ 2010-2022 installers (`shared_dir`, a console path, its files only: the player puts
// Microsoft's vc_redist.x64.exe there for games that ship none), for a game that chose Microsoft's Visual C++: the
// IDs `game_steps` don't have, newest per ID, programs relative to `shared_dir`, all to run. Microsoft's runtime
// packages taken out of a bundle, one folder each (vc_runtimeMinimum_x64.msi and vc_runtimeAdditional_x64.msi beside
// their cab1.cab), replace the bundle of their ID: two steps of one ID, run by 64-bit msiexec.
std::vector<gog::RedistStep> SharedMsvcRedists(const std::string& shared_dir, const std::vector<gog::RedistStep>& game_steps);

// An installer can end with 0 and install nothing (Microsoft's Visual C++ bundle did, when Wine told the 32-bit
// bundle it ran on 32-bit Windows). Forgets the "done" results of Visual C++ 2010-2022 IDs whose runtime DLL in the
// prefix is missing or still Wine's own (msvcr100/110/120.dll; vcruntime140.dll and msvcp140.dll, and for x64
// vcruntime140_1.dll; system32 for _x64, else syswow64), so the next Play runs them again. `windows_dir`: the prefix's
// C:\windows as a console path. Returns how many.
std::size_t ForgetUninstalledMsvc(std::optional<gog::RedistDone>* done, const std::string& windows_dir);

// Wine's msiexec keeps a file whose version is not older than the package's, and ignores REINSTALLMODE
// (dlls/msi/files.c calculate_install_state); Wine's msvcp140.dll and vcruntime140_1.dll say 14.50, Microsoft's 14.44.
// Deletes Wine's own copies of the Visual C++ 2015-2022 runtime files where a `pending` MSVC2015 step installs them
// (system32 for _x64, else syswow64), so Microsoft's package puts its own in place; an install that fails leaves them
// missing until the next start, which restores Wine's (hw_install_vcrt_repair). Microsoft's copies are never touched.
// Returns how many it deleted.
std::size_t RemoveWineMsvcCopies(const std::vector<gog::RedistStep>& pending, const std::string& windows_dir);

// A PE file's version resource (VS_FIXEDFILEINFO's file version): {major, minor, build, revision}, or none.
std::optional<std::array<unsigned, 4>> PeFileVersion(const std::string& path);

// The prefix's VC\Runtimes\<x64|x86> version in Wine's system.reg text: {major, minor, build}, or none.
std::optional<std::array<unsigned, 3>> RegistryMsvcVersion(const std::string& system_reg, bool x64);

// Microsoft's Visual C++ bundle writes HKLM\SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\<arch> after its
// packages; the packages alone (vc_runtime*.msi) don't, and Unreal's launchers check it (LEGO Batman: Legacy of the
// Dark Knight wants 14.42.34438). Wine's own value (loader/wine.inf, 14.42.34433) ships in OrbisDesk's
// system.reg.build, so every OrbisDesk update puts it back (docs/REGISTRY_ACROSS_UPDATES.md: the build's keys win).
// Keeps an OrbisDesk section in the game's registry.seed (`seed_path`, the user's own lines untouched) with the
// version of Microsoft's msvcp140.dll in system32 (x64) and syswow64 (x86), and drops it while those are Wine's.
// `written`: the seed file changed; `rearm`: it has to be applied again (it changed, or the prefix's registry,
// `system_reg_path`, says less than it). `windows_dir`: the prefix's C:\windows as a console path.
struct MsvcSeedResult {
  bool written = false;
  bool rearm = false;
  bool failed = false;
};
MsvcSeedResult KeepMsvcSeed(const std::string& seed_path, const std::string& windows_dir,
                            const std::string& system_reg_path);

// The page's per-game choice, kept in `path` as one id per line (0600).
bool MicrosoftVcChosen(const std::string& path, std::uint32_t id);
bool SetMicrosoftVc(const std::string& path, std::uint32_t id, bool on);

}  // namespace orbisdesk
