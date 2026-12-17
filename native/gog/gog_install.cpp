// SPDX-License-Identifier: GPL-3.0-or-later
// Installing a GOG game (gog_install.h).
#include "gog_install.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#include <chrono>
#include <cctype>
#include <cstdio>
#include <limits>
#include <set>
#include <string_view>
#include <thread>
#include <utility>

#include "gog/dependencies.h"
#include "gog/info_file.h"
#include "gog/install_script.h"
#include "gog/installer.h"
#include "gog/languages.h"
#include "gog/plan_file.h"
#include "gog/session.h"
#include "gog/update_diff.h"
#include "installs/install_record.h"
#include "platform/secret.h"
#include "stores/gog_update.h"

namespace orbisdesk::gog {
namespace {

namespace pg = playden::gog;
using Error = InstallOutcome::Error;

constexpr char kRecordHeader[] = "odgog-install 1";
constexpr char kSeedFile[] = "registry.seed";  // native/steam/steam_install.cpp's, read by steam-open

std::string Clean(std::string value) {
  for (auto& c : value)
    if (c == '\n' || c == '\r') c = ' ';
  return value;
}

bool ParseUnsigned(const std::string& text, std::uint64_t* out) {
  if (text.empty() || text.size() > 20) return false;
  std::uint64_t value = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') return false;
    const std::uint64_t digit = static_cast<std::uint64_t>(c - '0');
    if (value > (std::numeric_limits<std::uint64_t>::max() - digit) / 10) return false;
    value = value * 10 + digit;
  }
  *out = value;
  return true;
}

Error MapError(pg::GogInstaller::Outcome::Error error) {
  using E = pg::GogInstaller::Outcome::Error;
  switch (error) {
    case E::kNone: return Error::kNone;
    case E::kCanceled: return Error::kCanceled;
    case E::kSignedOut: return Error::kSignedOut;
    case E::kNetwork: return Error::kNetwork;
    case E::kCorrupt: return Error::kCorrupt;
    case E::kNoSpace: return Error::kNoSpace;
    case E::kStorage: return Error::kStorage;
    case E::kProtocol: return Error::kProtocol;
    case E::kNoBuild: return Error::kNoBuild;
    case E::kNotOwned: return Error::kNotOwned;
  }
  return Error::kProtocol;
}

// mkdir -p for an absolute path
bool MakeDirs(const std::string& path) {
  for (std::size_t at = 1; at <= path.size(); ++at) {
    if (at != path.size() && path[at] != '/') continue;
    const std::string part = path.substr(0, at);
    if (mkdir(part.c_str(), 0755) != 0 && errno != EEXIST) return false;
  }
  return true;
}

bool IsFolder(const std::string& path) {
  struct stat st;
  return lstat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool WriteFileSynced(const std::string& path, const std::string& text) {
  const std::string temp = path + ".new";
  const int fd = open(temp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
  if (fd < 0) return false;
  std::size_t written = 0;
  while (written < text.size()) {
    const ssize_t n = write(fd, text.data() + written, text.size() - written);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) {
      close(fd);
      unlink(temp.c_str());
      return false;
    }
    written += static_cast<std::size_t>(n);
  }
  const bool synced = fsync(fd) == 0;
  close(fd);
  if (!synced || rename(temp.c_str(), path.c_str()) != 0) {
    unlink(temp.c_str());
    return false;
  }
  return true;
}

std::string Slashes(std::string path) {
  for (auto& c : path)
    if (c == '\\') c = '/';
  while (!path.empty() && path.back() == '/') path.pop_back();
  return path;
}

std::string SeedQuoted(const std::string& text) {
  std::string out;
  for (const char c : text) {
    if (c == '\\' || c == '"') out += '\\';
    out += c == '\n' ? ' ' : c;
  }
  return out;
}

// The scripts' registry values as a registry seed (docs/STEAM_REGISTRY_SEEDS.md). GOG's installer is a 32-bit program,
// so a HKEY_LOCAL_MACHINE value goes to the 32-bit view (HKLM32) as Steam's do, and to the 64-bit one too, for a 64-bit
// game. Empty when there is nothing to write.
// A seed's first line when OrbisDesk wrote it (older ones too), and the note before the values it kept from the
// previous seed (MergeRegistrySeed).
constexpr char kSeedWrittenBy[] = "; Written by OrbisDesk";
constexpr char kSeedKeptNote[] = "; Kept from the previous seed";

std::string RegistrySeed(const std::vector<pg::RegistrySetting>& settings, std::size_t* values) {
  *values = 0;
  std::string seed;
  for (const auto& setting : settings) {
    if (setting.key.find_first_of("[]\"\r\n") != std::string::npos) continue;
    const std::string name = setting.default_value || setting.name.empty() ? "@" : "\"" + SeedQuoted(setting.name) + "\"";
    if (name == "@") continue;  // the seed format names every value
    std::string line = name + "=";
    if (setting.type == pg::RegistrySetting::Type::kDword) {
      // a number only: anything else (a line break) would add seed lines of its own
      if (setting.data.empty() || setting.data.size() > 10 ||
          setting.data.find_first_not_of("0123456789") != std::string::npos)
        continue;
      line += "dword:" + setting.data;
    }
    else line += "string:\"" + SeedQuoted(setting.data) + "\"";
    const std::vector<const char*> hives =
        setting.machine ? std::vector<const char*>{"HKLM32", "HKLM"} : std::vector<const char*>{"HKCU"};
    for (const char* hive : hives) seed += "\n[" + std::string(hive) + "\\" + setting.key + "]\n" + line + "\n";
    ++*values;
  }
  if (seed.empty()) return {};
  return std::string(kSeedWrittenBy) + " from GOG metadata, title defaults, and install scripts.\n" + seed;
}

// GOG Galaxy's own key for an installed game, HKLM\Software\GOG.com\Games\<id>, with the value names Galaxy
// writes. Galaxy writes it at every install; a game's install script doesn't, but its launcher may read it: Diablo's
// DiabloLauncher.exe reads "PATH" there and starts <PATH>\DX\Diablo.exe, and does nothing when the key is missing.
// It goes first in the seed, so a value the game's script sets there wins. Empty without the game's Windows folder.
std::vector<pg::RegistrySetting> GalaxyGameKey(const InstallRecord& record, const std::string& windows_root) {
  std::vector<pg::RegistrySetting> out;
  if (windows_root.empty() || !record.product_id) return out;
  const auto windows = [&](const std::string& relative) {
    std::string path = windows_root;
    if (relative.empty()) return path;
    path += '\\';
    for (const char c : relative) path += c == '/' ? '\\' : c;
    return path;
  };
  const std::string id = std::to_string(record.product_id);
  const auto add = [&](const char* name, const std::string& data) {
    pg::RegistrySetting setting;
    setting.machine = true;
    setting.key = "Software\\GOG.com\\Games\\" + id;
    setting.name = name;
    setting.type = pg::RegistrySetting::Type::kString;
    setting.data = data;
    out.push_back(std::move(setting));
  };
  add("path", windows_root);
  add("gameID", id);
  add("productID", id);
  add("gameName", record.title);
  add("buildId", record.build_id);
  add("langCode", record.language);
  if (!record.launch_exe.empty()) {
    const std::string exe = windows(record.launch_exe);
    const auto slash = record.launch_exe.find_last_of('/');
    add("exe", exe);
    add("exeFile", slash == std::string::npos ? record.launch_exe : record.launch_exe.substr(slash + 1));
    add("workingDir", windows(record.launch_working_dir));
    add("launchCommand", "\"" + exe + "\"" + (record.launch_arguments.empty() ? "" : " " + record.launch_arguments));
    add("launchParam", record.launch_arguments);
  }
  return out;
}

// The Witcher: Enhanced Edition (GOG product 1207658924) has no setRegistry action in its install script, but its
// launcher/game needs these install and language values. Seed them for this title so a clean GOG install gets the
// same values as the manual registry import. Language 3 is the confirmed en-US setting; leave language values alone
// for other GOG locales until their Witcher registry codes are known.
std::vector<pg::RegistrySetting> WitcherRegistryKey(const InstallRecord& record, const std::string& windows_root) {
  std::vector<pg::RegistrySetting> out;
  if (record.product_id != 1207658924 || windows_root.empty()) return out;
  std::string install_folder = windows_root;
  if (install_folder.back() != '\\') install_folder += '\\';
  const auto add = [&](bool machine, const char* key, const char* name, pg::RegistrySetting::Type type,
                       const std::string& data) {
    pg::RegistrySetting setting;
    setting.machine = machine;
    setting.key = key;
    setting.name = name;
    setting.type = type;
    setting.data = data;
    out.push_back(std::move(setting));
  };
  add(true, "Software\\CD Projekt Red\\The Witcher", "InstallFolder", pg::RegistrySetting::Type::kString,
      install_folder);
  add(true, "Software\\CD Projekt Red\\The Witcher", "IsDjinniInstalled", pg::RegistrySetting::Type::kDword,
      "1");
  add(true, "Software\\CD Projekt Red\\The Witcher", "RegionVersion", pg::RegistrySetting::Type::kString, "WE");
  if (record.language == "en-US") {
    add(true, "Software\\CD Projekt Red\\The Witcher", "Language", pg::RegistrySetting::Type::kString, "3");
    add(false, "Software\\CD Projekt RED\\Witcher\\Settings", "TextLanguage",
        pg::RegistrySetting::Type::kString, "3");
    add(false, "Software\\CD Projekt RED\\Witcher\\Settings", "VoiceLanguage",
        pg::RegistrySetting::Type::kString, "3");
  }
  return out;
}

// The seed's values: Galaxy's key, built-in title defaults, then the scripts'.
std::vector<pg::RegistrySetting> SeedValues(const InstallRecord& record, const std::string& windows_root,
                                            const std::vector<pg::RegistrySetting>& scripts) {
  auto values = GalaxyGameKey(record, windows_root);
  const auto witcher = WitcherRegistryKey(record, windows_root);
  values.insert(values.end(), witcher.begin(), witcher.end());
  values.insert(values.end(), scripts.begin(), scripts.end());
  return values;
}

// A small file's text (registry.seed's, to tell whether an update changes it); empty when it can't be read.
std::string ReadSmallFile(const std::string& path) {
  FILE* file = fopen(path.c_str(), "rb");
  if (!file) return {};
  std::string text;
  char buffer[4096];
  std::size_t got;
  while ((got = fread(buffer, 1, sizeof(buffer), file)) > 0 && text.size() < (1u << 20)) text.append(buffer, got);
  fclose(file);
  return text;
}

std::string SeedIdentity(std::string_view section, std::string_view name) {
  std::string identity;
  identity.reserve(section.size() + name.size() + 1);
  for (const char c : section) identity += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  identity += '\n';
  for (const char c : name) identity += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return identity;
}

std::string TrimSeedLine(std::string_view line) {
  while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
  while (!line.empty() && (line.back() == ' ' || line.back() == '\t' || line.back() == '\r')) line.remove_suffix(1);
  return std::string(line);
}

// The refreshed seed: the generated values (GOG metadata, title defaults, install scripts), then the values of the
// existing seed that OrbisDesk didn't generate and the generated ones don't name. Generated values win, so a refresh
// at Play still corrects an older OrbisDesk's values and follows a new path or build.
// Which existing values count as not generated: in a seed OrbisDesk wrote (its first line), only those under its
// "Kept from the previous seed" note. The rest of it is OrbisDesk's own older output, and a value no longer generated
// (another language's, one an update's script dropped) goes with it. A seed written by hand is kept whole. A value
// the game or the user changed in the registry is kept anyway: steam-open writes back only the seed's values the
// registry no longer has (RegistrySeedToApply).
std::string MergeRegistrySeed(const std::string& existing, const std::string& generated) {
  std::string candidates = existing;
  if (existing.rfind(kSeedWrittenBy, 0) == 0) {
    const std::size_t kept_at = existing.find(std::string("\n") + kSeedKeptNote);
    candidates = kept_at == std::string::npos ? std::string() : existing.substr(kept_at + 1);
  }
  if (candidates.empty() || generated.empty()) return generated.empty() ? candidates : generated;

  std::set<std::string> generated_names;
  // calls each(section, name, line) for each value line of `text`
  const auto walk = [](const std::string& text, const auto& each) {
    std::string section;
    std::size_t at = 0;
    while (at < text.size()) {
      const std::size_t end = text.find('\n', at);
      const std::string line = TrimSeedLine(std::string_view(text).substr(
          at, end == std::string::npos ? text.size() - at : end - at));
      at = end == std::string::npos ? text.size() : end + 1;
      if (line.empty() || line[0] == ';' || line[0] == '#') continue;
      if (line.front() == '[' && line.back() == ']') {
        section = line.substr(1, line.size() - 2);
        continue;
      }
      const std::size_t equals = line.find('=');
      if (section.empty() || equals == std::string::npos) continue;
      each(section, TrimSeedLine(std::string_view(line).substr(0, equals)), line);
    }
  };
  walk(generated, [&](const std::string& section, const std::string& name, const std::string&) {
    generated_names.insert(SeedIdentity(section, name));
  });
  std::string kept, kept_section;
  std::set<std::string> kept_names;
  walk(candidates, [&](const std::string& section, const std::string& name, const std::string& line) {
    const std::string identity = SeedIdentity(section, name);
    if (generated_names.count(identity) || !kept_names.insert(identity).second) return;
    if (kept.empty()) kept += std::string("\n") + kSeedKeptNote + ": values OrbisDesk does not generate.\n";
    if (SeedIdentity(section, "") != SeedIdentity(kept_section, "") || kept_section.empty()) {
      kept += "\n[" + section + "]\n";
      kept_section = section;
    }
    kept += line + "\n";
  });
  std::string merged = generated;
  if (!kept.empty()) {
    if (merged.back() != '\n') merged += '\n';
    merged += kept;
  }
  return merged;
}

// Each of `products`' goggame-<id>.script at the top of `root`, once with its copies (2. of the top of gog_install.h),
// and their registry values (3.). `log` gets the lines without their "PWGOG <game> " start.
struct ScriptsRun {
  std::size_t scripts = 0, failures = 0;
  std::vector<pg::RegistrySetting> registry;
};
ScriptsRun RunScripts(const std::string& root, const std::vector<std::uint64_t>& products,
                      const std::string& gog_language, const std::string& windows_root,
                      const std::function<void(const std::string&)>& log) {
  ScriptsRun result;
  for (const auto product : products) {
    const auto path = pg::FindScriptFile(root, product);
    if (!path) continue;
    ++result.scripts;
    const auto script = pg::ReadScript(*path);
    if (!script) {
      ++result.failures;
      log("step=script product=" + std::to_string(product) + " result=unreadable");
      continue;
    }
    pg::ScriptContext context;
    context.game_root = root;
    context.support_root = root + "/" + pg::kGogDirName + "/support/" + std::to_string(product);
    context.product = std::to_string(product);
    context.gog_language = gog_language;
    context.windows_app = windows_root;
    std::size_t left_out = 0, registry_skipped = 0;
    // Copies never go over a file that is there (supportData's overwrite aside): a player's file stays.
    const auto steps = pg::PlanScript(*script, context, /*skip_copies=*/false, &left_out);
    const auto run = pg::RunScript(steps);
    if (run.failed) ++result.failures;
    const auto values = pg::PlanRegistry(*script, context, &registry_skipped);
    result.registry.insert(result.registry.end(), values.begin(), values.end());
    log("step=script product=" + std::to_string(product) + " result=" + (run.failed ? "failed" : "ok") +
        " steps=" + std::to_string(steps.size()) + " changed=" + std::to_string(run.changed) + " skipped=" +
        std::to_string(left_out + run.skipped) + " failed=" + std::to_string(run.failed) + " registry=" +
        std::to_string(values.size()) + " registry_skipped=" + std::to_string(registry_skipped));
  }
  return result;
}

// The GOG metadata and script values as <root>/registry.seed, with the existing seed's other values
// (MergeRegistrySeed).
// False when it couldn't be written. `changed`: the seed's text is different now.
bool WriteSeed(const std::string& root, const std::vector<pg::RegistrySetting>& registry, std::size_t* values,
               bool* changed) {
  const std::string generated = RegistrySeed(registry, values);
  const std::string path = root + "/" + kSeedFile;
  const std::string before = ReadSmallFile(path);
  const std::string seed = MergeRegistrySeed(before, generated);
  *changed = seed != before;
  if (!*changed) return true;
  if (seed.empty()) return unlink(path.c_str()) == 0 || errno == ENOENT;
  return WriteFileSynced(path, seed);
}

// The vendored installer's hooks over the signed-in account and the caller's hooks. `log` gets the installer's lines.
pg::GogInstaller::Hooks InstallerHooks(Account& account, const InstallHooks& hooks,
                                       const std::function<void(const std::string&)>& log) {
  pg::GogInstaller::Hooks installer_hooks;
  installer_hooks.make_transport = hooks.make_transport;
  installer_hooks.token = [&account](const std::atomic<bool>& stop) {
    WorkToken work = account.Token(stop);
    pg::AccessToken token;
    switch (work.status) {
      case WorkToken::Status::kOk: token.status = pg::AccessToken::Status::kOk; break;
      case WorkToken::Status::kNetwork: token.status = pg::AccessToken::Status::kNetwork; break;
      case WorkToken::Status::kCanceled: token.status = pg::AccessToken::Status::kCanceled; break;
      case WorkToken::Status::kSignedOut: token.status = pg::AccessToken::Status::kSignedOut; break;
    }
    token.token = work.token;
    token.generation = work.generation;
    return token;
  };
  installer_hooks.invalidate = [&account](std::uint64_t generation, std::string_view) {
    account.InvalidateToken(generation);
  };
  installer_hooks.free_bytes = hooks.free_bytes ? hooks.free_bytes : [](const std::string& path) -> std::uint64_t {
    struct statvfs info {};
    if (statvfs(path.c_str(), &info) != 0) return std::numeric_limits<std::uint64_t>::max();
    return static_cast<std::uint64_t>(info.f_bavail) * info.f_frsize;
  };
  installer_hooks.pause = [](std::uint32_t ms, const std::atomic<bool>& stop) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (!stop.load() && std::chrono::steady_clock::now() < until)
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
  };
  installer_hooks.now_seconds = hooks.unix_seconds ? hooks.unix_seconds
                                                   : [] { return static_cast<std::int64_t>(time(nullptr)); };
  installer_hooks.log = log;
  installer_hooks.parallel = hooks.parallel;
  return installer_hooks;
}

// The base product's primary play task from the goggame-<id>.info at the top of `folder`, into `record`. Returns the
// info step's result for the log ("ok", "unreadable", "missing") and the number of play tasks.
const char* ReadLaunch(const std::string& folder, std::uint64_t product, InstallRecord* record, std::size_t* count) {
  const auto info_path = pg::FindInfoFile(folder, product);
  const auto info = info_path ? pg::ReadInfo(*info_path) : std::nullopt;
  const auto launches = info ? pg::LaunchesFromInfo(*info) : std::vector<playden::stores::LaunchOption>{};
  record->launch_exe.clear();
  record->launch_working_dir.clear();
  record->launch_arguments.clear();
  if (!launches.empty()) {
    record->launch_exe = Slashes(launches.front().executable);
    record->launch_working_dir = Slashes(launches.front().working_directory);
    record->launch_arguments = launches.front().arguments;
  }
  *count = launches.size();
  return info ? "ok" : info_path ? "unreadable" : "missing";
}

// The redistributables the build at `root` names: Play runs the ones the prefix lacks (gog_redist.h), the page shows
// them all, with why the installer's list skipped any. `refused`: the list itself was refused.
std::vector<InstallRecord::Redist> RedistOf(const std::string& root, bool* refused = nullptr) {
  std::vector<InstallRecord::Redist> out;
  const auto redist = pg::ReadRedistList(root);
  if (refused) *refused = redist.status == pg::RedistList::Status::kRefused;
  for (const auto& entry : redist.entries) {
    if (entry.package) out.push_back({entry.id, entry.program, entry.arguments, ""});
    else out.push_back({entry.id, "", "", pg::RedistSkipName(entry.skip)});
  }
  return out;
}

// .playden-download holds only the installer's journal files: each goes, then the folder.
bool RemoveDownloadFolder(const std::string& root) {
  const std::string folder = root + "/" + pg::kDownloadDirName;
  DIR* dir = opendir(folder.c_str());
  if (!dir) return errno == ENOENT;
  std::vector<std::string> names;
  while (const dirent* entry = readdir(dir)) {
    const std::string name = entry->d_name;
    if (name != "." && name != "..") names.push_back(name);
  }
  closedir(dir);
  for (const auto& name : names)
    if (unlink((folder + "/" + name).c_str()) != 0 && errno != ENOENT) return false;
  return rmdir(folder.c_str()) == 0 || errno == ENOENT;
}

}  // namespace

