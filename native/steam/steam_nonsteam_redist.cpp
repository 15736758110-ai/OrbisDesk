// SPDX-License-Identifier: GPL-3.0-or-later
// An imported game's redistributables on its first Play (steam_nonsteam_redist.h).
#include "steam_nonsteam_redist.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <utility>

namespace orbisdesk {
namespace {

std::string Lower(std::string text) {
  for (auto& c : text)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return text;
}

bool StartsWith(const std::string& text, const char* prefix) { return text.rfind(prefix, 0) == 0; }
bool EndsWith(const std::string& text, const char* suffix) {
  const std::string tail(suffix);
  return text.size() >= tail.size() && text.compare(text.size() - tail.size(), tail.size(), tail) == 0;
}
bool Has(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }

// The first Visual C++ year in `text` (2005, 2008, 2010, 2012, 2013, 2015, 2017, 2019, 2022), not part of a longer number.
int YearIn(const std::string& text) {
  static const int kYears[] = {2005, 2008, 2010, 2012, 2013, 2015, 2017, 2019, 2022};
  for (std::size_t at = 0; at + 4 <= text.size(); ++at) {
    if (at && text[at - 1] >= '0' && text[at - 1] <= '9') continue;
    if (at + 4 < text.size() && text[at + 4] >= '0' && text[at + 4] <= '9') continue;
    for (const int year : kYears)
      if (text.compare(at, 4, std::to_string(year)) == 0) return year;
  }
  return 0;
}

// The Visual C++ year of a runtime's version: 8 is 2005, 9 2008, 10 2010, 11 2012, 12 2013, 14 2015-2022.
int YearOfVersion(const std::string& version) {
  const int major = std::atoi(version.c_str());
  switch (major) {
    case 8: return 2005;
    case 9: return 2008;
    case 10: return 2010;
    case 11: return 2012;
    case 12: return 2013;
    case 14: return 2015;
    default: return 0;
  }
}

// "14.44.35211.0" against "14.29.30133.0": <0, 0, >0
int CompareVersions(const std::string& a, const std::string& b) {
  std::size_t i = 0, j = 0;
  while (i < a.size() || j < b.size()) {
    unsigned long x = 0, y = 0;
    while (i < a.size() && a[i] >= '0' && a[i] <= '9') x = x * 10 + static_cast<unsigned long>(a[i++] - '0');
    while (j < b.size() && b[j] >= '0' && b[j] <= '9') y = y * 10 + static_cast<unsigned long>(b[j++] - '0');
    if (x != y) return x < y ? -1 : 1;
    while (i < a.size() && (a[i] < '0' || a[i] > '9')) ++i;
    while (j < b.size() && (b[j] < '0' || b[j] > '9')) ++j;
  }
  return 0;
}

// The 64-bit package: "x64"/"amd64" in the file name, "(x64)" in its name, else an "x64" or "64" folder above it.
bool X64(const std::string& base, const std::string& folders, const std::string& product) {
  if (Has(base, "x64") || Has(base, "amd64")) return true;
  if (Has(base, "x86") || Has(base, "x32")) return false;
  if (Has(product, "x64")) return true;
  if (Has(product, "x86")) return false;
  return Has("/" + folders + "/", "/x64/") || Has("/" + folders + "/", "/64/") || Has("/" + folders + "/", "/win64/");
}

std::string VcArguments(int year) {
  if (year <= 2008) return "/q";              // winetricks' switch for both (gog_redist.cpp: 2005's nested name)
  if (year == 2010) return "/q /norestart";   // the last one built on Microsoft's own setup
  return "/install /quiet /norestart";        // 2012 on: WiX Burn bundles
}

bool WriteSynced(const std::string& path, const std::string& text, mode_t mode = 0600) {
  const std::string temp = path + ".new";
  const int fd = open(temp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, mode);
  if (fd < 0) return false;
  std::size_t written = 0;
  while (written < text.size()) {
    const ssize_t n = write(fd, text.data() + written, text.size() - written);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) break;
    written += static_cast<std::size_t>(n);
  }
  const bool ok = written == text.size() && fsync(fd) == 0;
  close(fd);
  if (!ok || rename(temp.c_str(), path.c_str()) != 0) {
    unlink(temp.c_str());
    return false;
  }
  return true;
}

std::set<std::uint32_t> ReadIds(const std::string& path) {
  std::set<std::uint32_t> ids;
  FILE* file = std::fopen(path.c_str(), "rb");
  if (!file) return ids;
  char line[64];
  while (std::fgets(line, sizeof(line), file)) {
    char* end = nullptr;
    const unsigned long id = std::strtoul(line, &end, 10);
    if (end != line && id && id <= 0xffffffffUL) ids.insert(static_cast<std::uint32_t>(id));
  }
  std::fclose(file);
  return ids;
}

}  // namespace

