// SPDX-License-Identifier: GPL-3.0-or-later
// Non-Steam games in Big Picture (docs/STEAM_BIG_PICTURE.md, 2026-11-25): Windows games already on the console
// that Steam didn't install, kept in OrbisDesk's own list and started with Play like a Steam game. This file
// holds what needs no screen: the saved list, the ids, Windows <-> console paths, an exe's kind and name,
// a shortcut's target, the search for games on the console, folder listings and the store search for a cover.
// Nothing here is sent to the Steam account. Logs carry counts only, never a game, a path or a name.
#pragma once

#include <cstdint>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace orbisdesk {

struct NonSteamGame {
  std::uint32_t id = 0;   // NonSteamId(program)
  std::string name;
  std::string program;    // Windows path of the exe
  std::string folder;     // Windows path it starts in
  std::string options;    // launch options
  std::string cover;      // "store:<app>", "file", "plain", "" (none chosen yet)
  std::uint64_t added = 0;  // unix seconds
  bool named = false;     // the user typed the name: the cover search looks for it alone
};

// Ids with the top bit set: never a Steam app id, so covers, favorites and played lists can't collide.
std::uint32_t NonSteamId(const std::string& program);
inline bool IsNonSteamId(std::uint32_t id) { return (id & 0x80000000u) != 0; }

// The list (0600, written to a temporary file and renamed). A missing file is an empty list.
std::vector<NonSteamGame> LoadNonSteamGames(const std::string& path);
bool SaveNonSteamGames(const std::string& path, const std::vector<NonSteamGame>& games);

// Where the console keeps what Windows sees: C: the Wine prefix's drive_c, Z: /data, D: to K: the USB drives.
struct NonSteamRoots {
  std::string drive_c;            // "/data/wine-prefix/drive_c"
  std::string z;                  // "/data"
  std::vector<std::string> usb;   // "/mnt/usb0" ... "/mnt/usb7" (D: ...)
};
NonSteamRoots& Roots();           // the console's by default; the host test sets its own
std::string WindowsToUnix(const std::string& windows);  // "" when no drive maps it
std::string UnixToWindows(const std::string& unix_path);
// the folder part of a Windows path ("C:\Games\X\x.exe" -> "C:\Games\X")
std::string WindowsFolder(const std::string& windows);
std::string WindowsBasename(const std::string& windows);

// An exe's machine and the name it carries (ProductName, else FileDescription, from its version resource).
struct ExeInfo {
  bool pe = false;
  std::string arch;     // "x86", "x64", "other"
  std::string product;  // UTF-8, "" when none
  std::string version;  // FileVersion, else ProductVersion ("9.0.30729.6161"), "" when none
};
ExeInfo ReadExeInfo(const std::string& unix_path);

// A .lnk's target ([MS-SHLLINK]: LinkInfo's local base path, else the relative path), arguments and folder.
struct LinkTarget {
  bool ok = false;
  std::string target, arguments, folder;  // Windows paths as the link has them
};
LinkTarget ReadLink(const std::string& unix_path);
LinkTarget ParseLink(const std::string& bytes);
// A unix path whose DOS short-name parts (ORBI~G50) are put back as their long names; the path when not found.
std::string LongPath(const std::string& unix_path);

// The redistributable installers in an imported game's folder (steam_nonsteam_redist.h): the game's folder is the
// program's, or the one above its bin/Win64 run (`root` gets it, a console path), and the walk goes four folders
// below it, at most 300 folders, links not followed. Files named like Microsoft's, NVIDIA's, Creative's and Epic's
// installers (vcredist, vc_redist, physx, oalinst, dxsetup, ue4prereqsetup, windowsdesktop-runtime, dotnetfx, ndp,
// xnafx...), as paths in the game's folder with '/' separators, by path, at most 32.
std::vector<std::string> FindRedistInstallers(const std::string& program, std::string* root);

// Setup, uninstall, updater, crash reporter and redistributable programs: never offered as a game.
bool ExcludedProgram(const std::string& file_name);

// The names in a folder (files and folders, without . and ..); empty when it cannot be read.
std::vector<std::string> ListNames(const std::string& unix_dir);

// Games found on the console: Desktop and Start shortcuts first (their target, arguments and folder), then game
// folders found recursively (since 2026-11-29: E:\PC\<group>\<game>\ was missed) up to six folders under
// Program Files, Program Files (x86), C:\Games and each USB drive's top. A folder with an exe of its own is a game
// (an exe in bin, Binaries\Win64... counts for the folder above), one candidate per game. Links are not followed;
// system, Steam and redistributable folders (Redistributables, _CommonRedist, DirectX, vcredist, __MACOSX...) are
// skipped; the walk stops after 6000 folders or 25 seconds. Programs listed in `known` (lower-case Windows paths),
// another exe in the folder of one of them, and anything under `skip_unix` (Steam games' folders) are left out.
struct Candidate {
  std::string name, program, folder, options, arch;
  bool shortcut = false;
};
// `shortcuts_only` (2026-12-05, games installed from the desktop: docs/DISC_IMAGES.md): the shortcuts alone, no folder walk.
std::vector<Candidate> FindNonSteamGames(const std::set<std::string>& known, const std::vector<std::string>& skip_unix,
                                         bool shortcuts_only = false);
