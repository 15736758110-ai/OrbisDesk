// SPDX-License-Identifier: GPL-3.0-or-later
// S5: a shortcut to an installed game in OrbisDesk's Explorer (docs/STEAM_S5.md).
// OrbisDesk's Wine prefix is /data/wine-prefix and its Z: drive is /data (platform/ps4/pw_wine_fs.c),
// so a game in /data/orbisdesk/steam-games/<app>/ is Z:\orbisdesk\steam-games\<app>\ to its guests.
// Explorer shows the .lnk files of the Desktop folder and of the Start menu as launchers (W168, W169,
// W045); a .lnk dropped there needs no change to OrbisDesk. The .lnk format is the one
// tools/make-start-menu.py writes: [MS-SHLLINK] with a LinkInfo local base path, description, working
// folder, arguments and icon.
#pragma once

#include <string>

#include "steam_install.h"

namespace orbisdesk {

struct ShortcutResult {
  bool prefix = false;  // OrbisDesk's prefix exists on this console
  std::string desktop;  // the .lnk written to the Desktop (empty: none)
  std::string start;    // the .lnk written to the Start menu's Programs/Steam (empty: none)
  std::string skipped;  // why none was written
  std::string language_arguments;  // what was added to the entry's arguments for the language, if anything
  bool failed = false;
  bool launcher = false;  // a SteamStub game's: steam-open.exe --play <app> (kLauncherImage)
};

// A SteamStub game's shortcut starts C:\orbis\steam-open.exe --play <app> (native/steam/orbis_steam_open.c), which
// runs the launch plan the Steam client keeps for the game (Z:\orbisdesk\steam\launch\<app>.plan): what Play would
// start, the game or gbe_fork's ColdClient loader, decided when the plan is written.
constexpr char kLauncherImage[] = "C:\\orbis\\steam-open.exe";
constexpr char kLauncherFolder[] = "C:\\orbis";
std::string LauncherArguments(std::uint32_t app);

// Source engine games (an engine DLL in bin/ beside the executable) take their interface language from
// `-language <name>` on the command line; without it they follow Steam's. Steam isn't running inside
// OrbisDesk, so a game installed in another language than English gets it on its shortcut: W292's
// Portal 2, installed in Spanish with gbe_fork on, still started in English. Empty for English, for
// other games, and when Steam's entry already has -language.
std::string SourceLanguageArguments(const std::string& root, const Launch& launch, const std::string& language);

// The Windows path of a file of an installed game, as OrbisDesk's guests see it.
std::string GameWindowsPath(std::uint32_t app, const std::string& relative);

// The launch entry a game's shortcut starts: the first one present, a PE and without SteamStub, whose
// Windows paths are ASCII (a .lnk's LinkInfo path is ANSI). Big Picture's Play starts the same entry the same
// way: image, arguments (with SourceLanguageArguments) and working folder.
struct LaunchEntry {
  bool ok = false;
  std::size_t index = 0;
  std::string image;      // Windows path of the executable
  std::string arguments;  // Steam's arguments plus the language's
  std::string directory;  // Windows path of the working folder
  std::string language_arguments;
  std::string skipped;    // why there is none: "steamstub", "non-ASCII path", "no usable launch entry"
  bool chosen = false;    // the user's executable (LaunchOverride), not one of Steam's entries
  bool chosen_missing = false;  // the user chose one that is gone: Steam's entry is used meanwhile
  std::string environment;  // NAME=VALUE pairs, tab-separated, for the started program only (platform/ps4/pw_shell_open.h)
};

// The executable the user chose for an installed Steam game on its Big Picture page (2026-11-29: GTA IV's Steam
// entry is Rockstar's launcher, PlayGTAIV.exe, and the user starts GTAIV.exe), the way a non-Steam game's is
// edited: the program, the folder it starts in and its launch options. Kept in the game's folder
// (kLaunchOverrideFile), game-relative with '/' separators, so it moves with the game and outlives restarts, library
// refreshes and Verify; uninstalling removes it with the folder. ChooseLaunchEntry uses it in place of Steam's entries,
// so Play, the launch plan (steam-open --play, steam://run), ColdClient and the shortcuts all start it.
constexpr char kLaunchOverrideFile[] = ".orbisdesk-launch-exe.txt";
struct LaunchOverride {
  bool set = false;
  std::string program;    // game-relative, '/' separators
  std::string folder;     // game-relative; empty: the program's folder
  std::string arguments;  // used as they are, Steam's and the language's left out
};
LaunchOverride ReadLaunchOverride(const std::string& root);
// `override.set` false removes the file (Steam's entry again)
bool WriteLaunchOverride(const std::string& root, const LaunchOverride& override);
// allow_steamstub: a SteamStub entry is usable too (Big Picture's full emulation, which starts it through
// gbe_fork's ColdClient loader; the shortcut never does)
LaunchEntry ChooseLaunchEntry(const std::vector<Launch>& launches, const std::vector<LaunchCheck>& checks,
                              const std::string& root, const std::string& language, bool allow_steamstub = false);

// What a game's desktop shortcut starts (WriteGameShortcuts): its first usable launch entry, or steam-open.exe
// --play <app> (kLauncherImage) for a SteamStub game or one started through the launcher; *launcher says which.
// icon (when not null): the game's own entry, for the launcher's icon. PS4 Home-screen tiles start the same thing.
LaunchEntry ShortcutLaunchEntry(std::uint32_t app, const std::vector<Launch>& launches,
                                const std::vector<LaunchCheck>& checks, const std::string& root,
                                const std::string& language, bool through_launcher, LaunchEntry* icon, bool* launcher);

// Writes the shortcuts of the first usable launch entry of an installed game (present, a PE, no
// SteamStub); when every entry has SteamStub, the launcher's (ShortcutResult::launcher). `name` is the game's name, for the file and the description. `root`: the game's folder;
// `language`: its installed content language (SourceLanguageArguments).
// through_launcher: the game's launch mode starts it through gbe_fork's ColdClient loader (Big Picture's launch
// modes), so its shortcut is the launcher's whatever SteamStub says.
ShortcutResult WriteGameShortcuts(std::uint32_t app, const std::string& name, const InstallResult& result,
                                  const std::string& root, const std::string& language, const std::string& previous_root = "",
                                  bool through_launcher = false);

// Removes the game's shortcuts WriteGameShortcuts made (an uninstall). A .lnk of the same name that
// doesn't point into this game's folder is the user's own and stays. Each state is "removed",
// "absent", "not_ours", "unreadable" or "failed".
struct ShortcutRemoval {
  bool prefix = false;
  std::string desktop, start;
  int error = 0;  // errno of the first failure
};
ShortcutRemoval RemoveGameShortcuts(std::uint32_t app, const std::string& name);

// An Epic or GOG game's shortcuts (2026-12-17): C:\orbis\steam-open.exe --store <app> (StoreArguments), which hands
// the start to the title's Steam client, so the game starts as its page's PLAY starts it (Epic's sign-in, GOG's
// registry seed and redistributables, the program chosen with EXECUTABLE). One on the Desktop and one in
// Start » Programs » `folder` ("Epic Games", "GOG"). `icon`: the game's program (Windows path), for the icon; may be "".
std::string StoreArguments(std::uint32_t app);
ShortcutResult WriteStoreShortcuts(std::uint32_t app, const std::string& name, const std::string& folder,
                                   const std::string& icon);
// Removes them (an uninstall): a .lnk of that name that isn't steam-open --store <app> is the user's own and stays.
ShortcutRemoval RemoveStoreShortcuts(std::uint32_t app, const std::string& name, const std::string& folder);

// The .lnk bytes, for a test.
std::string ShortcutBytes(const std::string& target, const std::string& description, const std::string& arguments,
                          const std::string& working_dir, const std::string& icon = "");

}  // namespace orbisdesk