std::optional<RedistGuess> ClassifyRedist(const std::string& relative, const ExeInfo& info) {
  const std::string lower = Lower(relative);
  const auto slash = lower.rfind('/');
  const std::string base = slash == std::string::npos ? lower : lower.substr(slash + 1);
  const std::string folders = slash == std::string::npos ? std::string() : lower.substr(0, slash);
  const std::string product = Lower(info.product);
  const bool exe = EndsWith(base, ".exe"), msi = EndsWith(base, ".msi");
  if (!exe && !msi) return std::nullopt;
  RedistGuess guess;
  const auto arch = [&](const std::string& id) { return X64(base, folders, product) ? id + "_x64" : id; };
  if (exe && (StartsWith(base, "vcredist") || StartsWith(base, "vc_redist") ||
              (Has(product, "visual c++") && Has(product, "redistributable")))) {
    int year = YearIn(base);
    if (!year) year = YearIn(product);
    if (!year) year = YearOfVersion(info.version);
    if (!year) year = YearIn(folders);
    if (!year && StartsWith(base, "vc_redist.")) year = 2015;  // Microsoft's name from 2015 on (before: vcredist_x86)
    if (!year) return std::nullopt;
    if (year > 2015) year = 2015;  // 2015, 2017, 2019 and 2022 are one runtime: the newest replaces the others
    guess.msvc_year = year;
    guess.id = arch("MSVC" + std::to_string(year));
    guess.arguments = VcArguments(year);
    return guess;
  }
  if (Has(base, "physx")) {
    guess.id = "PHYSX";
    guess.arguments = msi ? "/qn" : "";  // NVIDIA's setup programs have no switch that works for all of them
    return guess;
  }
  if (base == "oalinst.exe") {
    guess.id = "openAL";
    guess.arguments = "/s";
    return guess;
  }
  if (base == "dxsetup.exe" || base == "dxwebsetup.exe") {
    guess.id = "DirectX";
    guess.arguments = "/silent";
    return guess;
  }
  if (StartsWith(base, "ue4prereqsetup") || StartsWith(base, "ueprereqsetup")) {
    guess.id = "UE4REDIST";
    guess.arguments = "/quiet /norestart";
    return guess;
  }
  if (exe && (StartsWith(base, "windowsdesktop-runtime") || StartsWith(base, "dotnet-runtime") ||
              StartsWith(base, "dotnet-desktop"))) {
    guess.id = arch("dotNetDesktopRuntime");
    guess.arguments = "/install /quiet /norestart";
    return guess;
  }
  if (StartsWith(base, "xnafx")) {
    guess.id = "XNA";
    return guess;
  }
  if (exe && (StartsWith(base, "dotnetfx") || StartsWith(base, "ndp") || StartsWith(base, "netfx"))) {
    guess.id = "dotNet";
    guess.arguments = "/q /norestart";
    return guess;
  }
  return std::nullopt;
}

