// SPDX-License-Identifier: GPL-3.0-or-later
// The saved GOG library list (gog_library.h).
#include "gog_library.h"

#include <cstdint>

#include "gog/art_url.h"

namespace orbisdesk::gog {
namespace {

constexpr char kHeader[] = "odgog-library 1";

std::vector<std::string_view> Split(std::string_view text, char separator) {
  std::vector<std::string_view> parts;
  std::size_t start = 0;
  for (;;) {
    const std::size_t at = text.find(separator, start);
    if (at == std::string_view::npos) {
      parts.push_back(text.substr(start));
      return parts;
    }
    parts.push_back(text.substr(start, at - start));
    start = at + 1;
  }
}

std::string Field(const std::string& text) {
  std::string out = text;
  for (char& c : out)
    if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = ' ';
  return out;
}

bool ParseUnsigned(std::string_view text, std::uint64_t* out) {
  if (text.empty() || text.size() > 20 || (text.size() > 1 && text[0] == '0')) return false;
  std::uint64_t value = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') return false;
    const std::uint64_t digit = static_cast<std::uint64_t>(c - '0');
    if (value > (UINT64_MAX - digit) / 10) return false;
    value = value * 10 + digit;
  }
  *out = value;
  return true;
}

bool ParseTime(std::string_view text, std::int64_t* out) {
  std::uint64_t value = 0;
  if (!ParseUnsigned(text, &value) || value > static_cast<std::uint64_t>(INT64_MAX)) return false;
  *out = static_cast<std::int64_t>(value);
  return true;
}

bool Blank(std::string_view text) { return text.find_first_not_of(" \t") == std::string_view::npos; }

}  // namespace

bool IsGogImageUrl(std::string_view url) { return playden::gog::IsArtUrl(url); }

std::string EncodeLibrary(const std::vector<LibraryGame>& games) {
  std::string out(kHeader);
  out += '\n';
  for (const auto& game : games)
    out += std::to_string(game.product_id) + '\t' + std::to_string(game.fetched_at) + '\t' + (game.hidden ? "1" : "0") +
           '\t' + Field(game.title) + '\t' + Field(game.developer) + '\t' + Field(game.cover_url) + '\t' +
           Field(game.hero_url) + '\t' + Field(game.etag) + '\n';
  return out;
}

bool DecodeLibrary(std::string_view text, std::vector<LibraryGame>* games) {
  const auto lines = Split(text, '\n');
  if (lines.empty() || lines[0] != kHeader) return false;
  std::vector<LibraryGame> out;
  for (std::size_t i = 1; i < lines.size(); ++i) {
    if (lines[i].empty()) continue;
    const auto parts = Split(lines[i], '\t');
    LibraryGame game;
    if (parts.size() != 8 || !ParseUnsigned(parts[0], &game.product_id) || game.product_id == 0 ||
        !ParseTime(parts[1], &game.fetched_at) || (parts[2] != "0" && parts[2] != "1") || Blank(parts[3]))
      continue;
    game.hidden = parts[2] == "1";
    game.title = std::string(parts[3]);
    game.developer = std::string(parts[4]);
    if (IsGogImageUrl(parts[5])) game.cover_url = std::string(parts[5]);
    if (IsGogImageUrl(parts[6])) game.hero_url = std::string(parts[6]);
    game.etag = std::string(parts[7]);
    out.push_back(std::move(game));
  }
  *games = std::move(out);
  return true;
}

}  // namespace orbisdesk::gog
