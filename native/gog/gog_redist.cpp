// SPDX-License-Identifier: GPL-3.0-or-later
// A GOG game's redistributables on its first Play (gog_redist.h).
#include "gog_redist.h"

#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>

namespace orbisdesk::gog {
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

// MSVC<year>[_x64]: the year, or 0
int MsvcYear(const std::string& lower) {
  if (!StartsWith(lower, "msvc") || lower.size() < 8) return 0;
  int year = 0;
  for (std::size_t i = 4; i < 8; ++i) {
    if (lower[i] < '0' || lower[i] > '9') return 0;
    year = year * 10 + (lower[i] - '0');
  }
  return year;
}

bool Clean(const std::string& text) { return text.find_first_of("\t\r\n") == std::string::npos; }

std::string Backslashes(std::string path) {
  for (auto& c : path)
    if (c == '/') c = '\\';
  return path;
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

}  // namespace

RedistChoice ChooseRedist(const std::string& id, const std::string& gog_arguments) {
  const std::string lower = Lower(id);
  RedistChoice choice;
  const auto run = [&](const std::string& arguments) {
    choice.run = true;
    choice.arguments = arguments;
    return choice;
  };
  const auto skip = [&](const char* reason) {
    choice.reason = reason;
    return choice;
  };
  if (const int year = MsvcYear(lower)) {
    // GOG's switches for 2005 run "VCREDI~3.EXE" inside the package: the short name Windows gives, not Wine's
    if (year == 2005) return run("/q");
    if (year == 2008) return run(gog_arguments);
    return skip("builtin");
  }
  if (StartsWith(lower, "directx") || StartsWith(lower, "ue4redist")) return skip("builtin");
  // .NET (Core) 3.1 and .NET 5+ desktop runtimes: Wine Mono is only the .NET Framework
  if (StartsWith(lower, "dotnetcore") || StartsWith(lower, "dotnetdesktopruntime")) return run(gog_arguments);
  if (StartsWith(lower, "dotnet") || StartsWith(lower, "xna")) return skip("mono");
  if (StartsWith(lower, "physx") || lower == "openal") return run(gog_arguments);
  if (lower == "isi") return skip("native");
  return skip("unknown");
}

std::vector<RedistStep> PlanRedists(const InstallRecord& record) {
  std::vector<RedistStep> steps;
  for (const auto& redist : record.redist) {
    RedistStep step;
    step.id = redist.id;
    step.program = redist.program;
    if (!redist.skip.empty()) {
      step.reason = redist.skip;
    } else {
      const auto choice = ChooseRedist(redist.id, redist.arguments);
      step.run = choice.run;
      step.reason = choice.reason;
      step.arguments = choice.run ? choice.arguments : redist.arguments;
    }
    steps.push_back(std::move(step));
  }
  return steps;
}

bool RedistResultFinal(const RedistResult& result) { return result.result != "busy"; }

bool RedistResultOk(const RedistResult& result) {
  return result.result == "installed" || result.result == "already";
}

std::optional<RedistDone> DecodeRedistDone(const std::string& text) {
  const auto first = text.find('\n');
  if (first == std::string::npos || text.compare(0, first, kRedistDoneHeader) != 0) return std::nullopt;
  RedistDone done;
  std::size_t at = first + 1;
  while (at < text.size()) {
    auto end = text.find('\n', at);
    if (end == std::string::npos) break;  // a torn last line: steam-open was stopped while writing it
    std::string line = text.substr(at, end - at);
    at = end + 1;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (StartsWith(line, "prefix=")) {
      done.prefix_id = line.substr(7);
      continue;
    }
    const auto tab = line.find('\t');
    const auto tab2 = tab == std::string::npos ? tab : line.find('\t', tab + 1);
    if (tab2 == std::string::npos || tab == 0) continue;
    RedistResult result;
    result.result = line.substr(tab + 1, tab2 - tab - 1);
    const std::string code = line.substr(tab2 + 1);
    char* stop = nullptr;
    const unsigned long value = std::strtoul(code.c_str(), &stop, 10);
    if (code.empty() || !stop || *stop) continue;
    result.code = static_cast<std::uint32_t>(value);
    if (result.result.empty()) continue;
    done.results[line.substr(0, tab)] = result;
  }
  return done;
}

std::optional<RedistDone> ReadRedistDone(const std::string& root) {
  FILE* file = std::fopen((root + "/" + kRedistDoneName).c_str(), "rb");
  if (!file) return std::nullopt;
  std::string text;
  char buffer[4096];
  std::size_t got;
  while ((got = std::fread(buffer, 1, sizeof(buffer), file)) > 0 && text.size() < 65536) text.append(buffer, got);
  std::fclose(file);
  return DecodeRedistDone(text);
}

std::vector<RedistStep> PendingRedists(const std::vector<RedistStep>& steps, const std::optional<RedistDone>& done,
                                       const std::string& prefix_id) {
  // results from another prefix (OrbisDesk's data deleted, a new install) count for nothing
  const bool same_prefix = done && !prefix_id.empty() && done->prefix_id == prefix_id;
  std::vector<RedistStep> pending;
  for (const auto& step : steps) {
    if (!step.run) continue;
    if (same_prefix) {
      const auto found = done->results.find(step.id);
      if (found != done->results.end() && RedistResultFinal(found->second)) continue;
    }
    pending.push_back(step);
  }
  return pending;
}

std::string RedistPlanText(const std::vector<RedistStep>& pending, const std::string& windows_root) {
  std::string root = windows_root;
  while (!root.empty() && root.back() == '\\') root.pop_back();
  std::string text = std::string(kRedistPlanHeader) + "\n";
  for (const auto& step : pending) {
    if (!step.run || step.program.empty() || root.empty()) continue;
    const std::string program = root + "\\" + Backslashes(step.program);
    const auto slash = program.rfind('\\');
    const std::string folder = program.substr(0, slash);
    std::string image, command;
    if (EndsWith(Lower(program), ".msi")) {
      // a package is no program: Windows Installer opens it, as for a double click
      image = "C:\\windows\\system32\\msiexec.exe";
      command = "msiexec.exe /i \"" + program + "\"";
    } else {
      image = program;
      command = "\"" + program + "\"";
    }
    if (!step.arguments.empty()) command += " " + step.arguments;
    if (!Clean(step.id) || !Clean(image) || !Clean(command) || !Clean(folder)) continue;
    text += "run\t" + step.id + "\t" + image + "\t" + command + "\t" + folder + "\n";
  }
  return text;
}

bool WriteRedistPlan(const std::string& root, const std::string& text) {
  return WriteFileSynced(root + "/" + kRedistPlanName, text);
}

std::string RedistSummary(const std::vector<RedistStep>& steps, const std::optional<RedistDone>& done,
                          const std::string& prefix_id) {
  if (steps.empty()) return "";
  const bool same_prefix = done && !prefix_id.empty() && done->prefix_id == prefix_id;
  std::size_t installed = 0, failed = 0, waiting = 0, not_needed = 0, not_run = 0;
  for (const auto& step : steps) {
    if (!step.run) {
      ++(step.reason == "builtin" || step.reason == "mono" || step.reason == "native" ? not_needed : not_run);
      continue;
    }
    const RedistResult* result = nullptr;
    if (same_prefix) {
      const auto found = done->results.find(step.id);
      if (found != done->results.end()) result = &found->second;
    }
    if (!result || !RedistResultFinal(*result)) ++waiting;
    else if (RedistResultOk(*result)) ++installed;
    else ++failed;
  }
  std::string text;
  const auto part = [&](std::size_t count, const char* what) {
    if (!count) return;
    if (!text.empty()) text += "  \xc2\xb7  ";
    text += std::to_string(count) + " " + what;
  };
  part(installed, "installed");
  part(failed, "failed");
  part(waiting, "at the next start");
  part(not_needed, "not needed");
  part(not_run, "not run");
  return text;
}

}  // namespace orbisdesk::gog