std::vector<gog::RedistStep> PlanNonSteamRedists(const std::string& program, bool microsoft_vc, std::string* root) {
  std::string game_root;
  const auto found = FindRedistInstallers(program, &game_root);
  if (root) *root = game_root;
  struct Pick {
    RedistGuess guess;
    std::string relative, version;
  };
  std::vector<std::string> order;
  std::map<std::string, Pick> picks;
  for (const auto& relative : found) {
    const auto info = ReadExeInfo(game_root + "/" + relative);
    const auto guess = ClassifyRedist(relative, info);
    if (!guess) continue;
    const auto at = picks.find(guess->id);
    if (at == picks.end()) {
      order.push_back(guess->id);
      picks[guess->id] = {*guess, relative, info.version};
    } else if (guess->msvc_year == 2015 && CompareVersions(info.version, at->second.version) > 0) {
      at->second = {*guess, relative, info.version};  // the newest 2015-2022 runtime of the game's
    }
  }
  std::vector<gog::RedistStep> steps;
  for (const auto& id : order) {
    const Pick& pick = picks[id];
    gog::RedistStep step;
    step.id = id;
    step.program = pick.relative;
    auto choice = gog::ChooseRedist(id, pick.guess.arguments);
    if (!choice.run && pick.guess.msvc_year >= 2010 && microsoft_vc) {
      choice.run = true;
      choice.reason.clear();
      choice.arguments = pick.guess.arguments;
    }
    step.run = choice.run;
    step.reason = choice.reason;
    step.arguments = choice.run ? choice.arguments : pick.guess.arguments;
    steps.push_back(std::move(step));
  }
  return steps;
}

bool HasModernMsvc(const std::vector<gog::RedistStep>& steps) {
  for (const auto& step : steps) {
    const std::string lower = Lower(step.id);
    if (StartsWith(lower, "msvc") && lower.size() >= 8 && std::atoi(lower.c_str() + 4) >= 2010) return true;
  }
  return false;
}

std::vector<gog::RedistStep> SharedMsvcRedists(const std::string& shared_dir, const std::vector<gog::RedistStep>& game_steps) {
  std::set<std::string> have;
  for (const auto& step : game_steps) have.insert(step.id);
  std::vector<std::string> names;
  if (DIR* dir = opendir(shared_dir.c_str())) {
    while (const dirent* entry = readdir(dir)) {
      const std::string name = entry->d_name;
      const std::string lower = Lower(name);
      if ((StartsWith(lower, "vcredist") || StartsWith(lower, "vc_redist")) && EndsWith(lower, ".exe")) names.push_back(name);
    }
    closedir(dir);
  }
  std::sort(names.begin(), names.end());
  std::vector<std::string> order;
  std::map<std::string, std::pair<gog::RedistStep, std::string>> picks;  // by ID: the step and its version
  for (const auto& name : names) {
    const auto info = ReadExeInfo(shared_dir + "/" + name);
    const auto guess = ClassifyRedist(name, info);
    if (!guess || guess->msvc_year < 2010 || have.count(guess->id)) continue;
    gog::RedistStep step;
    step.id = guess->id;
    step.program = name;
    step.arguments = guess->arguments;
    step.run = true;
    const auto at = picks.find(guess->id);
    if (at == picks.end()) {
      order.push_back(guess->id);
      picks[guess->id] = {step, info.version};
    } else if (CompareVersions(info.version, at->second.second) > 0) {
      at->second = {step, info.version};
    }
  }
  // Microsoft's runtime packages taken out of a bundle (its 32-bit bootstrapper, WiX Burn, fails in OrbisDesk's
  // WoW64): <folder>/vc_runtimeMinimum_x64.msi and vc_runtimeAdditional_x64.msi, each beside its cab1.cab. They
  // replace the bundle of their ID and run in 64-bit msiexec, Minimum first, with the properties the bundle passes.
  std::map<std::string, std::vector<gog::RedistStep>> packages;  // by ID
  std::vector<std::string> folders;
  if (DIR* dir = opendir(shared_dir.c_str())) {
    while (const dirent* entry = readdir(dir))
      if (entry->d_name[0] != '.') folders.push_back(entry->d_name);
    closedir(dir);
  }
  std::sort(folders.begin(), folders.end());
  for (const char* part : {"minimum", "additional"}) {
    for (const auto& folder : folders) {
      DIR* dir = opendir((shared_dir + "/" + folder).c_str());
      if (!dir) continue;
      while (const dirent* entry = readdir(dir)) {
        const std::string name = entry->d_name;
        const std::string lower = Lower(name);
        for (const char* arch : {"x64", "x86"}) {
          if (lower != std::string("vc_runtime") + part + "_" + arch + ".msi") continue;
          const std::string id = std::string("MSVC2015") + (std::string(arch) == "x64" ? "_x64" : "");
          if (have.count(id)) continue;
          gog::RedistStep step;
          step.id = id;
          step.program = folder + "/" + name;
          step.arguments = "/qn /norestart MSIFASTINSTALL=7 NOVSUI=1";
          step.run = true;
          packages[id].push_back(step);
        }
      }
      closedir(dir);
    }
  }
  for (const auto& [id, list] : packages)
    if (!picks.count(id)) order.push_back(id);
  std::vector<gog::RedistStep> steps;
  for (const auto& id : order) {
    const auto found = packages.find(id);
    if (found == packages.end()) steps.push_back(picks[id].first);
    else steps.insert(steps.end(), found->second.begin(), found->second.end());
  }
  return steps;
}