std::string GogGamesDir(const std::string& usb_mount) {
  if (usb_mount.empty()) return kInternalGogGames;
  return usb_mount + "/" + kExternalGogGames;
}

std::string GogGameRoot(const std::string& usb_mount, std::uint64_t product_id) {
  return GogGamesDir(usb_mount) + "/" + std::to_string(product_id);
}

std::string EncodeInstallRecord(const InstallRecord& r) {
  std::string out = std::string(kRecordHeader) + "\n";
  const auto line = [&](const char* key, const std::string& value) { out += std::string(key) + "=" + Clean(value) + "\n"; };
  line("product_id", std::to_string(r.product_id));
  line("title", r.title);
  line("generation", std::to_string(r.generation));
  line("build_id", r.build_id);
  line("meta_id", r.meta_id);
  line("language", r.language);
  line("launch_exe", r.launch_exe);
  line("launch_working_dir", r.launch_working_dir);
  line("launch_arguments", r.launch_arguments);
  line("install_bytes", std::to_string(r.install_bytes));
  line("files", std::to_string(r.files));
  line("installed_at", std::to_string(r.installed_at));
  line("registry_values", std::to_string(r.registry_values));
  for (const auto product : r.products) line("product", std::to_string(product));
  // redist=<id>\t<program>\t<arguments>, redist_skip=<id>\t<reason>
  for (const auto& redist : r.redist) {
    if (redist.skip.empty()) line("redist", redist.id + "\t" + redist.program + "\t" + redist.arguments);
    else line("redist_skip", redist.id + "\t" + redist.skip);
  }
  return out;
}

