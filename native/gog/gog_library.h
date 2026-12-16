// SPDX-License-Identifier: GPL-3.0-or-later
// A GOG account's games to list, and the saved list (/data/orbisdesk/gog/library.txt) that shows at once on the next
// start while GOG is asked again. GOG says which products the account owns (embed.gog.com); each one's title and art
// come from GOG's games database (gamesdb.gog.com), whose answer also says whether it is a game to list
// (playden::gog::ParseProduct: not DLC, not hidden, with a Windows build).
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace orbisdesk::gog {

struct LibraryGame {
  std::uint64_t product_id = 0;
  std::string title;
  std::string developer;
  std::string cover_url;  // portrait art on GOG's image host, or empty
  std::string hero_url;   // landscape art on GOG's image host, or empty
  std::string etag;       // the games database's, sent back on the next read
  std::int64_t fetched_at = 0;  // Unix seconds the entry was read
  bool hidden = false;          // not a game to list, kept so it isn't asked again each start
};

// The saved list's text: "odgog-library 1", then one line per product: ID, fetched_at, hidden (0 or 1), title,
// developer, cover URL, hero URL and etag, separated by tabs (control characters in a text become spaces).
std::string EncodeLibrary(const std::vector<LibraryGame>& games);
// False when the text is not a saved list of this format; a malformed game line is skipped.
bool DecodeLibrary(std::string_view text, std::vector<LibraryGame>* games);

// The art URLs a saved list may hold: playden::gog::IsArtUrl's (a cover or hero on GOG's image host).
bool IsGogImageUrl(std::string_view url);

// How long a games-database entry is kept before it is asked again (with its etag, so an unchanged one costs little).
inline constexpr std::int64_t kProductRefreshSeconds = 7 * 24 * 3600;

}  // namespace orbisdesk::gog