bool MicrosoftVcChosen(const std::string& path, std::uint32_t id) { return ReadIds(path).count(id) != 0; }

bool SetMicrosoftVc(const std::string& path, std::uint32_t id, bool on) {
  auto ids = ReadIds(path);
  if (on) ids.insert(id);
  else ids.erase(id);
  std::string text;
  for (const auto value : ids) text += std::to_string(value) + "\n";
  return WriteSynced(path, text);
}

namespace {

// Wine's DLLs say so in their DOS stub; a missing or unreadable file counts as Wine's (not Microsoft's either)
bool WineOwnDll(const std::string& path) {
  const int fd = open(path.c_str(), O_RDONLY);
  if (fd < 0) return true;
  char head[1024];
  const ssize_t got = read(fd, head, sizeof(head));
  close(fd);
  if (got <= 0) return true;
  const std::string text(head, static_cast<std::size_t>(got));
  return text.find("Wine builtin DLL") != std::string::npos || text.find("Wine placeholder DLL") != std::string::npos;
}

// "MSVC2015_x64" -> {"MSVC2015", true}
std::pair<std::string, bool> MsvcBase(const std::string& id) {
  const bool x64 = id.size() > 4 && id.compare(id.size() - 4, 4, "_x64") == 0;
  return {x64 ? id.substr(0, id.size() - 4) : id, x64};
}

// The files of Microsoft's Visual C++ 2015-2022 runtime package (vc_runtimeMinimum, 14.44)
const char* const kMsvc2015Files[] = {"concrt140.dll",        "msvcp140.dll",         "msvcp140_1.dll",
                                      "msvcp140_2.dll",       "msvcp140_atomic_wait.dll", "msvcp140_codecvt_ids.dll",
                                      "vcamp140.dll",         "vccorlib140.dll",      "vcomp140.dll",
                                      "vcruntime140.dll",     "vcruntime140_1.dll",   "vcruntime140_threads.dll"};

}  // namespace

std::size_t ForgetUninstalledMsvc(std::optional<gog::RedistDone>* done, const std::string& windows_dir) {
  if (!done || !*done || windows_dir.empty()) return 0;
  std::size_t forgotten = 0;
  auto& results = (*done)->results;
  for (auto it = results.begin(); it != results.end();) {
    const auto [base, x64] = MsvcBase(it->first);
    std::vector<const char*> dlls;
    if (base == "MSVC2010") dlls = {"msvcr100.dll"};
    else if (base == "MSVC2012") dlls = {"msvcr110.dll"};
    else if (base == "MSVC2013") dlls = {"msvcr120.dll"};
    else if (base == "MSVC2015") dlls = {"vcruntime140.dll", "msvcp140.dll"};
    if (base == "MSVC2015" && x64) dlls.push_back("vcruntime140_1.dll");
    bool wine = false;
    for (const char* dll : dlls)
      if (WineOwnDll(windows_dir + (x64 ? "/system32/" : "/syswow64/") + dll)) wine = true;
    if (wine) {
      it = results.erase(it);
      ++forgotten;
    } else {
      ++it;
    }
  }
  return forgotten;
}