std::optional<InstallRecord> DecodeInstallRecord(const std::string& text) {
  const auto first = text.find('\n');
  if (first == std::string::npos || text.compare(0, first, kRecordHeader) != 0) return std::nullopt;
  InstallRecord r;
  std::size_t at = first + 1;
  while (at < text.size()) {
    auto end = text.find('\n', at);
    if (end == std::string::npos) end = text.size();
    const std::string line = text.substr(at, end - at);
    at = end + 1;
    const auto eq = line.find('=');
    if (eq == std::string::npos) continue;
    const std::string key = line.substr(0, eq), value = line.substr(eq + 1);
    std::uint64_t number = 0;
    if (key == "product_id" && ParseUnsigned(value, &number)) r.product_id = number;
    else if (key == "title") r.title = value;
    else if (key == "generation" && ParseUnsigned(value, &number) && (number == 1 || number == 2))
      r.generation = static_cast<int>(number);
    else if (key == "build_id") r.build_id = value;
    else if (key == "meta_id") r.meta_id = value;
    else if (key == "language") r.language = value;
    else if (key == "launch_exe") r.launch_exe = value;
    else if (key == "launch_working_dir") r.launch_working_dir = value;
    else if (key == "launch_arguments") r.launch_arguments = value;
    else if (key == "install_bytes" && ParseUnsigned(value, &number)) r.install_bytes = number;
    else if (key == "files" && ParseUnsigned(value, &number)) r.files = static_cast<std::size_t>(number);
    else if (key == "installed_at" && ParseUnsigned(value, &number)) r.installed_at = static_cast<std::int64_t>(number);
    else if (key == "registry_values" && ParseUnsigned(value, &number)) r.registry_values = static_cast<std::size_t>(number);
    else if (key == "product" && ParseUnsigned(value, &number)) r.products.push_back(number);
    else if (key == "redist") {
      const auto tab = value.find('\t');
      const auto tab2 = tab == std::string::npos ? tab : value.find('\t', tab + 1);
      if (tab2 != std::string::npos)
        r.redist.push_back({value.substr(0, tab), value.substr(tab + 1, tab2 - tab - 1), value.substr(tab2 + 1), ""});
    } else if (key == "redist_skip") {
      const auto tab = value.find('\t');
      if (tab != std::string::npos && tab > 0 && tab + 1 < value.size())
        r.redist.push_back({value.substr(0, tab), "", "", value.substr(tab + 1)});
    }
  }
  if (r.product_id == 0) return std::nullopt;
  return r;
}

