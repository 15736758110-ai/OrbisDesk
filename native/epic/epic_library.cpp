// SPDX-License-Identifier: GPL-3.0-or-later
// Epic library selection and the saved list (epic_library.h).
#include "epic_library.h"

#include <algorithm>
#include <map>
#include <tuple>
#include <utility>

namespace orbisdesk::epic {
namespace {

using playden::epic::Asset;
using playden::epic::CatalogItem;
using playden::epic::LibraryRecord;

constexpr std::string_view kHeader = "odepic-library 1";

std::string Lower(std::string_view text) {
  std::string out(text);
  for (char& c : out)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return out;
}

bool ValidCatalogId(std::string_view id) {
  if (id.size() != 32) return false;
  for (const char c : id)
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  return true;
}

// A namespace or app name is an identifier, never a path or a line: 1..128 of [A-Za-z0-9._-:].
bool SafeName(std::string_view name) {
  if (name.empty() || name.size() > 128) return false;
  for (const char c : name)
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '_' ||
          c == '-' || c == ':'))
      return false;
  return true;
}

bool HasCategory(const CatalogItem& item, std::string_view name) {
  for (const auto& path : item.categories) {
    const std::string lower = Lower(path);
    if (lower == name || (lower.size() > name.size() && lower.compare(0, name.size(), name) == 0 &&
                          lower[name.size()] == '/'))
      return true;
  }
  return false;
}

bool Blank(std::string_view text) {
  for (const char c : text)
    if (c != ' ' && c != '\t') return false;
  return true;
}

// A field of the saved list: no tab, CR or LF, no other control characters.
std::string Field(std::string_view text) {
  std::string out(text);
  for (char& c : out)
    if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = ' ';
  return out;
}

std::vector<std::string_view> Split(std::string_view line, char separator) {
  std::vector<std::string_view> parts;
  std::size_t start = 0;
  for (;;) {
    const std::size_t at = line.find(separator, start);
    parts.push_back(line.substr(start, at == std::string_view::npos ? std::string_view::npos : at - start));
    if (at == std::string_view::npos) break;
    start = at + 1;
  }
  return parts;
}

bool ParseInt(std::string_view text, std::int64_t* value) {
  if (text.empty() || text.size() > 18) return false;
  std::int64_t out = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') return false;
    out = out * 10 + (c - '0');
  }
  *value = out;
  return true;
}

}  // namespace

std::vector<Asset> SelectGameAssets(const std::vector<Asset>& windows_assets, const std::vector<LibraryRecord>& records) {
  std::map<std::tuple<std::string, std::string, std::string>, std::string> exact_sandbox;
  std::map<std::pair<std::string, std::string>, std::string> item_sandbox;
  for (const auto& record : records) {
    const std::string id = Lower(record.catalog_item_id);
    if (!record.app_name.empty()) exact_sandbox[{record.namespace_id, id, record.app_name}] = record.sandbox_type;
    if (!record.sandbox_type.empty()) item_sandbox[{record.namespace_id, id}] = record.sandbox_type;
  }
  std::map<std::string, std::vector<Asset>> by_item;
  for (const auto& raw : windows_assets) {
    Asset asset = raw;
    asset.catalog_item_id = Lower(asset.catalog_item_id);
    if (!ValidCatalogId(asset.catalog_item_id) || !SafeName(asset.namespace_id) || !SafeName(asset.app_name) ||
        Lower(asset.namespace_id) == "ue")
      continue;
    std::string sandbox;
    if (const auto it = exact_sandbox.find({asset.namespace_id, asset.catalog_item_id, asset.app_name});
        it != exact_sandbox.end())
      sandbox = it->second;
    else if (const auto it2 = item_sandbox.find({asset.namespace_id, asset.catalog_item_id}); it2 != item_sandbox.end())
      sandbox = it2->second;
    if (Lower(sandbox) == "mods") continue;
    by_item[asset.catalog_item_id].push_back(std::move(asset));
  }
  std::vector<Asset> out;
  for (auto& [id, group] : by_item) {
    out.push_back(*std::min_element(group.begin(), group.end(), [](const Asset& a, const Asset& b) {
      return std::tie(a.namespace_id, a.app_name, a.asset_id, a.build_version) <
             std::tie(b.namespace_id, b.app_name, b.asset_id, b.build_version);
    }));
  }
  return out;
}

bool IsVisibleGame(const CatalogItem& item) {
  if (!ValidCatalogId(Lower(item.id)) || Blank(item.title)) return false;
  if (Lower(item.namespace_id) == "ue") return false;
  if (item.is_dlc()) return false;
  if (!item.third_party_store.empty()) return false;
  for (const char* hidden : {"mods", "digitalextras", "engines", "plugins", "projects", "assets", "codeplugins"})
    if (HasCategory(item, hidden)) return false;
  if (HasCategory(item, "addons") && !HasCategory(item, "games")) return false;
  return true;
}

std::string EncodeLibrary(const std::vector<LibraryGame>& games) {
  std::string out(kHeader);
  out += '\n';
  for (const auto& game : games) {
    out += Field(game.catalog_item_id) + '\t' + Field(game.namespace_id) + '\t' + Field(game.app_name) + '\t' +
           std::to_string(game.fetched_at) + '\t' + (game.hidden ? "1" : "0") + '\t' + Field(game.title) + '\t' + Field(game.cover_url) + '\t' +
           Field(game.hero_url) + '\n';
  }
  return out;
}

bool DecodeLibrary(std::string_view text, std::vector<LibraryGame>* games) {
  auto lines = Split(text, '\n');
  if (lines.empty() || lines[0] != kHeader) return false;
  std::vector<LibraryGame> out;
  for (std::size_t i = 1; i < lines.size(); ++i) {
    if (lines[i].empty()) continue;
    const auto parts = Split(lines[i], '\t');
    LibraryGame game;
    if (parts.size() != 8 || !ValidCatalogId(parts[0]) || !SafeName(parts[1]) || !SafeName(parts[2]) ||
        !ParseInt(parts[3], &game.fetched_at) || (parts[4] != "0" && parts[4] != "1") || Blank(parts[5]))
      continue;
    game.catalog_item_id = std::string(parts[0]);
    game.namespace_id = std::string(parts[1]);
    game.app_name = std::string(parts[2]);
    game.hidden = parts[4] == "1";
    game.title = std::string(parts[5]);
    if (playden::epic::IsAllowedEpicImageUrl(parts[6])) game.cover_url = std::string(parts[6]);
    if (playden::epic::IsAllowedEpicImageUrl(parts[7])) game.hero_url = std::string(parts[7]);
    out.push_back(std::move(game));
  }
  *games = std::move(out);
  return true;
}

}  // namespace orbisdesk::epic
