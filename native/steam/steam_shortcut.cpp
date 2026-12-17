// SPDX-License-Identifier: GPL-3.0-or-later
// S5's game shortcuts (steam_shortcut.h).
#include "steam_shortcut.h"
#include "steam_storage.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cctype>
#include <cstdint>
#include <string>

namespace orbisdesk {
namespace {

#ifdef STEAM_HOST
// a host run writes into a folder of its own, laid out as the prefix
constexpr char kPrefix[] = "wine-prefix";
#else
constexpr char kPrefix[] = "/data/wine-prefix";
#endif
constexpr char kDesktop[] = "/drive_c/users/orbis/Desktop";
constexpr char kStartMenu[] = "/drive_c/ProgramData/Microsoft/Windows/Start Menu/Programs/Steam";

// [MS-SHLLINK]: the link CLSID and the LinkFlags make-start-menu.py sets
constexpr unsigned char kLinkClsid[16] = {0x01, 0x14, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00,
                                          0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46};
enum : std::uint32_t {
  kHasLinkInfo = 0x2, kHasName = 0x4, kHasWorkingDir = 0x10, kHasArguments = 0x20, kHasIconLocation = 0x40,
  kIsUnicode = 0x80
};

void Put16(std::string& out, std::uint32_t value) {
  out.push_back(static_cast<char>(value & 0xff));
  out.push_back(static_cast<char>((value >> 8) & 0xff));
}
void Put32(std::string& out, std::uint32_t value) {
  for (int i = 0; i < 4; ++i) out.push_back(static_cast<char>((value >> (8 * i)) & 0xff));
}

// UTF-8 to UTF-16LE code units; an invalid byte becomes U+FFFD.
std::u16string Utf16(const std::string& text) {
  std::u16string out;
  for (std::size_t i = 0; i < text.size();) {
    const auto c = static_cast<unsigned char>(text[i]);
    std::uint32_t code = 0xfffd;
    std::size_t length = 1;
    if (c < 0x80) code = c;
    else if ((c & 0xe0) == 0xc0 && i + 1 < text.size()) code = (c & 0x1f) << 6 | (text[i + 1] & 0x3f), length = 2;
    else if ((c & 0xf0) == 0xe0 && i + 2 < text.size())
      code = (c & 0x0f) << 12 | (text[i + 1] & 0x3f) << 6 | (text[i + 2] & 0x3f), length = 3;
    else if ((c & 0xf8) == 0xf0 && i + 3 < text.size())
      code = (c & 0x07) << 18 | (text[i + 1] & 0x3f) << 12 | (text[i + 2] & 0x3f) << 6 | (text[i + 3] & 0x3f), length = 4;
    i += length;
    if (code >= 0x10000) {
      code -= 0x10000;
      out.push_back(static_cast<char16_t>(0xd800 | (code >> 10)));
      out.push_back(static_cast<char16_t>(0xdc00 | (code & 0x3ff)));
    } else {
      out.push_back(static_cast<char16_t>(code));
    }
  }
  return out;
}

// StringData: a count of UTF-16 code units, then the units
void PutString(std::string& out, const std::string& text) {
  const auto units = Utf16(text);
  Put16(out, static_cast<std::uint32_t>(units.size()));
  for (const auto unit : units) Put16(out, unit);
}

bool Ascii(const std::string& text) {
  for (const unsigned char c : text)
    if (c < 0x20 || c > 0x7e) return false;
  return true;
}

// The game's name as a file name: no Windows-reserved characters or controls, at most 80 bytes.
std::string FileName(const std::string& name, std::uint32_t app) {
  std::string out;
  for (const unsigned char c : name) {
    if (c < 0x20 || c == 0x7f || std::string("\\/:*?\"<>|").find(static_cast<char>(c)) != std::string::npos) out += ' ';
    else out += static_cast<char>(c);
  }
  while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
  while (!out.empty() && out.front() == ' ') out.erase(out.begin());
  if (out.size() > 80) {
    out.resize(80);
    while (!out.empty() && (static_cast<unsigned char>(out.back()) & 0xc0) == 0x80) out.pop_back();  // a cut UTF-8 tail
    if (!out.empty() && static_cast<unsigned char>(out.back()) >= 0xc0) out.pop_back();
  }
  return out.empty() ? "Steam " + std::to_string(app) : out;
}

bool MakeFolders(const std::string& path) {
  for (std::size_t slash = path.find('/', 1); slash != std::string::npos; slash = path.find('/', slash + 1)) {
    const std::string dir = path.substr(0, slash);
    if (mkdir(dir.c_str(), 0777) && errno != EEXIST) return false;
  }
  return true;
}

bool Write(const std::string& path, const std::string& bytes) {
  if (!MakeFolders(path)) return false;
  const std::string temporary = path + ".tmp";
  const int fd = open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0) return false;
  const bool ok = write(fd, bytes.data(), bytes.size()) == static_cast<ssize_t>(bytes.size()) && fsync(fd) == 0;
  close(fd);
  if (!ok || rename(temporary.c_str(), path.c_str())) {
    unlink(temporary.c_str());
    return false;
  }
  return true;
}

}  // namespace