std::optional<InstallRecord> ReadInstallRecordFile(const std::string& path) {
  FILE* file = fopen(path.c_str(), "rb");
  if (!file) return std::nullopt;
  std::string text;
  char buffer[4096];
  std::size_t got;
  while ((got = fread(buffer, 1, sizeof(buffer), file)) > 0 && text.size() < 65536) text.append(buffer, got);
  fclose(file);
  return DecodeInstallRecord(text);
}

bool WriteInstallRecordFile(const std::string& path, const InstallRecord& record) {
  return WriteFileSynced(path, EncodeInstallRecord(record));
}

std::optional<InstallRecord> ReadInstallRecord(const std::string& root) {
  return ReadInstallRecordFile(root + "/" + kInstallRecordName);
}

bool WriteInstallRecord(const std::string& root, const InstallRecord& record) {
  return WriteInstallRecordFile(root + "/" + kInstallRecordName, record);
}

bool IsPartialInstall(const std::string& root) {
  struct stat st;
  return IsFolder(root + "/" + pg::kDownloadDirName) &&
         lstat((root + "/" + kInstallRecordName).c_str(), &st) != 0;
}

const char* InstallErrorName(Error error) {
  switch (error) {
    case Error::kNone: return "none";
    case Error::kCanceled: return "canceled";
    case Error::kSignedOut: return "signed_out";
    case Error::kNetwork: return "network";
    case Error::kCorrupt: return "corrupt";
    case Error::kNoSpace: return "no_space";
    case Error::kStorage: return "storage";
    case Error::kProtocol: return "protocol";
    case Error::kNoBuild: return "no_build";
    case Error::kNotOwned: return "not_owned";
  }
  return "unknown";
}

