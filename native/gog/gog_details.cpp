// SPDX-License-Identifier: GPL-3.0-or-later
// A GOG game's details for its page (gog_details.h).
#include "gog_details.h"

#include <dirent.h>
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>

#include <vector>

#include "gog/installer.h"
#include "gog/plan_file.h"
#include "gog/session.h"

namespace orbisdesk::gog {
namespace {

namespace pg = playden::gog;

}  // namespace

const char* GameDetailsName(GameDetails::Status status) {
  switch (status) {
    case GameDetails::Status::kOk: return "ok";
    case GameDetails::Status::kNotInstallable: return "not_installable";
    case GameDetails::Status::kSignedOut: return "signed_out";
    case GameDetails::Status::kNetwork: return "network";
    case GameDetails::Status::kFailed: return "failed";
    case GameDetails::Status::kCanceled: return "canceled";
  }
  return "unknown";
}

bool RemoveTree(const std::string& path) {
  struct stat st;
  if (lstat(path.c_str(), &st) != 0) return errno == ENOENT;
  if (!S_ISDIR(st.st_mode)) return unlink(path.c_str()) == 0 || errno == ENOENT;
  DIR* dir = opendir(path.c_str());
  if (!dir) return false;
  std::vector<std::string> names;
  while (const dirent* entry = readdir(dir)) {
    const std::string name = entry->d_name;
    if (name != "." && name != "..") names.push_back(name);
  }
  closedir(dir);
  bool ok = true;
  for (const auto& name : names) ok = RemoveTree(path + "/" + name) && ok;
  return (rmdir(path.c_str()) == 0 || errno == ENOENT) && ok;
}

GameDetails FetchGameDetails(Account& account, std::uint64_t product_id, const std::string& language,
                             const std::string& scratch, const std::function<pg::Transport()>& make_transport,
                             const std::atomic<bool>& cancel, const std::function<void(const std::string&)>& log) {
  GameDetails details;
  const auto note = [&](const std::string& line) {
    if (log) log("PWGOG " + line);
  };
  RemoveTree(scratch);
  if (mkdir(scratch.c_str(), 0755) != 0 && errno != EEXIST) {
    details.status = GameDetails::Status::kFailed;
    note("details product=" + std::to_string(product_id) + " result=failed scratch_errno=" + std::to_string(errno));
    return details;
  }
  struct Cleanup {
    const std::string& path;
    ~Cleanup() { RemoveTree(path); }
  } cleanup{scratch};
  pg::GogInstaller::Hooks hooks;
  hooks.make_transport = make_transport;
  hooks.token = [&account](const std::atomic<bool>& stop) {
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
  hooks.invalidate = [&account](std::uint64_t generation, std::string_view) { account.InvalidateToken(generation); };
  hooks.log = [&](const std::string& line) { note(line); };
  pg::GogInstaller installer(hooks);
  pg::GogInstaller::Target target;
  target.product = product_id;
  target.root = scratch;
  target.language = language.empty() ? "english" : language;
  const auto layout = pg::MeasureLayout(scratch);
  const auto planned = installer.Plan(target, layout, cancel);
  using E = pg::GogInstaller::Outcome::Error;
  switch (planned.error) {
    case E::kNone: details.status = GameDetails::Status::kOk; break;
    case E::kCanceled: details.status = GameDetails::Status::kCanceled; break;
    case E::kSignedOut: details.status = GameDetails::Status::kSignedOut; break;
    case E::kNetwork: details.status = GameDetails::Status::kNetwork; break;
    case E::kNoBuild:
      details.status = GameDetails::Status::kNotInstallable;
      details.why = "GOG has no Windows version of this game to download.";
      break;
    case E::kNotOwned:
      details.status = GameDetails::Status::kNotInstallable;
      details.why = "This GOG account doesn't own this game.";
      break;
    default: details.status = GameDetails::Status::kFailed; break;
  }
  if (details.status == GameDetails::Status::kOk) {
    const auto header = pg::ReadPlanHeader(layout.plan);
    if (!header) {
      details.status = GameDetails::Status::kFailed;
    } else {
      details.download_bytes = header->total_compressed;
      details.install_bytes = header->total_size;
      details.generation = header->generation;
      details.build_id = header->build_id;
      details.language = header->language;
      details.products = header->products.size();
      details.product_ids = header->products;
    }
  }
  note("details product=" + std::to_string(product_id) + " result=" + GameDetailsName(details.status) +
       " installer=" + pg::InstallerErrorName(planned.error) + " generation=" + std::to_string(details.generation) +
       " download=" + std::to_string(details.download_bytes) + " install=" + std::to_string(details.install_bytes) +
       " products=" + std::to_string(details.products));
  return details;
}

}  // namespace orbisdesk::gog