std::string LauncherArguments(std::uint32_t app) { return "--play " + std::to_string(app); }

std::string GameWindowsPath(std::uint32_t app, const std::string& relative) {
  return StorageWindowsPath(FindGameRoot(app),relative);
}

std::string ShortcutBytes(const std::string& target, const std::string& description, const std::string& arguments,
                          const std::string& working_dir, const std::string& icon) {
  const std::uint32_t flags = kHasLinkInfo | kHasName | kHasWorkingDir | kHasIconLocation | kIsUnicode |
                              (arguments.empty() ? 0 : kHasArguments);
  std::string out;
  Put32(out, 0x4c);
  out.append(reinterpret_cast<const char*>(kLinkClsid), sizeof(kLinkClsid));
  Put32(out, flags);
  Put32(out, 0x20);              // FILE_ATTRIBUTE_ARCHIVE
  out.append(24, '\0');          // creation, access and write times
  Put32(out, 0);                 // file size
  Put32(out, 0);                 // icon index
  Put32(out, 1);                 // SW_SHOWNORMAL
  Put16(out, 0);                 // hot key
  Put16(out, 0);                 // reserved
  Put32(out, 0);
  Put32(out, 0);
  // LinkInfo with VolumeIDAndLocalBasePath: a fixed-disk volume and the ANSI target
  std::string volume;
  Put32(volume, 17);  // VolumeIDSize
  Put32(volume, 3);   // DRIVE_FIXED
  Put32(volume, 0);   // serial
  Put32(volume, 16);  // label offset
  volume.push_back('\0');
  const std::string base = target + '\0', suffix(1, '\0');
  const std::uint32_t header = 0x1c, volume_at = header, base_at = volume_at + static_cast<std::uint32_t>(volume.size()),
                      suffix_at = base_at + static_cast<std::uint32_t>(base.size()),
                      size = suffix_at + static_cast<std::uint32_t>(suffix.size());
  Put32(out, size);
  Put32(out, header);
  Put32(out, 1);  // VolumeIDAndLocalBasePath
  Put32(out, volume_at);
  Put32(out, base_at);
  Put32(out, 0);  // no network relative link
  Put32(out, suffix_at);
  out += volume + base + suffix;
  PutString(out, description);
  PutString(out, working_dir);
  if (!arguments.empty()) PutString(out, arguments);
  PutString(out, icon.empty() ? target : icon);  // icon 0 of the program, or of the one given
  Put32(out, 0);           // terminal extra-data block
  return out;
}

std::string SourceLanguageArguments(const std::string& root, const Launch& launch, const std::string& language) {
  if (language.empty() || language == "english") return "";
  if (launch.arguments.find("-language") != std::string::npos) return "";  // Steam's own entry chose one
  const auto slash = launch.executable.rfind('/');
  const std::string folder = slash == std::string::npos ? std::string() : launch.executable.substr(0, slash + 1);
  if (!PathExists(root + "/" + folder + "bin/engine.dll")) return "";
  return "-language " + language;
}

LaunchEntry ShortcutLaunchEntry(std::uint32_t app, const std::vector<Launch>& launches,
                                const std::vector<LaunchCheck>& checks, const std::string& root,
                                const std::string& language, bool through_launcher, LaunchEntry* icon, bool* launcher) {
  LaunchEntry entry = ChooseLaunchEntry(launches, checks, root, language, through_launcher);
  LaunchEntry own;
  *launcher = false;
  // A SteamStub game: the shortcut starts it the way Play does (steam-open.exe --play, which runs the launch plan
  // Big Picture keeps for it: the game, or gbe_fork's ColdClient loader), with the game's own icon
  if (through_launcher ? entry.ok : !entry.ok && entry.skipped == "steamstub") {
    own = ChooseLaunchEntry(launches, checks, root, language, true);
    if (own.ok) {
      entry = own;
      entry.image = kLauncherImage;
      entry.arguments = LauncherArguments(app);
      entry.directory = kLauncherFolder;
      entry.language_arguments.clear();
      *launcher = true;
    }
  }
  if (icon) *icon = own;
  return entry;
}