std::string InstallErrorText(Error error) {
  switch (error) {
    case Error::kNone: return "";
    case Error::kCanceled: return "The install was stopped. What was downloaded is kept for the next try.";
    case Error::kSignedOut: return "You're signed out of GOG. Sign in under Settings, then install again.";
    case Error::kNetwork: return "GOG can't be reached. What was downloaded is kept: install again to go on.";
    case Error::kCorrupt: return "A game file was still damaged after it was downloaded again. Install again to download it once more.";
    case Error::kNoSpace: return "There isn't enough free space on this drive. Choose another drive or free some space.";
    case Error::kStorage: return "The game's files couldn't be written to this drive.";
    case Error::kProtocol: return "GOG answered in a way OrbisDesk doesn't understand yet.";
    case Error::kNoBuild: return "GOG has no Windows version of this game to download.";
    case Error::kNotOwned: return "This GOG account doesn't own this game.";
  }
  return "";
}

InstallOutcome RunInstall(Account& account, const InstallJob& job, const InstallHooks& hooks,
                          const std::atomic<bool>& cancel, const InstallProgressFn& progress) {
  InstallOutcome result;
  const auto log = [&](const std::string& line) {
    if (hooks.log) hooks.log("PWGOG " + line);
  };
  const std::string game = "install product=" + std::to_string(job.product_id);
  if (!MakeDirs(job.root)) {
    log(game + " step=folder result=failed errno=" + std::to_string(errno));
    result.error = Error::kStorage;
    return result;
  }
  pg::GogInstaller installer(InstallerHooks(account, hooks, [&](const std::string& line) { log(line); }));
  pg::GogInstaller::Target target;
  target.product = job.product_id;
  target.root = job.root;
  target.language = job.language.empty() ? "english" : job.language;
  const auto outcome = installer.Run(target, cancel, [&](const pg::GogInstaller::Progress& p) {
    if (progress) progress(p.done, p.total);
  });
  result.error = MapError(outcome.error);
  // a download that failed before writing anything (not owned, no build, GOG not reached) leaves no empty folder to
  // be listed as a stopped download; rmdir removes only an empty one
  if (result.error != Error::kNone && rmdir(job.root.c_str()) == 0) log(game + " step=folder result=removed-empty");
  log(game + " step=download result=" + InstallErrorName(result.error) + " generation=" +
      std::to_string(outcome.generation) + " files=" + std::to_string(outcome.files) + " bytes=" +
      std::to_string(outcome.install_bytes) + " products=" + std::to_string(outcome.products.size()) +
      " corrupt_retries=" + std::to_string(outcome.stats.corrupt_retries) + " stalls=" +
      std::to_string(outcome.stats.stalls) + " redone=" + std::to_string(outcome.stats.redone_files));
  if (result.error != Error::kNone) return result;

  InstallRecord& record = result.record;
  record.product_id = job.product_id;
  record.title = job.title;
  record.generation = outcome.generation == 1 ? 1 : 2;
  record.build_id = outcome.build_id;
  record.meta_id = outcome.meta_id;
  record.language = outcome.language;
  record.install_bytes = outcome.install_bytes;
  record.files = outcome.files;
  record.products = outcome.products;
  record.installed_at = hooks.unix_seconds ? hooks.unix_seconds() : static_cast<std::int64_t>(time(nullptr));

  // 1. the base game's primary play task
  std::size_t launches = 0;
  const char* info = ReadLaunch(job.root, job.product_id, &record, &launches);
  log(game + " step=info result=" + info + " launches=" + std::to_string(launches));

  // 2. each product's script, with its copies; 3. their registry values
  const auto scripts = RunScripts(job.root, outcome.products, outcome.language, job.windows_root,
                                  [&](const std::string& line) { log(game + " " + line); });
  result.scripts = scripts.scripts;
  result.script_failures = scripts.failures;
  bool seed_changed = false;
  if (!WriteSeed(job.root, SeedValues(record, job.windows_root, scripts.registry), &record.registry_values,
                 &seed_changed)) {
    log(game + " step=registry result=failed errno=" + std::to_string(errno));
    record.registry_values = 0;
  }

  // the redistributables the build names (RedistOf)
  bool redist_refused = false;
  record.redist = RedistOf(job.root, &redist_refused);
  if (redist_refused) log(game + " step=redist result=refused");

  // 4. the record, last
  result.record_saved = WriteInstallRecord(job.root, record);
  const bool removed = result.record_saved && RemoveDownloadFolder(job.root);
  log(game + " step=record result=" + (result.record_saved ? "ok" : "failed") + " journal_removed=" +
      (removed ? "1" : "0") + " registry_values=" + std::to_string(record.registry_values) + " redist=" +
      std::to_string(record.redist.size()));
  if (!result.record_saved) result.error = Error::kStorage;
  return result;
}