// folders the last FindNonSteamGames looked at (for its log line)
int LastSearchFolders();

// Images in the game's folder (the program's, or the one above its bin/Win64 run) and up to two folders below it,
// whose file name contains "cover" in any case (cover.jpg, GameCover.png): .jpg, .jpeg, .png. Console paths, an
// exact "cover.*" first, then the shallower ones, at most four.
std::vector<std::string> FindLocalCovers(const std::string& program);

// A folder for the browser: sub-folders, then files whose extension is in `extensions` (".exe" or ".jpg"...),
// both by name; hidden names left out.
struct FolderEntry {
  std::string name;
  bool folder = false;
  std::uint64_t bytes = 0;
};
bool ListFolder(const std::string& unix_path, const std::vector<std::string>& extensions, std::vector<FolderEntry>* out);

// Steam's public store search (no account, no key), for a cover by name: apps only, best first.
std::string StoreSearchUrl(const std::string& name);
std::vector<std::pair<std::uint32_t, std::string>> ParseStoreSearch(const std::string& body);
// The same search on api.steampowered.com (IStoreQueryService/SearchSuggestions), the host the covers already
// reach: app ids, best first.
std::string StoreSuggestUrl(const std::string& name);
std::vector<std::uint32_t> ParseStoreSuggest(const std::string& body);
// What to search the store for, best first: the name without trademark signs, bracketed parts and edition
// words, the part before a subtitle, then the program's folder (hardware 2026-11-25: a game named with an
// edition the store doesn't carry matched nothing). At most five, no repeats. `named`: the user typed the name,
// so the terms come from it alone, the program's folder left out (it is what the user corrected).
std::vector<std::string> StoreSearchTerms(const std::string& name, const std::string& program, bool named = false);
// Whether `found` (a store's or an article's name) is the game called `name` (hardware 2026-11-26: "Need for Speed
// Underground 2", not on Steam, took the cover of another game's DLC). Words compared without case, signs or
// punctuation, II..X read as numbers, "the a an of and" ignored. The sequel numbers (1..99) are the same, and
// either the words are the same but for edition words and years, or `found` is `name`'s title without the
// subtitle after its last " - " or ":" and adds only edition words or years. The app type is checked elsewhere
// (Covers::StoreArt::type).
bool StoreNameMatches(const std::string& name, const std::string& found);
// The game's name, else (when the user didn't type the name) the program's folder as StoreSearchTerms takes it.
bool CoverNameMatches(const std::string& name, const std::string& program, bool named, const std::string& found);

// English Wikipedia's article image for a single video game, by the open MediaWiki API (no key; PCGamingWiki
// answers automated clients with a Cloudflare challenge); offered beside Steam's store since 2026-11-29. For each
// of WikipediaTerms, first the term's own article: WikipediaTitleUrl asks for "<term>" and "<term> (video game)"
// with redirects followed ("GTA IV" -> Grand Theft Auto IV, "Portal" -> Portal (video game)); then the search
// (WikipediaSearchUrl). An article counts when it is not a disambiguation page, its short description names one
// video game (not a franchise, series, list, person or company) and it is the asked title (or a redirect from it)
// or its title, without a bracketed part, is the game's by CoverNameMatches or the term's. Only https images on
// upload.wikimedia.org: the 600-pixel thumbnail (a PNG even for an SVG), else the original. Best first.
struct WikiCover {
  std::string title;
  std::string image;  // the image's URL
  int width = 0, height = 0;
};
// StoreSearchTerms plus the forms Wikipedia's titles take: " - " as ": ", words run together split
// ("VirtuaFighter3" -> "Virtua Fighter 3"), a few short names spelled out ("GTAIV" -> "Grand Theft Auto IV").
// At most six.
std::vector<std::string> WikipediaTerms(const std::string& name, const std::string& program, bool named);
std::string WikipediaTitleUrl(const std::string& term);
std::string WikipediaSearchUrl(const std::string& term);
// `term`: the term the reply is for ("" for none: then only the name check counts)
std::vector<WikiCover> ParseWikipediaCovers(const std::string& body, const std::string& name, const std::string& program,
                                            bool named, const std::string& term = "");
// Wikimedia asks automated clients to name themselves
constexpr char kWikimediaUserAgent[] = "OrbisDesk/1.0 (PlayStation 4 homebrew; non-Steam game covers)";

// A set of programs (lower-case Windows paths), one per line (0600, written to a temporary file and renamed): the
// ones the user removed from the library, which a shortcut doesn't add again. A missing file is an empty set.
std::set<std::string> LoadProgramSet(const std::string& path);
bool SaveProgramSet(const std::string& path, const std::set<std::string>& programs);

// a name that has no characters the list or the screens can't carry (tabs, line breaks, the UI's marks)
std::string CleanName(const std::string& name);
std::string LowerAscii(std::string text);

}  // namespace orbisdesk