std::size_t RemoveWineMsvcCopies(const std::vector<gog::RedistStep>& pending, const std::string& windows_dir) {
  if (windows_dir.empty()) return 0;
  std::set<std::string> dirs;
  for (const auto& step : pending) {
    const auto [base, x64] = MsvcBase(step.id);
    if (base == "MSVC2015") dirs.insert(windows_dir + (x64 ? "/system32/" : "/syswow64/"));
  }
  std::size_t removed = 0;
  for (const auto& dir : dirs)
    for (const char* name : kMsvc2015Files) {
      const std::string path = dir + name;
      struct stat st;
      if (stat(path.c_str(), &st) == 0 && WineOwnDll(path) && unlink(path.c_str()) == 0) ++removed;
    }
  return removed;
}


namespace {

std::optional<std::string> ReadSmall(const std::string& path, std::size_t limit) {
  FILE* file = std::fopen(path.c_str(), "rb");
  if (!file) return std::nullopt;
  std::string text;
  char buffer[65536];
  std::size_t got;
  while ((got = std::fread(buffer, 1, sizeof(buffer), file)) > 0) {
    text.append(buffer, got);
    if (text.size() > limit) {
      std::fclose(file);
      return std::nullopt;
    }
  }
  std::fclose(file);
  return text;
}

std::uint32_t Le32(const std::string& data, std::size_t at) {
  return static_cast<std::uint32_t>(static_cast<unsigned char>(data[at])) |
         static_cast<std::uint32_t>(static_cast<unsigned char>(data[at + 1])) << 8 |
         static_cast<std::uint32_t>(static_cast<unsigned char>(data[at + 2])) << 16 |
         static_cast<std::uint32_t>(static_cast<unsigned char>(data[at + 3])) << 24;
}

constexpr char kMsvcSeedBegin[] = "; OrbisDesk: Microsoft's Visual C++ runtime in this prefix (kept by OrbisDesk, do not edit)";
constexpr char kMsvcSeedEnd[] = "; OrbisDesk: end of Microsoft's Visual C++ runtime";

std::string MsvcSeedSection(bool x64, const std::array<unsigned, 4>& v) {
  char text[512];
  std::snprintf(text, sizeof(text),
                "[%s\\SOFTWARE\\Microsoft\\VisualStudio\\14.0\\VC\\Runtimes\\%s]\n\"Installed\"=dword:1\n"
                "\"Major\"=dword:%u\n\"Minor\"=dword:%u\n\"Bld\"=dword:%u\n\"Rbld\"=dword:%u\n"
                "\"Version\"=string:\"v%u.%u.%u.%02u\"\n",
                x64 ? "HKLM" : "HKLM32", x64 ? "x64" : "x86", v[0], v[1], v[2], v[3], v[0], v[1], v[2], v[3]);
  return text;
}

}  // namespace

std::optional<std::array<unsigned, 4>> PeFileVersion(const std::string& path) {
  const auto data = ReadSmall(path, 64u << 20);
  if (!data || data->size() < 64 || data->compare(0, 2, "MZ") != 0) return std::nullopt;
  // VS_FIXEDFILEINFO: dwSignature 0xFEEF04BD, dwStrucVersion, dwFileVersionMS, dwFileVersionLS
  static const char signature[] = "\xBD\x04\xEF\xFE";
  for (std::size_t at = data->find(signature, 0, 4); at != std::string::npos; at = data->find(signature, at + 4, 4)) {
    if (at % 4 || at + 16 > data->size()) continue;
    const std::uint32_t ms = Le32(*data, at + 8), ls = Le32(*data, at + 12);
    return std::array<unsigned, 4>{ms >> 16, ms & 0xffff, ls >> 16, ls & 0xffff};
  }
  return std::nullopt;
}