// ---- updates, after Playden's GogInstallRunner::Update (playden-ps5 src/stores/gog_install.cpp) ----

const char* UpdateStepName(UpdateStep step) {
  switch (step) {
    case UpdateStep::kNone: return "none";
    case UpdateStep::kStaging: return "staging";
    case UpdateStep::kReady: return "ready";
    case UpdateStep::kApplying: return "applying";
  }
  return "?";
}

UpdateStep PendingUpdate(const std::string& root) {
  if (!IsFolder(root + "/" + playden::installs::kUpdateDirName)) return UpdateStep::kNone;
  const auto state = playden::installs::ReadUpdateState(root);
  // a work folder whose state is gone: a finished update's leftovers (its last step deletes the state, then sweeps
  // the folder, which the console's readdir can leave behind). Staging writes its state right after making the folder,
  // before any download, and a staged update needs it too (GogUpdateStaged).
  if (!state) return UpdateStep::kNone;
  if (state && state->phase != playden::installs::UpdatePhase::kStaging) return UpdateStep::kApplying;
  return playden::stores::GogUpdateStaged(root) ? UpdateStep::kReady : UpdateStep::kStaging;
}

bool DiscardUpdate(const std::string& root, std::string* failure) {
  return playden::stores::DiscardGogUpdate(root, failure);
}

bool UpdateAvailable(const InstallRecord& record, const std::string& build_id, int generation,
                     const std::vector<std::uint64_t>& products) {
  if (build_id.empty()) return false;
  return pg::UpdateTarget(build_id, generation, products) !=
         pg::UpdateTarget(record.build_id, record.generation, record.products);
}

