// SPDX-License-Identifier: GPL-3.0-or-later
#include "epic_details.h"

#include "epic/client_config.h"
#include "epic/manifest.h"
#include "epic/path_rules.h"
#include "platform/secret.h"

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
    out.download_bytes = sizes.download_bytes;
    out.install_bytes = sizes.install_bytes;
    out.files = manifest.files.size();
    out.status = GameDetails::Status::kOk;
    say("PWEPIC details result=ok download=" + std::to_string(out.download_bytes) +
        " install=" + std::to_string(out.install_bytes) + " files=" + std::to_string(out.files) +
        " can_run_offline=" + (out.can_run_offline ? "1" : "0") +
        " ownership_token=" + (out.ownership_token ? "1" : "0") + " installer_only=" + (out.installer_only ? "1" : "0"));
    return out;
  }
  return done(GameDetails::Status::kFailed, "unauthorized");
}

}  // namespace orbisdesk::epic
