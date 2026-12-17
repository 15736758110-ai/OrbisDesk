// SPDX-License-Identifier: GPL-3.0-or-later
#include "epic_details.h"

#include "epic/client_config.h"
#include "epic/manifest.h"
#include "epic/path_rules.h"
#include "platform/secret.h"

#include <map>

namespace orbisdesk::epic {
namespace pe = playden::epic;

const char* GameDetailsName(GameDetails::Status status) {
  switch (status) {
    case GameDetails::Status::kOk: return "ok";
    case GameDetails::Status::kNotInstallable: return "not_installable";
    case GameDetails::Status::kSignedOut: return "signed_out";
    case GameDetails::Status::kNetwork: return "network";
    case GameDetails::Status::kFailed: return "failed";
    case GameDetails::Status::kCanceled: return "canceled";
  }
  return "?";
}

namespace {
constexpr char kNoWindows[] = "Epic has no Windows version of this game to install.";
constexpr char kPartnerLauncher[] = "This game uses a separate launcher and can't be installed here.";

// The owned DLC an install of `game` takes, as the installer chooses them (epic/installer.cpp): the Windows assets its
// catalog lists, and the owned items in its namespace whose own catalog item names it as their main game; each one's
// live build measured over every file. A DLC with no live build (404) is left out, as the installer leaves it out.
// False when Epic didn't answer.
bool OwnedDlc(pe::Transport& http, const pe::ClientConfig& config, const pe::CatalogItem& game,
              const std::string& namespace_id, const std::string& token, const std::atomic<bool>& cancel,
              std::vector<GameDetails::Dlc>* out) {
  const auto assets = pe::FetchWindowsAssets(http, config, token, cancel);
  if (assets.status != pe::ApiStatus::kOk) return false;
  std::vector<std::string> known;
  std::map<std::string, std::string> titles;
  for (const auto& candidate : pe::UnlistedDlcCandidates(game, namespace_id, assets.assets)) {
    auto item = pe::FetchCatalogItem(http, config, candidate.namespace_id, candidate.catalog_item_id, token, "US",
                                     "en-US", cancel);
    if (item.status == pe::ApiStatus::kNotFound) continue;
    if (item.status != pe::ApiStatus::kOk) return false;
    if (pe::IsDlcOf(item.item, game)) {
      known.push_back(candidate.catalog_item_id);
      titles[candidate.catalog_item_id] = item.item.title;
    }
  }
  for (const auto& asset : pe::OwnedDlcAssets(game, assets.assets, {}, known)) {
    if (cancel) return false;
    auto where = pe::FetchManifestLocation(http, config, asset.namespace_id, asset.catalog_item_id, asset.app_name,
                                           token, cancel);
    if (where.status == pe::ApiStatus::kNotFound) continue;  // owned, but nothing to install
    if (where.status != pe::ApiStatus::kOk) return false;
    auto raw = pe::DownloadVerifiedManifest(http, config, where.location, cancel);
    if (raw.status != pe::ApiStatus::kOk) {
      where.location.WipeSecrets();
      return false;
    }
    pe::Manifest manifest;
    const auto parsed = pe::ParseManifest(raw.bytes.data(), raw.bytes.size(), where.location.secrets, &manifest);
    where.location.WipeSecrets();
    raw.bytes = {};
    if (parsed != pe::ManifestStatus::kOk) return false;
    GameDetails::Dlc dlc;
    dlc.catalog_item_id = asset.catalog_item_id;
    dlc.build_version = where.location.build_version;
    const auto sizes = pe::MeasureManifestSelection(manifest);
    dlc.download_bytes = sizes.download_bytes;
    dlc.install_bytes = sizes.install_bytes;
    if (titles.count(asset.catalog_item_id)) {
      dlc.title = titles[asset.catalog_item_id];
    } else {  // its title, when Epic describes it (not a reason to fail)
      auto item = pe::FetchCatalogItem(http, config, asset.namespace_id, asset.catalog_item_id, token, "US", "en-US",
                                       cancel);
      if (item.status == pe::ApiStatus::kOk) dlc.title = item.item.title;
    }
    out->push_back(std::move(dlc));
  }
  return true;
}

GameDetails::Status FromApi(pe::ApiStatus status) {
  return status == pe::ApiStatus::kNetwork ? GameDetails::Status::kNetwork : GameDetails::Status::kFailed;
}
}  // namespace

GameDetails FetchGameDetails(Account& account, const std::string& namespace_id, const std::string& catalog_item_id,
                             const std::string& app_name, const pe::Transport& transport,
                             const std::atomic<bool>& cancel, const std::function<void(const std::string&)>& log) {
  GameDetails out;
  const auto say = [&](const std::string& line) {
    if (log) log(line);
  };
  const auto done = [&](GameDetails::Status status, const char* step, const std::string& why = {}) {
    out.status = cancel ? GameDetails::Status::kCanceled : status;
    out.why = why;
    say(std::string("PWEPIC details result=") + GameDetailsName(out.status) + " step=" + step);
    return out;
  };
  if (namespace_id.empty() || catalog_item_id.empty() || app_name.empty())
    return done(GameDetails::Status::kFailed, "ids");
  const pe::ClientConfig config = pe::ClientConfig::Default();
  pe::Transport http = transport;
  // a token Epic refuses is refreshed once, as the installer does
  for (int attempt = 0; attempt < 2; ++attempt) {
    WorkToken work = account.Token(cancel);
    switch (work.status) {
      case WorkToken::Status::kOk: break;
      case WorkToken::Status::kSignedOut: return done(GameDetails::Status::kSignedOut, "token");
      case WorkToken::Status::kCanceled: return done(GameDetails::Status::kCanceled, "token");
      case WorkToken::Status::kNetwork: return done(GameDetails::Status::kNetwork, "token");
    }
    auto catalog = pe::FetchCatalogItem(http, config, namespace_id, catalog_item_id, work.token, "US", "en-US", cancel);
    if (catalog.status == pe::ApiStatus::kUnauthorized && attempt == 0) {
      account.InvalidateToken(work.generation);
      continue;
    }
    if (catalog.status == pe::ApiStatus::kNotFound) return done(GameDetails::Status::kNotInstallable, "catalog", kNoWindows);
    if (catalog.status != pe::ApiStatus::kOk) return done(FromApi(catalog.status), "catalog");
    if (!catalog.item.third_party_store.empty())
      return done(GameDetails::Status::kNotInstallable, "partner_launcher", kPartnerLauncher);
    out.can_run_offline = catalog.item.can_run_offline;
    out.ownership_token = catalog.item.requires_ownership_token;
    out.developer = catalog.item.developer;

    auto where = pe::FetchManifestLocation(http, config, namespace_id, catalog_item_id, app_name, work.token, cancel);
    if (where.status == pe::ApiStatus::kUnauthorized && attempt == 0) {
      account.InvalidateToken(work.generation);
      continue;
    }
    if (where.status == pe::ApiStatus::kNotFound) return done(GameDetails::Status::kNotInstallable, "manifest_location", kNoWindows);
    if (where.status != pe::ApiStatus::kOk) return done(FromApi(where.status), "manifest_location");
    out.build_version = where.location.build_version;

    auto raw = pe::DownloadVerifiedManifest(http, config, where.location, cancel);
    if (raw.status != pe::ApiStatus::kOk) {
      where.location.WipeSecrets();
      return done(FromApi(raw.status), "manifest");
    }
    pe::Manifest manifest;
    const auto parsed = pe::ParseManifest(raw.bytes.data(), raw.bytes.size(), where.location.secrets, &manifest);
    where.location.WipeSecrets();
    raw.bytes = {};
    if (parsed != pe::ManifestStatus::kOk) return done(GameDetails::Status::kFailed, "manifest_parse");
    if (manifest.meta.launch_exe.empty()) return done(GameDetails::Status::kNotInstallable, "launch_exe", kNoWindows);
    out.launch_exe = manifest.meta.launch_exe;
    for (auto& c : out.launch_exe)
      if (c == '\\') c = '/';
    out.installer_only =
        !catalog.item.process_names.empty() && !pe::ManifestHasProgram(manifest, catalog.item.process_names);
    const auto sizes = pe::MeasureManifestSelection(manifest);
    out.download_bytes = out.base_download_bytes = sizes.download_bytes;
    out.install_bytes = out.base_install_bytes = sizes.install_bytes;
    out.files = manifest.files.size();
    manifest = pe::Manifest{};
    out.dlc_failed = !OwnedDlc(http, config, catalog.item, namespace_id, work.token, cancel, &out.dlc);
    if (out.dlc_failed) out.dlc.clear();
    for (const auto& d : out.dlc) {
      out.download_bytes += d.download_bytes;
      out.install_bytes += d.install_bytes;
    }
    out.status = GameDetails::Status::kOk;
    say("PWEPIC details result=ok download=" + std::to_string(out.download_bytes) +
        " install=" + std::to_string(out.install_bytes) + " files=" + std::to_string(out.files) +
        " can_run_offline=" + (out.can_run_offline ? "1" : "0") +
        " ownership_token=" + (out.ownership_token ? "1" : "0") + " installer_only=" + (out.installer_only ? "1" : "0") + " dlc=" + std::to_string(out.dlc.size()) +
        " dlc_failed=" + (out.dlc_failed ? "1" : "0"));
    return out;
  }
  return done(GameDetails::Status::kFailed, "unauthorized");
}

}  // namespace orbisdesk::epic