UpdateOutcome RunUpdate(Account& account, const std::string& root, const std::string& windows_root,
                        const InstallHooks& hooks, const std::atomic<bool>& cancel,
                        const InstallProgressFn& progress, const std::function<bool()>& may_apply) {
  namespace pi = playden::installs;
  namespace ps = playden::stores;
  using PgError = pg::GogInstaller::Outcome::Error;
  const auto log = [&](const std::string& line) {
    if (hooks.log) hooks.log("PWGOG update " + line);
  };
  UpdateOutcome result;
  const std::string work = root + "/" + pi::kUpdateDirName;
  const std::string record_path = work + "/" + ps::kGogUpdateRecordName;
  const auto apply = [&]() {
    ps::GogUpdateHooks apply_hooks;
    // Each installed product's script, as an install runs it, with the products and language of the new plan (in
    // place by now); their registry values become the seed, and the new record (still in the work folder) takes the
    // seed's count and the new build's redistributables. Runs again when a finish is carried on.
    apply_hooks.after_replace = [&](const std::string& folder) {
      const auto header = pg::ReadPlanHeader(folder + "/" + pg::kPlanPath);
      if (!header) {
        log("step=script result=no_plan");
        return;
      }
      const auto scripts = RunScripts(folder, header->products, header->language, windows_root,
                                      [&](const std::string& line) { log(line); });
      result.scripts = scripts.scripts;
      result.script_failures = scripts.failures;
      auto next = ReadInstallRecordFile(record_path);
      if (!next) return;  // put in place by an earlier try: it has both already
      bool changed = false;  // Play applies the seed again whether or not it changed: the caller arms it
      if (!WriteSeed(folder, SeedValues(*next, windows_root, scripts.registry), &next->registry_values, &changed)) {
        log("step=registry result=failed errno=" + std::to_string(errno));
        next->registry_values = 0;
      }
      next->redist = RedistOf(folder);
      if (!WriteInstallRecordFile(record_path, *next)) log("step=record result=failed when=scripts");
    };
    const auto applied = ps::ApplyGogUpdate(root, cancel, apply_hooks);
    result.replaced = applied.replaced;
    result.deleted = applied.deleted;
    result.error = MapError(applied.error);
    log(std::string("step=apply result=") + (result.error == Error::kNone ? "ok" : InstallErrorName(result.error)) +
        " replaced=" +
        std::to_string(applied.replaced) + " deleted=" + std::to_string(applied.deleted) +
        " skipped=" + std::to_string(applied.skipped) + " scripts=" + std::to_string(result.scripts));
    if (result.error == Error::kNone) {
      if (auto now = ReadInstallRecord(root)) result.record = std::move(*now);
      log("step=finish result=ok build=" + result.record.build_id + " bytes=" +
          std::to_string(result.record.install_bytes) + " products=" + std::to_string(result.record.products.size()) +
          " registry_values=" + std::to_string(result.record.registry_values));
    }
    return result;
  };
  // The game's folder is gone (its drive unplugged): nothing is made where it was.
  if (!IsFolder(root)) {
    log("step=plan result=no_folder");
    result.error = Error::kStorage;
    return result;
  }
  // (a) Putting its files in place already: it finishes without a session or the network, once the game is closed.
  if (PendingUpdate(root) == UpdateStep::kApplying) {
    if (may_apply && !may_apply()) {
      log("step=apply result=game_running");
      result.waiting_for_game = true;
      result.error = Error::kCanceled;
      return result;
    }
    return apply();
  }
  // (b) Staging: the installed build's record, then the changed files beside the game.
  const auto installed = ReadInstallRecord(root);
  if (!installed) {
    log("step=plan result=no_record");
    result.error = Error::kProtocol;
    return result;
  }
  const std::string state_path = work + "/" + pi::kUpdateStateName;
  // The language the game has, as a Steam code: it selects the depots, so an update keeps it.
  std::string steam_language = pg::SteamCodeFor(installed->language);
  if (steam_language.empty()) steam_language = "english";
  pi::UpdateState staging_state;
  staging_state.phase = pi::UpdatePhase::kStaging;
  staging_state.language = steam_language;
  // Everything staged already (the game was running when it finished): putting it in place needs no session.
  if (ps::GogUpdateStaged(root)) {
    log("step=stage result=ready");
  } else {
    if ((mkdir(work.c_str(), 0777) != 0 && errno != EEXIST) || !IsFolder(work) ||
        (!pi::ReadUpdateState(root) && !WriteFileSynced(state_path, pi::FormatUpdateState(staging_state))) ||
        (unlink(record_path.c_str()) != 0 && errno != ENOENT)) {
      log("step=plan result=storage errno=" + std::to_string(errno));
      result.error = Error::kStorage;
      return result;
    }
    log("step=plan result=ok build=" + installed->build_id + " language=" + steam_language + " products=" +
        std::to_string(installed->products.size()));
    pg::GogInstaller installer(InstallerHooks(account, hooks, [&](const std::string& line) {
      if (hooks.log) hooks.log("PWGOG " + line);
    }));
    pg::GogInstaller::Target target;
    target.product = installed->product_id;
    target.root = root;
    target.language = steam_language;
    // OrbisDesk installs every owned DLC (no DLC is turned off), so an update takes them all too: one bought since
    // is added, one no longer owned is removed with the files the new plan lacks.
    const auto outcome = installer.Stage(target, cancel, [&](const pg::GogInstaller::Progress& now) {
      if (progress) progress(now.done, now.total);
    });
    result.error = MapError(outcome.error);
    result.download_bytes = outcome.download_bytes;
    result.staged_files = outcome.staged_files;
    result.removed_files = outcome.removed_files;
    log(std::string("step=stage result=") + (result.error == Error::kNone ? "ok" : InstallErrorName(result.error)) +
        " build=" + outcome.build_id +
        " files=" + std::to_string(outcome.files) + " changed=" + std::to_string(outcome.staged_files) +
        " removed=" + std::to_string(outcome.removed_files) + " hashed=" + std::to_string(outcome.hashed_files) +
        " bytes=" + std::to_string(outcome.download_bytes) + " products=" + std::to_string(outcome.products.size()));
    if (outcome.error != PgError::kNone) return result;
    // (c) The new record, before the phase leaves staging: an apply that is interrupted finishes from it. Its play
    // task comes from the new info file when the update staged one, else from the installed one; its registry count
    // and redistributables are the installed ones until the scripts run on the new files.
    InstallRecord next = *installed;
    next.generation = outcome.generation == 1 ? 1 : 2;
    next.build_id = outcome.build_id;
    next.meta_id = outcome.meta_id;
    next.language = outcome.language;
    next.install_bytes = outcome.install_bytes;
    next.files = outcome.files;
    next.products = outcome.products;
    next.installed_at = hooks.unix_seconds ? hooks.unix_seconds() : static_cast<std::int64_t>(time(nullptr));
    const std::string staging = work + "/" + pg::kUpdateStagingName;
    std::size_t launches = 0;
    const bool staged_info = pg::FindInfoFile(staging, installed->product_id).has_value();
    const char* info = ReadLaunch(staged_info ? staging : root, installed->product_id, &next, &launches);
    if (launches == 0 && !staged_info) {  // the installed info file is unreadable now: keep what the record had
      next.launch_exe = installed->launch_exe;
      next.launch_working_dir = installed->launch_working_dir;
      next.launch_arguments = installed->launch_arguments;
    }
    const bool written = WriteInstallRecordFile(record_path, next);
    log(std::string("step=record result=") + (written ? "ok" : "failed") + " info=" + info + " staged_info=" +
        (staged_info ? "1" : "0") + " launches=" + std::to_string(launches));
    if (!written) {
      result.error = Error::kStorage;
      return result;
    }
  }
  // Every folder the new build needs can be made: once replacing starts the update can only finish, and something the
  // game wrote where a folder goes would stop it there with the game locked.
  if (!ps::GogUpdateFoldersClear(root)) {
    log("step=apply result=blocked");
    result.error = Error::kStorage;
    return result;
  }
  // (d) From here the game's files change: not while it runs.
  if (may_apply && !may_apply()) {
    log("step=apply result=game_running");
    result.waiting_for_game = true;
    result.error = Error::kCanceled;
    return result;
  }
  // (e) Replacing, then the files in place.
  auto replacing = pi::ReadUpdateState(root).value_or(staging_state);
  replacing.phase = pi::UpdatePhase::kReplacing;
  if (!WriteFileSynced(state_path, pi::FormatUpdateState(replacing))) {
    log("step=apply result=storage errno=" + std::to_string(errno));
    result.error = Error::kStorage;
    return result;
  }
  return apply();
}