ShortcutResult WriteGameShortcuts(std::uint32_t app, const std::string& name, const InstallResult& result,
                                  const std::string& root, const std::string& language, const std::string& previous_root,
                                  bool through_launcher) {
  ShortcutResult shortcut;
  const std::string prefix = kPrefix;
  shortcut.prefix = PathExists(prefix + "/drive_c");
  if (!shortcut.prefix) {
    shortcut.skipped = "no OrbisDesk prefix";
    return shortcut;
  }
  LaunchEntry icon;
  LaunchEntry entry = ShortcutLaunchEntry(app, result.launches, result.checks, root, language, through_launcher, &icon,
                                          &shortcut.launcher);
  if (entry.ok) {
    const std::string& target = entry.image;
    const std::string& folder = entry.directory;
    const std::string file = FileName(name, app) + ".lnk";
    const std::string& arguments = entry.arguments;
    shortcut.language_arguments = entry.language_arguments;
    const std::string bytes = ShortcutBytes(target, name, arguments, folder, shortcut.launcher ? icon.image : "");
    const auto update=[&](const std::string& where){
      if(!previous_root.empty()){
        const int old=open(where.c_str(),O_RDONLY|O_NOFOLLOW);
        if(old>=0){std::string content;char block[4096];ssize_t n;
          while((n=read(old,block,sizeof(block)))>0&&content.size()<(1u<<20))content.append(block,static_cast<std::size_t>(n));
          close(old);if(n<0){shortcut.failed=true;return false;}
          const auto before=StorageWindowsPath(previous_root,"")+"\\",after=StorageWindowsPath(root,"")+"\\";
          // the launcher's names no folder of the game in ANSI: its --play <app> (UTF-16) says it is this game's
          std::string play;PutString(play,LauncherArguments(app));play.erase(0,2);
          const bool launcher_ours=shortcut.launcher&&content.find(play)!=std::string::npos;
          if(content.find(before)==std::string::npos&&content.find(after)==std::string::npos&&!launcher_ours)return false;
        }else if(errno!=ENOENT){shortcut.failed=true;return false;}
      }
      if(Write(where,bytes))return true;shortcut.failed=true;return false;
    };
    if (update(prefix + kDesktop + "/" + file)) shortcut.desktop = file;
    if (update(prefix + kStartMenu + "/" + file)) shortcut.start = file;
    if (shortcut.desktop.empty() && shortcut.start.empty()) shortcut.skipped = "write failed errno=" + std::to_string(errno);
    else shortcut.skipped.clear();
    return shortcut;
  }
  shortcut.skipped = entry.skipped;
  return shortcut;
}

namespace {
// a value the override file keeps on one line
std::string OneLine(const std::string& text) {
  std::string out;
  for (const char c : text) out += (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) ? ' ' : c;
  return out;
}
std::string GameRelative(std::string path) {
  for (auto& c : path)
    if (c == '\\') c = '/';
  while (!path.empty() && path.front() == '/') path.erase(path.begin());
  while (!path.empty() && path.back() == '/') path.pop_back();
  return path;
}
bool Escapes(const std::string& relative) {  // ".." anywhere: never outside the game's folder
  return relative == ".." || relative.rfind("../", 0) == 0 || relative.find("/../") != std::string::npos ||
         (relative.size() >= 3 && relative.compare(relative.size() - 3, 3, "/..") == 0);
}
}  // namespace

LaunchOverride ReadLaunchOverride(const std::string& root) {
  LaunchOverride override;
  const int fd = open((root + "/" + kLaunchOverrideFile).c_str(), O_RDONLY);
  if (fd < 0) return override;
  std::string text;
  char buffer[4096];
  ssize_t got;
  while (text.size() < 65536 && (got = read(fd, buffer, sizeof(buffer))) > 0) text.append(buffer, static_cast<std::size_t>(got));
  close(fd);
  std::size_t start = 0;
  while (start < text.size()) {
    auto end = text.find('\n', start);
    if (end == std::string::npos) end = text.size();
    std::string line = text.substr(start, end - start);
    start = end + 1;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const auto eq = line.find('=');
    if (eq == std::string::npos) continue;
    const std::string key = line.substr(0, eq), value = line.substr(eq + 1);
    if (key == "program") override.program = GameRelative(value);
    else if (key == "folder") override.folder = GameRelative(value);
    else if (key == "arguments") override.arguments = value;
  }
  override.set = !override.program.empty() && !Escapes(override.program) && !Escapes(override.folder);
  if (!override.set) override = LaunchOverride{};
  return override;
}