std::optional<std::array<unsigned, 3>> RegistryMsvcVersion(const std::string& system_reg, bool x64) {
  const std::string key = x64 ? "[software\\\\microsoft\\\\visualstudio\\\\14.0\\\\vc\\\\runtimes\\\\x64]"
                              : "[software\\\\wow6432node\\\\microsoft\\\\visualstudio\\\\14.0\\\\vc\\\\runtimes\\\\x86]";
  std::size_t at = 0;
  while (at < system_reg.size()) {
    std::size_t end = system_reg.find('\n', at);
    if (end == std::string::npos) end = system_reg.size();
    if (end - at >= key.size() && Lower(system_reg.substr(at, key.size())) == key) {
      std::array<unsigned, 3> version{0, 0, 0};
      bool found[3] = {false, false, false};
      static const char* const names[3] = {"\"major\"=dword:", "\"minor\"=dword:", "\"bld\"=dword:"};
      for (at = end + 1; at < system_reg.size() && system_reg[at] != '\n' && system_reg[at] != '['; at = end + 1) {
        end = system_reg.find('\n', at);
        if (end == std::string::npos) end = system_reg.size();
        const std::string line = Lower(system_reg.substr(at, end - at));
        for (int i = 0; i < 3; ++i)
          if (line.rfind(names[i], 0) == 0) {
            version[i] = static_cast<unsigned>(std::strtoul(line.c_str() + std::strlen(names[i]), nullptr, 16));
            found[i] = true;
          }
      }
      if (!found[0] || !found[1] || !found[2]) return std::nullopt;
      return version;
    }
    at = end + 1;
  }
  return std::nullopt;
}

MsvcSeedResult KeepMsvcSeed(const std::string& seed_path, const std::string& windows_dir,
                            const std::string& system_reg_path) {
  MsvcSeedResult result;
  if (seed_path.empty() || windows_dir.empty()) return result;
  // what the section should say: each architecture whose msvcp140.dll is Microsoft's
  std::string section;
  std::array<unsigned, 4> wanted[2];
  bool has[2] = {false, false};
  for (int i = 0; i < 2; ++i) {
    const bool x64 = i == 0;
    const std::string dll = windows_dir + (x64 ? "/system32/" : "/syswow64/") + "msvcp140.dll";
    struct stat st;
    if (stat(dll.c_str(), &st) != 0 || WineOwnDll(dll)) continue;
    const auto version = PeFileVersion(dll);
    if (!version || (*version)[0] != 14) continue;
    wanted[i] = *version;
    has[i] = true;
    section += MsvcSeedSection(x64, *version);
  }
  // the seed with its OrbisDesk section replaced (or removed), the user's lines as they were
  struct stat seed_st;
  const bool exists = stat(seed_path.c_str(), &seed_st) == 0;
  std::string text;
  if (exists) {
    const auto read = ReadSmall(seed_path, 1u << 20);
    if (!read) {
      result.failed = true;
      return result;
    }
    text = *read;
  }
  std::string kept = text;
  const auto begin = kept.find(kMsvcSeedBegin);
  if (begin != std::string::npos) {
    auto end = kept.find(kMsvcSeedEnd, begin);
    end = end == std::string::npos ? kept.size() : kept.find('\n', end);
    kept.erase(begin, end == std::string::npos ? std::string::npos : end + 1 - begin);
  }
  std::string updated = kept;
  if (!section.empty()) {
    if (!updated.empty() && updated.back() != '\n') updated += '\n';
    updated += std::string(kMsvcSeedBegin) + "\n" + section + kMsvcSeedEnd + "\n";
  }
  if (updated != text && (exists || !section.empty())) {
    if (updated.empty() ? unlink(seed_path.c_str()) != 0 : !WriteSynced(seed_path, updated, 0666)) {
      result.failed = true;
      return result;
    }
    result.written = true;
  }
  if (section.empty()) return result;
  result.rearm = result.written;
  // an OrbisDesk update put Wine's value back: apply the seed again
  if (const auto reg = ReadSmall(system_reg_path, 256u << 20))
    for (int i = 0; i < 2; ++i) {
      if (!has[i]) continue;
      const auto live = RegistryMsvcVersion(*reg, i == 0);
      const std::array<unsigned, 3> want{wanted[i][0], wanted[i][1], wanted[i][2]};
      if (!live || *live < want) result.rearm = true;
    }
  return result;
}

}  // namespace orbisdesk