bool RefreshRegistrySeed(const std::string& root, std::string windows_root, InstallRecord* record) {
  while (!windows_root.empty() && windows_root.back() == '\\') windows_root.pop_back();
  if (!record || windows_root.empty()) return false;
  std::vector<std::uint64_t> products = record->products;
  if (products.empty()) products.push_back(record->product_id);
  std::vector<pg::RegistrySetting> scripts;
  for (const auto product : products) {
    const auto path = pg::FindScriptFile(root, product);
    const auto script = path ? pg::ReadScript(*path) : std::nullopt;
    if (!script) continue;
    pg::ScriptContext context;
    context.game_root = root;
    context.support_root = root + "/" + pg::kGogDirName + "/support/" + std::to_string(product);
    context.product = std::to_string(product);
    context.gog_language = record->language;
    context.windows_app = windows_root;
    const auto values = pg::PlanRegistry(*script, context, nullptr);
    scripts.insert(scripts.end(), values.begin(), values.end());
  }
  std::size_t values = 0;
  bool changed = false;
  if (!WriteSeed(root, SeedValues(*record, windows_root, scripts), &values, &changed) || !changed) return false;
  record->registry_values = values;
  WriteInstallRecord(root, *record);
  return true;
}

InstallRecord WithInfoLaunch(const std::string& root, InstallRecord record) {
  if (!record.product_id) return record;
  const auto info_path = pg::FindInfoFile(root, record.product_id);
  const auto info = info_path ? pg::ReadInfo(*info_path) : std::nullopt;
  const auto launches = info ? pg::PlayLaunchesFromInfo(*info) : std::vector<playden::stores::LaunchOption>{};
  if (launches.empty()) return record;
  record.launch_exe = Slashes(launches.front().executable);
  record.launch_working_dir = Slashes(launches.front().working_directory);
  record.launch_arguments = launches.front().arguments;
  return record;
}

}  // namespace orbisdesk::gog

// The record an update reads (native/gog/playden/stores/gog_update.h): OrbisDesk's .orbisdesk-gog.
namespace playden::stores {
const char kGogGameRecordName[] = ".orbisdesk-gog";

std::optional<GogUpdateRecord> ReadGogUpdateRecord(const std::string& path) {
  const auto record = orbisdesk::gog::ReadInstallRecordFile(path);
  if (!record) return std::nullopt;
  GogUpdateRecord out;
  out.build_id = record->build_id;
  out.generation = record->generation;
  out.install_bytes = record->install_bytes;
  return out;
}
}  // namespace playden::stores