bool WriteLaunchOverride(const std::string& root, const LaunchOverride& override) {
  const std::string path = root + "/" + kLaunchOverrideFile;
  if (!override.set) return unlink(path.c_str()) == 0 || errno == ENOENT;
  const std::string program = GameRelative(override.program), folder = GameRelative(override.folder);
  if (program.empty() || Escapes(program) || Escapes(folder)) return false;
  return Write(path, "# OrbisDesk: the executable Big Picture starts for this game, game-relative\nprogram=" + OneLine(program) +
                         "\nfolder=" + OneLine(folder) + "\narguments=" + OneLine(override.arguments) + "\n");
}

LaunchEntry ChooseLaunchEntry(const std::vector<Launch>& launches, const std::vector<LaunchCheck>& checks,
                              const std::string& root, const std::string& language, bool allow_steamstub) {
  LaunchEntry entry;
  // the user's executable first (LaunchOverride); when it is gone, Steam's entry, and the page says so
  const auto chosen = ReadLaunchOverride(root);
  if (chosen.set) {
    if (PathExists(root + "/" + chosen.program)) {
      std::size_t index = checks.size();  // the arch and SteamStub of Steam's entry when it is the same exe
      for (std::size_t i = 0; i < launches.size() && i < checks.size(); ++i) {
        std::string a = launches[i].executable, b = chosen.program;
        for (auto* s : {&a, &b})
          for (auto& c : *s) c = static_cast<char>(c == '\\' ? '/' : std::tolower(static_cast<unsigned char>(c)));
        if (a == b) index = i;
      }
      const bool stub = index < checks.size() && checks[index].steamstub;
      // the folder: the one chosen ("." is the game's own), else the program's
      const std::string folder = chosen.folder == "."   ? std::string()
                                 : !chosen.folder.empty() ? chosen.folder
                                 : chosen.program.rfind('/') == std::string::npos
                                     ? std::string()
                                     : chosen.program.substr(0, chosen.program.rfind('/'));
      const std::string target = StorageWindowsPath(root, chosen.program), directory = StorageWindowsPath(root, folder);
      if (stub && !allow_steamstub) {
        entry.skipped = "steamstub";
        entry.chosen = true;
        return entry;
      }
      if (!Ascii(target) || !Ascii(directory)) {
        entry.skipped = "non-ASCII path";
        entry.chosen = true;
        return entry;
      }
      entry.ok = true;
      entry.chosen = true;
      entry.index = index;
      entry.image = target;
      entry.directory = directory;
      Launch launch;
      launch.executable = chosen.program;
      launch.arguments = chosen.arguments;
      entry.arguments = chosen.arguments;
      entry.language_arguments = SourceLanguageArguments(root, launch, language);
      if (!entry.language_arguments.empty())
        entry.arguments += (entry.arguments.empty() ? "" : " ") + entry.language_arguments;
      return entry;
    }
    entry.chosen_missing = true;
  }
  bool steamstub = false;  // an entry was skipped for SteamStub alone
  for (std::size_t i = 0; i < launches.size() && i < checks.size(); ++i) {
    const auto& launch = launches[i];
    const auto& check = checks[i];
    if (check.present && check.pe && check.steamstub) steamstub = true;
    if (!check.present || !check.pe || (check.steamstub && !allow_steamstub)) continue;
    const std::string target = StorageWindowsPath(root, launch.executable);
    const std::string folder = StorageWindowsPath(root, launch.working_dir);
    if (!Ascii(target) || !Ascii(folder)) {
      entry.skipped = "non-ASCII path";  // LinkInfo's local base path is ANSI
      continue;
    }
    entry.ok = true;
    entry.index = i;
    entry.image = target;
    entry.directory = folder;
    entry.arguments = launch.arguments;
    entry.language_arguments = SourceLanguageArguments(root, launch, language);
    if (!entry.language_arguments.empty())
      entry.arguments += (entry.arguments.empty() ? "" : " ") + entry.language_arguments;
    entry.skipped.clear();
    return entry;
  }
  if (entry.skipped.empty()) entry.skipped = steamstub ? "steamstub" : "no usable launch entry";
  return entry;
}

std::string StoreArguments(std::uint32_t app) { return "--store " + std::to_string(app); }

namespace {
constexpr char kStartPrograms[] = "/drive_c/ProgramData/Microsoft/Windows/Start Menu/Programs";
// a Start menu folder name: no path separator or reserved character
std::string StoreFolder(const std::string& folder) {
  std::string out;
  for (const unsigned char c : folder)
    out += (c < 0x20 || c == 0x7f || std::string("\\/:*?\"<>|.").find(static_cast<char>(c)) != std::string::npos)
               ? ' '
               : static_cast<char>(c);
  return out.empty() ? "Games" : out;
}
}  // namespace

