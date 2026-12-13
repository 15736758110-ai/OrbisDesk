// SPDX-License-Identifier: GPL-3.0-or-later
// A GOG game's redistributables (GOG's "dependencies": Visual C++, DirectX, PhysX, .NET, OpenAL...), run once on the
// game's first Play.
//
// Playden's installer downloads every `__redist` package the build names from GOG's public dependency store into
// .playden-gog/redist/<ID>/ and lists each with its program and GOG's silent switches (gog/dependencies.h); the
// install record keeps that list (gog_install.h). Playden for PS5 can't start installers on its console, so it
// installs Windows Installer packages itself. OrbisDesk's Wine can start them, so a package runs as GOG Galaxy runs
// it: its program with its switches, inside the Wine prefix. steam-open does that on the first Play, after the
// registry seed and before the game (native/steam/orbis_steam_open.c, run_gog_redists), and writes each result beside
// the game. Every package runs once per Wine prefix: a failure is logged and kept, never retried at each Play, and
// the game starts all the same.
//
// The Wine prefix is shared by every game, and it already holds most of what these packages bring, so only the
// packages that add something it lacks run (ChooseRedist):
// - MSVC2005, MSVC2008 (and _x64): run. They put the VC80 and VC90 runtime and MFC assemblies into winsxs, which this
//   prefix lacks (it has only common controls 6 there, tools/stage-wine-extras.py), and leave system32 alone.
//   MSVC2005 runs with "/q", winetricks' switch: GOG's nested command names the 8.3 name Windows gives the file
//   IExpress unpacks, which Wine names differently.
// - MSVC2010 to MSVC2026: not run ("builtin"). The prefix has Wine's builtin runtimes for all of them, and the
//   package would replace them with Microsoft's for every game (docs/VCRUNTIME_FALLBACK.md).
// - DirectX, UE4REDIST: not run ("builtin"). D3DX9/10/11, D3DCompiler, XACT, XAudio2, X3DAudio and XInput are Wine
//   builtins in the prefix (tools/stage-wine-i386.py); UE4's prerequisites are Visual C++ 2015-2019 and DirectX.
// - dotNet35 to dotNet472, XNA: not run ("mono"). Wine Mono runs .NET Framework programs (tools/stage-wine-mono.py);
//   Microsoft's .NET Framework doesn't install beside it, and XNA's package asks for the .NET Framework's registry
//   keys, which the prefix doesn't have (Wine Mono's support folder, which writes them, is left out).
// - dotNetCore318, dotNetDesktopRuntime60/70/90 (and _x64): run. Wine Mono is only the .NET Framework.
// - PHYSX*, openAL: run. Wine has neither PhysX nor an OpenAL32.dll.
// - ISI (GOG's script interpreter): not run ("native"): OrbisDesk runs the install scripts itself (gog_install.cpp).
// - anything else (QuickTime, Adobe AIR, Foxit, a new ID): not run ("unknown"), logged.
// A package the list itself skips (gog/dependencies.h: missing, no_program, refused) is shown with that reason.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "gog_install.h"

namespace orbisdesk::gog {

// Beside the game: what steam-open runs (written by Play) and what came of it (written by steam-open).
constexpr char kRedistPlanName[] = ".orbisdesk-gog-redist.plan";
constexpr char kRedistDoneName[] = ".orbisdesk-gog-redist.done";
constexpr char kRedistPlanHeader[] = "odgog-redist-plan 1";
constexpr char kRedistDoneHeader[] = "odgog-redist-done 1";

struct RedistChoice {
  bool run = false;
  std::string reason;     // when not run: builtin, mono, native or unknown
  std::string arguments;  // when run: the switches it runs with
};
// What OrbisDesk does with the package `id` (GOG's dependency ID, any case) whose GOG switches are `gog_arguments`.
RedistChoice ChooseRedist(const std::string& id, const std::string& gog_arguments);

struct RedistStep {
  std::string id;
  std::string program;    // game-relative, '/' separators (empty when the list skipped it)
  std::string arguments;  // what it runs with
  bool run = false;
  std::string reason;     // when not run: ChooseRedist's, or the list's (missing, no_program, refused)
};
// The record's packages, in its order, each with what Play does with it.
std::vector<RedistStep> PlanRedists(const InstallRecord& record);

// One package's outcome in the prefix, as steam-open writes it: installed (exit code 0, 3010 or 1641), already (1638,
// 5100: that or a newer version is there), failed (any other code), timeout (stopped after kRedistTimeoutSeconds),
// not-started (CreateProcess failed: the code is its error) or busy (1618: another install ran; tried again at the
// next Play).
constexpr unsigned kRedistTimeoutSeconds = 600;
struct RedistResult {
  std::string result;
  std::uint32_t code = 0;
};
bool RedistResultFinal(const RedistResult& result);  // all but busy
bool RedistResultOk(const RedistResult& result);     // installed or already

struct RedistDone {
  std::string prefix_id;                       // the Wine prefix's seed ID (RegistrySeedPrefixId) they ran in
  std::map<std::string, RedistResult> results;  // by ID; a later line wins
};
std::optional<RedistDone> DecodeRedistDone(const std::string& text);
std::optional<RedistDone> ReadRedistDone(const std::string& root);

// The steps to run now in the prefix `prefix_id` (empty while it has none yet): those that run and have no final
// result there.
std::vector<RedistStep> PendingRedists(const std::vector<RedistStep>& steps, const std::optional<RedistDone>& done,
                                       const std::string& prefix_id);

// The file steam-open runs, kRedistPlanHeader then one line per step:
//   run<TAB><id><TAB><program, Windows path><TAB><command line><TAB><folder>
// `windows_root` is the game's folder as Windows sees it ("D:\GOG Games\1207658924"). A Windows Installer package runs
// through msiexec /i. A step with a tab or a line break in it is left out.
std::string RedistPlanText(const std::vector<RedistStep>& pending, const std::string& windows_root);
bool WriteRedistPlan(const std::string& root, const std::string& text);

// For the game's page: "2 installed  ·  4 not needed" (empty when the build names none).
std::string RedistSummary(const std::vector<RedistStep>& steps, const std::optional<RedistDone>& done,
                          const std::string& prefix_id);

}  // namespace orbisdesk::gog
