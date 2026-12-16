// SPDX-License-Identifier: GPL-3.0-or-later
// Which of an Epic account's assets are games to list, and the saved list (/data/orbisdesk/epic/library.txt) that
// shows at once on the next start while Epic is asked again.
//
// SelectGameAssets and IsVisibleGame follow Playden's SelectLibraryAssets and IsVisibleLibraryGame
// (playden-ps5 src/epic/catalog_cache.cpp, GPL-3.0-or-later), without Playden's installed-binding preference.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "epic/api.h"

namespace orbisdesk::epic {

struct LibraryGame {
  std::string catalog_item_id;  // 32 lowercase hex digits
  std::string namespace_id;
  std::string app_name;
  std::string title;
  std::string cover_url;  // portrait art on an Epic image host, or empty
  std::string hero_url;   // landscape art on an Epic image host, or empty
  std::int64_t fetched_at = 0;  // Unix seconds the catalog entry was read
  bool hidden = false;          // not a game to list (IsVisibleGame), kept so it isn't asked again each start
};

// Windows assets joined with the library records: the Unreal Engine marketplace ("ue" namespace), the Mods sandbox
// and malformed IDs left out, one asset per catalog item (the lowest namespace, app name, asset ID and build, so the
// answer's order never matters), sorted by catalog item ID.
std::vector<playden::epic::Asset> SelectGameAssets(const std::vector<playden::epic::Asset>& windows_assets,
                                                   const std::vector<playden::epic::LibraryRecord>& records);

// A base game to list: not DLC, a mod, a digital extra, an engine or plugin, nor a partner store's stub.
bool IsVisibleGame(const playden::epic::CatalogItem& item);

// The saved list's text: "odepic-library 1", then one line per catalog item: ID, namespace, app name, fetched_at,
// hidden (0 or 1), title, cover URL and hero URL, separated by tabs (control characters in a title become spaces).
std::string EncodeLibrary(const std::vector<LibraryGame>& games);
// False when the text is not a saved list of this format; a malformed game line is skipped.
bool DecodeLibrary(std::string_view text, std::vector<LibraryGame>* games);

// How long a catalog entry is kept before it is asked again.
inline constexpr std::int64_t kCatalogRefreshSeconds = 7 * 24 * 3600;

}  // namespace orbisdesk::epic