ShortcutResult WriteStoreShortcuts(std::uint32_t app, const std::string& name, const std::string& folder,
                                   const std::string& icon) {
  ShortcutResult shortcut;
  const std::string prefix = kPrefix;
  shortcut.prefix = PathExists(prefix + "/drive_c");
  if (!shortcut.prefix) {
    shortcut.skipped = "no OrbisDesk prefix";
    return shortcut;
  }
  shortcut.launcher = true;
  const std::string file = FileName(name, app) + ".lnk";
  const std::string bytes = ShortcutBytes(kLauncherImage, name, StoreArguments(app), kLauncherFolder, icon);
  if (Write(prefix + kDesktop + "/" + file, bytes)) shortcut.desktop = file;
  else shortcut.failed = true;
  if (Write(prefix + kStartPrograms + "/" + StoreFolder(folder) + "/" + file, bytes)) shortcut.start = file;
  else shortcut.failed = true;
  if (shortcut.desktop.empty() && shortcut.start.empty()) shortcut.skipped = "write failed errno=" + std::to_string(errno);
  return shortcut;
}

ShortcutRemoval RemoveStoreShortcuts(std::uint32_t app, const std::string& name, const std::string& folder) {
  ShortcutRemoval removal;
  const std::string prefix = kPrefix;
  removal.prefix = PathExists(prefix + "/drive_c");
  const std::string file = FileName(name, app) + ".lnk";
  std::string store;
  PutString(store, StoreArguments(app));
  store.erase(0, 2);  // without the count: the units alone
  const auto remove = [&](const std::string& path) -> std::string {
    const int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) {
      if (errno == ENOENT) return "absent";
      if (!removal.error) removal.error = errno;
      return "unreadable";
    }
    std::string bytes;
    char buffer[4096];
    ssize_t got;
    while (bytes.size() < (1u << 20) && (got = read(fd, buffer, sizeof(buffer))) > 0) bytes.append(buffer, static_cast<std::size_t>(got));
    close(fd);
    // steam-open with this game's --store and nothing after it (--store 12 is not --store 123)
    const std::size_t at = bytes.find(store);
    const bool longer = at != std::string::npos && at + store.size() + 1 < bytes.size() &&
                        bytes[at + store.size()] >= '0' && bytes[at + store.size()] <= '9' && bytes[at + store.size() + 1] == 0;
    if (bytes.find(std::string(kLauncherImage) + '\0') == std::string::npos || at == std::string::npos || longer)
      return "not_ours";
    if (unlink(path.c_str())) {
      if (!removal.error) removal.error = errno;
      return "failed";
    }
    return "removed";
  };
  removal.desktop = remove(prefix + kDesktop + "/" + file);
  removal.start = remove(prefix + kStartPrograms + "/" + StoreFolder(folder) + "/" + file);
  return removal;
}

ShortcutRemoval RemoveGameShortcuts(std::uint32_t app, const std::string& name) {
  ShortcutRemoval removal;
  const std::string prefix = kPrefix;
  removal.prefix = PathExists(prefix + "/drive_c");
  const std::string file = FileName(name, app) + ".lnk";
  // the LinkInfo's ANSI target: Z:\orbisdesk\steam-games\<app>\...
  const std::string ours = GameWindowsPath(app, "") + "\\";
  std::string play;
  PutString(play, LauncherArguments(app));
  play.erase(0, 2);  // without the count: the units alone
  const auto remove = [&](const std::string& path) -> std::string {
    const int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) {
      if (errno == ENOENT) return "absent";
      if (!removal.error) removal.error = errno;
      return "unreadable";
    }
    std::string bytes;
    char buffer[4096];
    ssize_t got;
    while (bytes.size() < (1u << 20) && (got = read(fd, buffer, sizeof(buffer))) > 0) bytes.append(buffer, static_cast<std::size_t>(got));
    close(fd);
    // the game's own exe in the LinkInfo, or the launcher with this game's --play (its arguments are UTF-16)
    if (bytes.find(ours) == std::string::npos &&
        !(bytes.find(std::string(kLauncherImage) + '\0') != std::string::npos && bytes.find(play) != std::string::npos))
      return "not_ours";
    if (unlink(path.c_str())) {
      if (!removal.error) removal.error = errno;
      return "failed";
    }
    return "removed";
  };
  removal.desktop = remove(prefix + kDesktop + "/" + file);
  removal.start = remove(prefix + kStartMenu + "/" + file);
  return removal;
}

}  // namespace orbisdesk
