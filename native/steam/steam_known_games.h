// SPDX-License-Identifier: GPL-3.0-or-later
// Per-game defaults that a game's own Steam data does not say, validated on the console. A game in a list gets
// the value when nobody chose otherwise; the user's own choice (Triangle's launch mode, EXECUTABLE) always wins.
// Add a game with the run that showed the value is needed.
#ifndef ORBISDESK_STEAM_KNOWN_GAMES_H
#define ORBISDESK_STEAM_KNOWN_GAMES_H

#include <cstdint>
#include <cstring>

namespace orbisdesk {

// The launch mode a game is recommended and starts in when nobody chose one, in place of the one its install
// record suggests (steam_bigpicture.inc.cpp RecommendedLaunchMode and DefaultLaunchMode). The mode is one of
// kModeNames: "direct", "api", "coldclient", "compat" or "online".
struct KnownLaunchMode {
  std::uint32_t app;
  const char* mode;
};
inline constexpr KnownLaunchMode kKnownLaunchModes[] = {
    // The Elder Scrolls V: Skyrim Special Edition. SkyrimSE.exe has SteamStub and asks Steam for Valve's signed
    // ownership ticket: ColdClient's steamclient was refused (exit 51, W303 run-0228/run-0244); Online ran (run-0248).
    {489830, "online"},
};

// The program Play starts when nobody chose one with EXECUTABLE, in place of Steam's first entry: written as the
// game's chosen executable (steam_shortcut.h kLaunchOverrideFile) by a new install, so EXECUTABLE shows it and
// USE STEAM'S goes back to Steam's entry for good. Game-relative, '/' separators.
struct KnownExecutable {
  std::uint32_t app;
  const char* program;
};
inline constexpr KnownExecutable kKnownExecutables[] = {
    // Skyrim SE: Steam's entry is SkyrimSELauncher.exe, which has no relocations, so it runs alone (base_taken64):
    // the title restarts and Online's Valve client host goes with it (SkyrimSE.exe then exited 53, run-0246). The
    // launcher writes SkyrimPrefs.ini from its quality presets (Low.ini...), which the game reads.
    {489830, "SkyrimSE.exe"},
};

// A settings file written in the Wine user's Documents when it is not there, at install and before each Play (the
// game itself writes one with its own defaults the first time it starts without it): what the game's launcher would
// write. The game's default file, then a preset it ships, then `lines`, each key replacing the one before it
// (steam_install.cpp WriteKnownSettings). It goes in before installscript.vdf's Copy Folders, which never replaces a
// file.
struct KnownSettings {
  std::uint32_t app;
  const char* base;    // game-relative: the game's default settings file
  const char* preset;  // game-relative: a quality preset the game ships, on top
  const char* target;  // below Documents, '/' separators
  const char* lines;   // INI text on top of both: "[Section]\nkey=value\n"
};
inline constexpr KnownSettings kKnownSettings[] = {
    // Skyrim SE: its launcher's Low preset at 1280x720, borderless full screen, as its launcher wrote it on the console
    // (run-0237); the game ran with it, with sound, in run-0248. Started without the launcher, the game writes its own
    // SkyrimPrefs.ini: 1920x1080, windowed (06.10, run-0253).
    {489830, "Skyrim/SkyrimPrefs.ini", "Low.ini", "My Games/Skyrim Special Edition/SkyrimPrefs.ini",
     "[Display]\nbFull Screen=1\nbBorderless=1\niSize W=1280\niSize H=720\n"},
};

// Arguments added to Steam's launch entry when nobody chose an executable with EXECUTABLE (whose own arguments
// replace Steam's). Each is added only when Steam's entry doesn't already have it.
struct KnownArguments {
  std::uint32_t app;
  const char* arguments;
};
inline constexpr KnownArguments kKnownArguments[] = {
    // Black Mesa. Its Qt menu (BlackMesaUI.dll, ANGLE on Direct3D 11) reaches the Direct3D 9 game through a shared
    // texture, which DXVK can't make here ("Failed to create shared resource: VK_KHR_EXTERNAL_MEMORY_WIN32 not
    // supported"), so the menu showed no text or buttons (06.64, run 0436). bms.exe's -oldgameui starts Source's own
    // menu, drawn by the engine, which showed (run 0437).
    {362890, "-oldgameui"},
};

inline const char* KnownArgumentsFor(std::uint32_t app) {
  for (const auto& known : kKnownArguments)
    if (known.app == app) return known.arguments;
  return nullptr;
}

inline const KnownSettings* KnownSettingsFor(std::uint32_t app) {
  for (const auto& known : kKnownSettings)
    if (known.app == app) return &known;
  return nullptr;
}

inline const char* KnownLaunchModeName(std::uint32_t app) {
  for (const auto& known : kKnownLaunchModes)
    if (known.app == app) return known.mode;
  return nullptr;
}

inline const char* KnownExecutableProgram(std::uint32_t app) {
  for (const auto& known : kKnownExecutables)
    if (known.app == app) return known.program;
  return nullptr;
}

}  // namespace orbisdesk

#endif
