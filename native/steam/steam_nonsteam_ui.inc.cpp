// SPDX-License-Identifier: GPL-3.0-or-later
// Included by steam_bigpicture.inc.cpp after the shell's helpers: adding, editing, removing and starting
// non-Steam games (docs/STEAM_BIG_PICTURE.md, the approved review of 2026-11-25). The list itself is
// steam_nonsteam.cpp's; this file is the screens. Logs carry counts and outcomes only.

// when a game was last started from Big Picture, as the page says it
std::string PlayedWhen(std::uint64_t when) {
  const auto now = static_cast<std::uint64_t>(time(nullptr));
  const std::uint64_t days = now > when ? (now - when) / 86400 : 0;
  return days == 0 ? "Today" : days == 1 ? "Yesterday" : std::to_string(days) + " days ago";
}

// ---- covers: the store's art by name, an image on the console, or the plain tile ----
struct CoverPick {
  int kind = 2;  // 0 found by name (Steam's store, else Wikipedia), 1 file, 2 plain
  std::uint32_t app = 0;
  std::string provider;  // with kind 0: "steam" or "wikipedia"
  std::vector<std::uint32_t> pixels;
};

const char* ProviderLabel(const CoverPick& pick) {
  return pick.provider == "wikipedia" ? "FROM WIKIPEDIA" : "FROM STEAM'S STORE";
}

long FetchUrl(steam::HttpClient& http, const std::string& url, std::vector<std::uint8_t>* body, std::size_t limit,
              const char* user_agent = nullptr) {
  steam::HttpRequest request;
  request.url = url;
  if (user_agent) request.headers.push_back({"User-Agent", user_agent});
  request.timeout_ms = 12'000;
  request.max_response_bytes = limit;
  const std::atomic<bool> cancel{false};
  auto response = http.Perform(request, cancel);
  if (!response.ok()) return 0;
  if (response.status_code == 200) *body = std::move(response.body);
  return response.status_code;
}

// Up to `most` store matches for `name`, each with its cover drawn (the library cover, else the header
// letterboxed). Only full games whose store name is the term's count (hardware 2026-11-26: a game not sold on
// Steam took three other games' DLC covers); none is better than another game's art. Matches without art are
// left out.
std::vector<CoverPick> StoreCovers(Shell& shell, const std::string& name, const std::string& program, bool named,
                                   int most) {
  std::vector<CoverPick> picks;
  steam::HttpClient http(shell.context.ca);
  std::vector<std::uint8_t> body;
  // each term in turn until one has a match: api.steampowered.com's search, else the store's own; then the
  // store's type and name of each result (GetItems, with the art)
  const auto terms = orbisdesk::StoreSearchTerms(name, program, named);
  std::vector<std::uint32_t> apps;
  std::map<std::uint32_t, orbisdesk::Covers::StoreArt> art;
  int tried = 0, results = 0, not_games = 0, other_names = 0;
  long suggest_status = 0, search_status = 0, items_status = 0;
  for (const auto& term : terms) {
    ++tried;
    body.clear();
    suggest_status = FetchUrl(http, orbisdesk::StoreSuggestUrl(term), &body, 1 << 20);
    std::vector<std::uint32_t> found;
    if (suggest_status == 200) found = orbisdesk::ParseStoreSuggest(std::string(body.begin(), body.end()));
    if (suggest_status != 200) {
      body.clear();
      search_status = FetchUrl(http, orbisdesk::StoreSearchUrl(term), &body, 1 << 20);
      if (search_status == 200)
        for (const auto& match : orbisdesk::ParseStoreSearch(std::string(body.begin(), body.end()))) found.push_back(match.first);
    }
    if (found.empty()) continue;
    results += static_cast<int>(found.size());
    body.clear();
    items_status = FetchUrl(http, orbisdesk::Covers::StoreItemsUrl(found), &body, 1 << 20);
    if (items_status != 200) continue;
    for (auto& [app, entry] : orbisdesk::Covers::ParseStoreItems(std::string(body.begin(), body.end()))) art[app] = entry;
    for (const auto app : found) {
      const auto item = art.find(app);
      if (item == art.end()) continue;
      if (item->second.type != orbisdesk::Covers::kStoreGame) {
        ++not_games;
        continue;
      }
      if (!orbisdesk::CoverNameMatches(name, program, named, item->second.name)) {
        ++other_names;
        continue;
      }
      if (static_cast<int>(apps.size()) < most) apps.push_back(app);
    }
    if (!apps.empty()) break;
  }
  note("PWSTEAM nonsteam cover_search named=%d terms=%zu tried=%d suggest=%ld search=%ld items=%ld results=%d "
       "not_games=%d other_names=%d apps=%zu",
       named, terms.size(), tried, suggest_status, search_status, items_status, results, not_games, other_names,
       apps.size());
  if (apps.empty()) return picks;
  for (const auto app : apps) {
    const auto found = art.find(app);
    if (found == art.end()) continue;
    CoverPick pick;
    pick.kind = 0;
    pick.app = app;
    pick.provider = "steam";
    for (int landscape = 0; landscape < 2 && pick.pixels.empty(); ++landscape) {
      const std::string& url = landscape ? found->second.header : found->second.library;
      if (url.empty()) continue;
      body.clear();
      if (FetchUrl(http, url, &body, 4 << 20) != 200) continue;
      const bool ok = landscape ? orbisdesk::Covers::DecodeLandscape(body.data(), body.size(), &pick.pixels)
                                : orbisdesk::Covers::Decode(body.data(), body.size(), &pick.pixels);
      if (!ok) pick.pixels.clear();
    }
    if (!pick.pixels.empty()) picks.push_back(std::move(pick));
  }
  return picks;
}

// Wikipedia's article image for the game (orbisdesk::ParseWikipediaCovers says which articles count): for each of
// WikipediaTerms (or the one term the user typed), the term's own article (its title, "<term> (video game)",
// redirects followed), then the search; until one has a match. Since 2026-11-29 asked for every game, not only when
// Steam's store had none.
std::vector<CoverPick> WikipediaCovers(Shell& shell, const std::string& name, const std::string& program, bool named,
                                       int most, const std::string& typed = "") {
  std::vector<CoverPick> picks;
  steam::HttpClient http(shell.context.ca);
  std::vector<std::uint8_t> body;
  const auto terms = typed.empty() ? orbisdesk::WikipediaTerms(name, program, named) : std::vector<std::string>{typed};
  int tried = 0, requests = 0, articles = 0, images = 0;
  long status = 0, image_status = 0;
  for (const auto& term : terms) {
    ++tried;
    for (int search = 0; search < 2 && picks.empty(); ++search) {
      body.clear();
      ++requests;
      status = FetchUrl(http, search ? orbisdesk::WikipediaSearchUrl(term) : orbisdesk::WikipediaTitleUrl(term), &body, 1 << 20,
                        orbisdesk::kWikimediaUserAgent);
      if (status != 200) continue;
      const auto covers = orbisdesk::ParseWikipediaCovers(std::string(body.begin(), body.end()), typed.empty() ? name : typed,
                                                          program, named || !typed.empty(), term);
      articles += static_cast<int>(covers.size());
      for (const auto& cover : covers) {
        if (static_cast<int>(picks.size()) >= most) break;
        body.clear();
        ++images;
        image_status = FetchUrl(http, cover.image, &body, 4 << 20, orbisdesk::kWikimediaUserAgent);
        if (image_status != 200) continue;
        CoverPick pick;
        pick.kind = 0;
        pick.provider = "wikipedia";
        // a box cover is portrait; anything wider is letterboxed like a store header
        const bool portrait = cover.width > 0 && cover.height * 5 >= cover.width * 6;
        const bool ok = portrait ? orbisdesk::Covers::Decode(body.data(), body.size(), &pick.pixels)
                                 : orbisdesk::Covers::DecodeLandscape(body.data(), body.size(), &pick.pixels);
        if (ok) picks.push_back(std::move(pick));
      }
    }
    if (!picks.empty()) break;
  }
  note("PWSTEAM nonsteam wiki_search named=%d typed=%d terms=%zu tried=%d requests=%d status=%ld articles=%d images=%d "
             "image_status=%ld covers=%zu",
             named, !typed.empty(), terms.size(), tried, requests, status, articles, images, image_status, picks.size());
  return picks;
}

// The images whose name says "cover" in the game's folder (orbisdesk::FindLocalCovers), drawn as a tile
std::vector<CoverPick> LocalCovers(const orbisdesk::NonSteamGame& game, int most) {
  std::vector<CoverPick> picks;
  const auto paths = orbisdesk::FindLocalCovers(game.program);
  for (const auto& path : paths) {
    if (static_cast<int>(picks.size()) >= most) break;
    std::string bytes;
    int error = 0;
    CoverPick pick;
    pick.kind = 1;
    pick.provider = "local";
    if (ReadAll(path, &bytes, &error) &&
        orbisdesk::Covers::Decode(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size(), &pick.pixels))
      picks.push_back(std::move(pick));
  }
  note("PWSTEAM nonsteam local_covers files=%zu decoded=%zu", paths.size(), picks.size());
  return picks;
}

// Issue 278: the store's app for a non-Steam game whose cover isn't a store one, for its community controller
// layout: of the full games StoreCovers' search would offer (same terms and name rule), the one with the longest name.
std::uint32_t StoreAppByName(const std::string& ca, const std::string& name, const std::string& program, bool named) {
  steam::HttpClient http(ca);
  std::vector<std::uint8_t> body;
  long suggest_status = 0, items_status = 0;
  int tried = 0;
  std::uint32_t chosen = 0;
  for (const auto& term : orbisdesk::StoreSearchTerms(name, program, named)) {
    ++tried;
    body.clear();
    suggest_status = FetchUrl(http, orbisdesk::StoreSuggestUrl(term), &body, 1 << 20);
    std::vector<std::uint32_t> found;
    if (suggest_status == 200) found = orbisdesk::ParseStoreSuggest(std::string(body.begin(), body.end()));
    if (suggest_status != 200) {
      body.clear();
      if (FetchUrl(http, orbisdesk::StoreSearchUrl(term), &body, 1 << 20) == 200)
        for (const auto& match : orbisdesk::ParseStoreSearch(std::string(body.begin(), body.end()))) found.push_back(match.first);
    }
    if (found.empty()) continue;
    body.clear();
    items_status = FetchUrl(http, orbisdesk::Covers::StoreItemsUrl(found), &body, 1 << 20);
    if (items_status != 200) continue;
    const auto items = orbisdesk::Covers::ParseStoreItems(std::string(body.begin(), body.end()));
    // of the games the name rule takes, the one with the longest name: the rule also takes a title without its
    // subtitle, and the store's own game of that title is another one (hardware 06.18: "Prince of Persia: The Sands
    // of Time" took the 2008 "Prince of Persia", listed first, over The Sands of Time)
    std::size_t chosen_length = 0;
    for (const auto app : found) {
      const auto item = items.find(app);
      if (item == items.end() || item->second.type != orbisdesk::Covers::kStoreGame ||
          !orbisdesk::CoverNameMatches(name, program, named, item->second.name) ||
          item->second.name.size() <= chosen_length)
        continue;
      chosen = app;
      chosen_length = item->second.name.size();
    }
    if (chosen) break;
  }
  note("PWSTEAM layout store_app tried=%d suggest=%ld items=%ld app=%u", tried, suggest_status, items_status, chosen);
  return chosen;
}

// The cover a game gets when it is added without one chosen: an image in its folder named "cover", else Steam's
// store, else Wikipedia; logs which one gave it
std::vector<CoverPick> FindCovers(Shell& shell, const orbisdesk::NonSteamGame& game, int most) {
  auto picks = LocalCovers(game, most);
  if (picks.empty()) picks = StoreCovers(shell, game.name, game.program, game.named, most);
  if (picks.empty()) picks = WikipediaCovers(shell, game.name, game.program, game.named, most);
  note("PWSTEAM nonsteam cover provider=%s found=%zu", picks.empty() ? "none" : picks[0].provider.c_str(), picks.size());
  return picks;
}

void SaveCover(Shell& shell, std::uint32_t id, const CoverPick& pick) {
  const std::string base = std::string(kArtDir) + "/" + std::to_string(id);
  mkdir(kArtDir, 0755);
  unlink((base + ".nocover").c_str());
  if (pick.kind == 2 || pick.pixels.empty()) unlink((base + ".cov").c_str());
  else if (!orbisdesk::Covers::Save(base + ".cov", pick.pixels)) note("PWSTEAM nonsteam cover save=0 errno=%d", errno);
  shell.covers.Forget(id);
}

std::string CoverSource(const CoverPick& pick) {
  if (pick.kind == 0) return pick.provider == "wikipedia" ? "wikipedia" : "store:" + std::to_string(pick.app);
  return pick.kind == 1 ? "file" : "plain";
}

// ---- the on-screen keyboard: the new text, or false when cancelled ----
// `secret`: a password, drawn as * and wiped from the keyboard's own copies; `label`: the title, else the
// non-Steam game screen's. The Steam sign-in (steam_client.cpp) declares it before its own definition.
bool Keyboard(const std::string& field, const bp::Cover& cover, std::string* text, std::size_t most, bool secret,
              const char* label) {
  bp::KeyboardView view;
  if (label) view.label = label;
  view.secret = secret;
  view.field = field;
  view.cover = cover;
  view.text = *text;
  view.row = 1;
  view.hints = {{bp::kCross, "", "TYPE"}, {bp::kSquare, "", "DELETE"}, {bp::kTriangle, "", "SPACE"},
                {bp::kNoButton, "OPTIONS", "DONE"}, {bp::kCircle, "", "CANCEL"}};
  auto erase_last = [&] {
    if (view.text.empty()) return;
    std::size_t cut = view.text.size() - 1;
    while (cut > 0 && (static_cast<unsigned char>(view.text[cut]) & 0xc0) == 0x80) --cut;
    view.text.erase(cut);
  };
  // what the field keeps: a name is trimmed and capped as names are; the rest only loses control characters
  auto finish = [&] {
    if (field == "NAME") {
      *text = orbisdesk::CleanName(view.text);
      return;
    }
    std::string clean;
    for (const char c : view.text) clean += (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) ? ' ' : c;
    *text = clean.substr(0, most);
    if (secret) steam::ZeroizeSecret(clean);
  };
  // a password's copies on the way out
  struct Wipe {
    bool on;
    std::string& text;
    ~Wipe() {
      if (on) steam::ZeroizeSecret(text);
    }
  } wipe{secret, view.text};
  for (;;) {
    Present([&](bp::Painter& p) { bp::DrawKeyboard(p, view); });
    const unsigned button = steam_ui_wait(STEAM_UI_UP | STEAM_UI_DOWN | STEAM_UI_LEFT | STEAM_UI_RIGHT | STEAM_UI_CROSS |
                                          STEAM_UI_CIRCLE | STEAM_UI_SQUARE | STEAM_UI_TRIANGLE | STEAM_UI_OPTIONS);
    if (button == STEAM_UI_CIRCLE) return false;
    if (button == STEAM_UI_UP) view.row = (view.row + bp::kKeyRows - 1) % bp::kKeyRows;
    else if (button == STEAM_UI_DOWN) view.row = (view.row + 1) % bp::kKeyRows;
    else if (button == STEAM_UI_LEFT || button == STEAM_UI_RIGHT) {
      const int step = button == STEAM_UI_RIGHT ? 1 : bp::kKeyCols - 1;
      if (view.row == 4) {
        // the wide keys: one step moves to the next key, not the next column
        static const int starts[] = {0, 2, 5, 7};
        int k = view.col < 2 ? 0 : view.col < 5 ? 1 : view.col < 7 ? 2 : 3;
        k = (k + (button == STEAM_UI_RIGHT ? 1 : 3)) % 4;
        view.col = starts[k];
      } else {
        view.col = (view.col + step) % bp::kKeyCols;
      }
    } else if (button == STEAM_UI_SQUARE) erase_last();
    else if (button == STEAM_UI_TRIANGLE) {
      if (view.text.size() < most) view.text += ' ';
    } else if (button == STEAM_UI_OPTIONS) {
      finish();
      return true;
    } else if (button == STEAM_UI_CROSS) {
      std::string ch;
      switch (bp::KeyAt(view.row, view.col, view.layer, &ch)) {
        case bp::kKeyChar:
          if (view.text.size() < most) view.text += ch;
          break;
        case bp::kKeyShift: view.layer = (view.layer + 1) % bp::kKeyLayers; break;
        case bp::kKeySpace:
          if (view.text.size() < most) view.text += ' ';
          break;
        case bp::kKeyDelete: erase_last(); break;
        case bp::kKeyDone:
          finish();
          return true;
      }
    }
  }
}

// ---- the browser: a file with one of `extensions` (Windows path), or "" when cancelled ----
// `start`: a console folder the browser opens in, listed first as "Game folder" (a Steam game's executable)
std::string BrowseFor(const std::string& label, const std::vector<std::string>& extensions, const std::string& note_text,
                      const std::string& start = "") {
  const auto& roots = orbisdesk::Roots();
  struct Place {
    std::string name, unix_path;
  };
  std::vector<Place> places;
  if (!start.empty() && orbisdesk::PathExists(start)) places.push_back({"Game folder", start});
  places.push_back({"C: Windows", roots.drive_c});
  places.push_back({"Z: Internal", roots.z});
  for (std::size_t i = 0; i < roots.usb.size(); ++i)
    if (orbisdesk::PathExists(roots.usb[i]))
      places.push_back({std::string(1, static_cast<char>('D' + i)) + ": USB " + std::to_string(i), roots.usb[i]});
  places.push_back({"Desktop", roots.drive_c + "/users/orbis/Desktop"});
  const bool exes = std::find(extensions.begin(), extensions.end(), ".exe") != extensions.end();
  int place = 0;
  std::string dir = places[0].unix_path;
  bool places_focus = false;
  int selected = 0;
  std::vector<orbisdesk::FolderEntry> listing;
  std::vector<bp::BrowseEntry> entries;
  auto load = [&] {
    std::vector<std::string> wanted = extensions;
    if (exes) wanted.push_back(".lnk");  // a shortcut stands for its target
    orbisdesk::ListFolder(dir, wanted, &listing);
    entries.clear();
    bool root = false;
    for (const auto& p : places) root = root || p.unix_path == dir;
    if (!root) entries.push_back({"..", "UP ONE FOLDER", 0});
    int read = 0;
    for (const auto& e : listing) {
      bp::BrowseEntry entry{e.name, "", e.folder ? 1 : 2};
      if (!e.folder) {
        std::string detail = Size(e.bytes);
        if (exes && read < 60 && orbisdesk::LowerAscii(e.name).size() > 4 &&
            orbisdesk::LowerAscii(e.name).compare(e.name.size() - 4, 4, ".exe") == 0) {
          ++read;
          const auto info = orbisdesk::ReadExeInfo(dir + "/" + e.name);
          const std::string arch = info.arch == "x64" ? "64-BIT" : info.arch == "x86" ? "32-BIT" : "";
          detail = (info.product.empty() ? "" : info.product + " \xc2\xb7 ") + (arch.empty() ? "" : arch + " \xc2\xb7 ") + detail;
        } else if (exes && orbisdesk::LowerAscii(e.name).find(".lnk") != std::string::npos) {
          detail = "SHORTCUT";
        }
        entry.detail = detail;
      }
      entries.push_back(entry);
    }
    if (selected >= static_cast<int>(entries.size())) selected = entries.empty() ? 0 : static_cast<int>(entries.size()) - 1;
  };
  auto up = [&] {
    for (const auto& p : places)
      if (p.unix_path == dir) return;
    const auto slash = dir.find_last_of('/');
    if (slash != std::string::npos && slash > 0) dir.resize(slash);
    selected = 0;
    load();
  };
  load();
  for (;;) {
    Present([&](bp::Painter& p) {
      bp::BrowseView view;
      view.label = label;
      for (const auto& pl : places) view.places.push_back(pl.name);
      view.place = place;
      view.places_focus = places_focus;
      view.path = orbisdesk::UnixToWindows(dir);
      view.entries = entries;
      view.selected = selected;
      view.empty = orbisdesk::PathExists(dir) ? "NOTHING TO SHOW IN THIS FOLDER." : "THIS DRIVE IS NOT CONNECTED.";
      view.note = note_text;
      view.hints = {{bp::kNoButton, bp::kUpDown, "CHOOSE"}, {bp::kCross, "", "OPEN / SELECT"}, {bp::kNoButton, bp::kLeftRight, "DRIVES"},
                    {bp::kTriangle, "", "UP ONE FOLDER"}, {bp::kCircle, "", "CANCEL"}};
      bp::DrawBrowse(p, view);
    });
    const unsigned button = steam_ui_wait(STEAM_UI_UP | STEAM_UI_DOWN | STEAM_UI_LEFT | STEAM_UI_RIGHT | STEAM_UI_CROSS |
                                          STEAM_UI_CIRCLE | STEAM_UI_TRIANGLE);
    const int n = static_cast<int>(entries.size()), places_n = static_cast<int>(places.size());
    if (button == STEAM_UI_CIRCLE) return "";
    if (button == STEAM_UI_TRIANGLE) up();
    else if (places_focus) {
      if (button == STEAM_UI_UP && place > 0) --place;
      else if (button == STEAM_UI_DOWN && place + 1 < places_n) ++place;
      else if (button == STEAM_UI_RIGHT || button == STEAM_UI_CROSS) {
        dir = places[static_cast<std::size_t>(place)].unix_path;
        selected = 0;
        places_focus = false;
        load();
      }
    } else {
      if (button == STEAM_UI_UP && selected > 0) --selected;
      else if (button == STEAM_UI_DOWN && selected + 1 < n) ++selected;
      else if (button == STEAM_UI_LEFT) places_focus = true;
      else if (button == STEAM_UI_CROSS && selected < n) {
        const auto& e = entries[static_cast<std::size_t>(selected)];
        if (e.kind == 0) up();
        else if (e.kind == 1) {
          dir += "/" + e.name;
          selected = 0;
          load();
        } else {
          const std::string path = dir + "/" + e.name;
          if (exes && orbisdesk::LowerAscii(e.name).find(".lnk") != std::string::npos) {
            const auto link = orbisdesk::ReadLink(path);
            if (link.ok && orbisdesk::LowerAscii(link.target).find(".exe") != std::string::npos) {
              const std::string program = orbisdesk::WindowsToUnix(link.target);
              const std::string longer = program.empty() ? "" : orbisdesk::LongPath(program);
              return longer.empty() || longer == program ? link.target : orbisdesk::UnixToWindows(longer);
            }
            continue;
          }
          return orbisdesk::UnixToWindows(path);
        }
      }
    }
  }
}

// ---- the cover screen: the user's choice, or false when they backed out ----
// Since 2026-11-29: first the images in the game's folder whose name says "cover", then Steam's store matches,
// then Wikipedia's article image, always asked for; a "SEARCH WIKIPEDIA" tile looks again by a name the user types;
// then an image chosen on the console and the plain tile.
bool ChooseCover(Shell& shell, const orbisdesk::NonSteamGame& game, CoverPick* out) {
  Splash("LOOKING FOR A COVER");
  std::vector<CoverPick> found = LocalCovers(game, 2);
  const std::size_t local_count = found.size();
  auto store = StoreCovers(shell, game.name, game.program, game.named, 2);
  const std::size_t store_count = store.size();
  for (auto& pick : store) found.push_back(std::move(pick));
  auto wiki = WikipediaCovers(shell, game.name, game.program, game.named, 1);
  bool wiki_found = !wiki.empty();
  for (auto& pick : wiki) found.push_back(std::move(pick));
  note("PWSTEAM nonsteam cover_lookup local=%zu store=%zu wikipedia=%d", local_count, store_count, wiki_found);
  std::string wiki_term;  // what the user typed on the SEARCH WIKIPEDIA tile
  CoverPick file_pick;
  file_pick.kind = 1;
  int selected = 0;
  for (;;) {
    std::vector<sd_image> images(found.size() + 1);
    bp::CoverChoiceView view;
    view.title = game.name;
    std::size_t store_seen = 0;
    for (std::size_t i = 0; i < found.size(); ++i) {
      const auto& pick = found[i];
      images[i] = {orbisdesk::Covers::kWidth, orbisdesk::Covers::kHeight, pick.pixels.data()};
      bp::CoverChoice choice;
      choice.cover.app = game.id;
      choice.cover.name = game.name;
      choice.cover.art = &images[i];
      if (pick.provider == "local") {
        choice.label = "IN THE GAME'S FOLDER";
        choice.sub = "AN IMAGE NAMED COVER";
      } else if (pick.provider == "wikipedia") {
        choice.label = "FROM WIKIPEDIA";
        choice.sub = wiki_term.empty() ? "THE GAME'S ARTICLE" : "FOUND AS " + Upper(wiki_term);
      } else {
        choice.label = store_seen == 0 ? "FROM STEAM'S STORE" : "OTHER MATCH \xc2\xb7 STEAM";
        choice.sub = store_seen == 0 ? "BEST MATCH FOR THE NAME" : std::to_string(store_seen + 1) + " OF " + std::to_string(store_count);
        ++store_seen;
      }
      view.choices.push_back(choice);
    }
    const int search_at = static_cast<int>(view.choices.size());
    bp::CoverChoice search;
    search.cover.app = game.id;
    search.cover.name = game.name;
    search.label = "SEARCH WIKIPEDIA";
    search.sub = wiki_found ? "BY ANOTHER NAME" : "NOTHING FOUND \xc2\xb7 TRY A NAME";
    view.choices.push_back(search);
    bp::CoverChoice file;
    file.cover.app = game.id;
    file.cover.name = game.name;
    if (!file_pick.pixels.empty()) {
      images.back() = {orbisdesk::Covers::kWidth, orbisdesk::Covers::kHeight, file_pick.pixels.data()};
      file.cover.art = &images.back();
    }
    file.label = "IMAGE ON THE CONSOLE";
    file.sub = "A .JPG OR .PNG YOU CHOOSE";
    view.choices.push_back(file);
    bp::CoverChoice plain;
    plain.cover.app = game.id;
    plain.cover.name = game.name;
    plain.label = "PLAIN TILE";
    plain.sub = "COLOUR AND INITIALS";
    view.choices.push_back(plain);
    const int n = static_cast<int>(view.choices.size());
    if (selected >= n) selected = n - 1;
    view.selected = selected;
    view.note = found.empty()
                    ? "No image named cover in the game's folder, and neither Steam's store nor Wikipedia has a game by this "
                      "name, or they could not be reached. SEARCH WIKIPEDIA looks again by a name you type."
                    : "Covers come from the game's folder, then Steam's store and Wikipedia, found by the game's name, and are "
                      "kept on the console. Only the picture is taken.";
    view.hints = {{bp::kNoButton, bp::kLeftRight, "CHOOSE"}, {bp::kCross, "", selected == search_at ? "SEARCH" : "USE THIS COVER"},
                  {bp::kCircle, "", "BACK"}};
    Present([&](bp::Painter& p) { bp::DrawCoverChoice(p, view); });
    const unsigned button = steam_ui_wait(STEAM_UI_LEFT | STEAM_UI_RIGHT | STEAM_UI_CROSS | STEAM_UI_CIRCLE);
    if (button == STEAM_UI_CIRCLE) return false;
    if (button == STEAM_UI_LEFT && selected > 0) --selected;
    else if (button == STEAM_UI_RIGHT && selected + 1 < n) ++selected;
    else if (button == STEAM_UI_CROSS) {
      if (selected < search_at) {
        *out = found[static_cast<std::size_t>(selected)];
        return true;
      }
      if (selected == search_at) {
        // Wikipedia by a typed name: the earlier Wikipedia tile is replaced by what this finds
        std::string term = wiki_term.empty() ? game.name : wiki_term;
        bp::Cover cover;
        cover.app = game.id;
        cover.name = game.name;
        if (!Keyboard("SEARCH WIKIPEDIA", cover, &term, 100) || orbisdesk::CleanName(term).empty()) continue;
        term = orbisdesk::CleanName(term);
        Splash("SEARCHING WIKIPEDIA");
        auto again = WikipediaCovers(shell, game.name, game.program, true, 1, term);
        if (again.empty()) {
          StorageMessage("SEARCH WIKIPEDIA\nNO ARTICLE ABOUT A VIDEO GAME CALLED " + Upper(term) +
                         " WITH AN IMAGE WAS FOUND, OR WIKIPEDIA COULD NOT BE REACHED.");
          continue;
        }
        found.erase(std::remove_if(found.begin(), found.end(), [](const CoverPick& p) { return p.provider == "wikipedia"; }),
                    found.end());
        found.push_back(std::move(again[0]));
        wiki_term = term;
        wiki_found = true;
        selected = static_cast<int>(found.size()) - 1;
        continue;
      }
      if (selected == n - 1) {
        *out = CoverPick{};
        return true;
      }
      // the image: chosen with the browser, then used
      const std::string path = BrowseFor("CHOOSE AN IMAGE", {".jpg", ".jpeg", ".png"},
                                         "JPEG and PNG images are shown. The image is cropped to the portrait tile.");
      if (path.empty()) continue;
      std::string bytes;
      int error = 0;
      std::vector<std::uint32_t> pixels;
      if (!ReadAll(orbisdesk::WindowsToUnix(path), &bytes, &error) ||
          !orbisdesk::Covers::Decode(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size(), &pixels)) {
        StorageMessage("COVER\nTHIS IMAGE COULD NOT BE READ. CHOOSE A JPEG OR PNG FILE.");
        continue;
      }
      file_pick.pixels = std::move(pixels);
      *out = file_pick;
      return true;
    }
  }
}


// ---- step 2 and Edit: name, program, folder, options, cover. True when saved. ----
bool DetailsScreen(Shell& shell, orbisdesk::NonSteamGame* game, bool adding, CoverPick* cover, bool* cover_chosen) {
  int selected = 0;
  for (;;) {
    bp::DetailsView view;
    view.label = adding ? "ADD A NON-STEAM GAME" : "EDIT";
    view.cover.app = game->id;
    view.cover.name = game->name;
    view.cover.non_steam = true;
    sd_image image{};
    if (*cover_chosen && !cover->pixels.empty()) {
      image = {orbisdesk::Covers::kWidth, orbisdesk::Covers::kHeight, cover->pixels.data()};
      view.cover.art = &image;
    } else if (!adding) {
      view.cover.art = shell.covers.Get(game->id);
    }
    view.title = game->name;
    const std::string cover_value = *cover_chosen ? (cover->kind == 0 ? ProviderLabel(*cover) : cover->kind == 1 ? "IMAGE ON THE CONSOLE" : "PLAIN TILE")
                                    : adding     ? "FOUND BY NAME"
                                                 : "KEEP THE CURRENT ONE";
    view.rows = {{"Name", game->name, false, false},
                 {"Program", game->program, false, true},
                 {"Start in", game->folder, false, true},
                 {"Launch options", game->options.empty() ? "NONE" : game->options, false, true},
                 {"Cover", cover_value, false, false}};
    view.buttons = {adding ? "ADD TO LIBRARY" : "SAVE", "CANCEL"};
    view.selected = selected;
    view.note = adding ? "Adding never changes the game's files or its Desktop and Start shortcuts." : "";
    view.hints = {{bp::kNoButton, bp::kUpDown, "CHOOSE"}, {bp::kCross, "", selected < 5 ? "CHANGE" : "SELECT"},
                  {bp::kNoButton, "OPTIONS", adding ? "ADD TO LIBRARY" : "SAVE"}, {bp::kCircle, "", "CANCEL"}};
    Present([&](bp::Painter& p) { bp::DrawDetails(p, view); });
    const unsigned button = steam_ui_wait(STEAM_UI_UP | STEAM_UI_DOWN | STEAM_UI_LEFT | STEAM_UI_RIGHT | STEAM_UI_CROSS |
                                          STEAM_UI_CIRCLE | STEAM_UI_OPTIONS);
    if (button == STEAM_UI_CIRCLE) return false;
    if (button == STEAM_UI_OPTIONS) return true;
    if (button == STEAM_UI_UP && selected > 0) --selected;
    else if (button == STEAM_UI_DOWN && selected < 6) ++selected;
    else if ((button == STEAM_UI_LEFT || button == STEAM_UI_RIGHT) && selected >= 5) selected = selected == 5 ? 6 : 5;
    else if (button == STEAM_UI_CROSS) {
      switch (selected) {
        case 0: {
          std::string name = game->name;
          // confirmed, changed or not, the name is the user's: the cover search looks for it from now on (a name
          // edited before 04.86 kept no mark; confirming it again sets one)
          if (Keyboard("NAME", view.cover, &name, 100) && !name.empty()) {
            game->name = name;
            game->named = true;
          }
          break;
        }
        case 1: {
          const std::string program = BrowseFor("CHOOSE THE PROGRAM", {".exe"},
                                                "Only folders, .exe files and shortcuts are shown. The name on the right is the "
                                                "one the exe carries.");
          if (!program.empty()) {
            game->program = program;
            game->folder = orbisdesk::WindowsFolder(program);
            game->id = orbisdesk::NonSteamId(program);
          }
          break;
        }
        case 2: {
          std::string folder = game->folder;
          if (Keyboard("START IN", view.cover, &folder, 240) && folder.size() >= 2 && folder[1] == ':') game->folder = folder;
          break;
        }
        case 3: {
          std::string options = game->options;
          if (Keyboard("LAUNCH OPTIONS", view.cover, &options, 240)) game->options = options;
          break;
        }
        case 4: {
          CoverPick pick;
          if (ChooseCover(shell, *game, &pick)) {
            *cover = std::move(pick);
            *cover_chosen = true;
          }
          break;
        }
        case 5: return true;
        default: return false;
      }
    }
  }
}

// a found or browsed game as the list keeps it
orbisdesk::NonSteamGame NewGame(const orbisdesk::Candidate& c) {
  orbisdesk::NonSteamGame game;
  game.program = c.program;
  game.id = orbisdesk::NonSteamId(c.program);
  game.name = c.name;
  game.folder = c.folder.empty() ? orbisdesk::WindowsFolder(c.program) : c.folder;
  game.options = c.options;
  game.added = static_cast<std::uint64_t>(time(nullptr));
  return game;
}

bool StoreGames(const std::vector<orbisdesk::NonSteamGame>& games) {
  const bool ok = orbisdesk::SaveNonSteamGames(NONSTEAM_FILE, games);
  if (!ok) note("PWSTEAM nonsteam list save=0 errno=%d", errno);
  return ok;
}

// Adds `adds` with their covers (the store's best match where none was chosen); true when the list was saved.
bool AddGames(Shell& shell, std::vector<orbisdesk::NonSteamGame> adds, std::vector<CoverPick> covers, std::vector<bool> chosen) {
  auto games = orbisdesk::LoadNonSteamGames(NONSTEAM_FILE);
  int store = 0, wikipedia = 0, local = 0;
  for (std::size_t i = 0; i < adds.size(); ++i) {
    auto& game = adds[i];
    CoverPick pick = covers[i];
    if (!chosen[i]) {
      Splash(adds.size() == 1 ? "LOOKING FOR A COVER"
                              : "ADDING " + std::to_string(adds.size()) + " GAMES \xc2\xb7 COVER " + std::to_string(i + 1));
      auto found = FindCovers(shell, game, 1);
      if (!found.empty()) pick = std::move(found[0]);
    }
    store += pick.kind == 0;
    wikipedia += pick.provider == "wikipedia";
    local += pick.provider == "local";
    game.cover = CoverSource(pick);
    SaveCover(shell, game.id, pick);
    games.erase(std::remove_if(games.begin(), games.end(), [&](const orbisdesk::NonSteamGame& g) { return g.id == game.id; }),
                games.end());
    games.push_back(game);
  }
  const bool ok = StoreGames(games);
  note("PWSTEAM nonsteam added count=%zu store_covers=%d wikipedia=%d local=%d saved=%d", adds.size(), store, wikipedia, local, ok);
  if (!ok) StorageMessage("ADD A NON-STEAM GAME\nTHE LIST OF GAMES COULD NOT BE SAVED ON THE CONSOLE.");
  shell.nonsteam_dirty = true;
  return ok;
}

// One game, browsed for: its details first.
void AddBrowsed(Shell& shell) {
  const std::string program = BrowseFor("BROWSE FOR AN EXE", {".exe"},
                                        "Only folders, .exe files and shortcuts are shown. The name on the right is the one "
                                        "the exe carries.");
  if (program.empty()) return;
  for (const auto& g : orbisdesk::LoadNonSteamGames(NONSTEAM_FILE))
    if (g.id == orbisdesk::NonSteamId(program)) {
      StorageMessage("ADD A NON-STEAM GAME\nTHIS PROGRAM IS ALREADY IN THE LIBRARY AS " + Upper(g.name) + ".");
      return;
    }
  orbisdesk::Candidate c;
  c.program = program;
  const auto info = orbisdesk::ReadExeInfo(orbisdesk::WindowsToUnix(program));
  const std::string folder = orbisdesk::WindowsFolder(program);
  c.name = !info.product.empty() ? info.product : orbisdesk::WindowsBasename(folder);
  if (c.name.empty() || c.name.size() <= 3) c.name = orbisdesk::WindowsBasename(program);
  c.folder = folder;
  auto game = NewGame(c);
  CoverPick cover;
  bool chosen = false;
  if (!DetailsScreen(shell, &game, true, &cover, &chosen)) return;
  AddGames(shell, {game}, {cover}, {chosen});
}

// Where no game is looked for: OrbisDesk's and Windows' own programs, and the Steam games' folders.
std::vector<std::string> NonSteamSkip(Shell& shell) {
  std::vector<std::string> skip = {orbisdesk::Roots().drive_c + "/orbis", orbisdesk::Roots().drive_c + "/windows"};
  // OrbisDesk's own folders in Z:\orbisdesk, but not Z:\orbisdesk\import, where games are put and installed (05.25:
  // Soul Reaver installed there from its disc image, and its Start shortcut was skipped with all of Z:\orbisdesk)
  const std::string own = orbisdesk::Roots().z + "/orbisdesk";
  for (const auto& name : orbisdesk::ListNames(own))
    if (orbisdesk::LowerAscii(name) != "import") skip.push_back(own + "/" + name);
  for (const auto& game : shell.library.games)
    if (!game.non_steam && Info(shell, game).installed) skip.push_back(GameRoot(game.app));
  for (const auto& usb : orbisdesk::Roots().usb) skip.push_back(usb + "/Steam Games");
  return skip;
}

// ---- Games installed from the desktop, and installing from here (2026-12-05, docs/DISC_IMAGES.md) ----
// The programs the user removed from the library: a shortcut never adds them again
#define NONSTEAM_REMOVED_FILE DATA_DIR "/non-steam-removed.txt"

void ForgetFromShortcuts(const std::string& program) {
  auto removed = orbisdesk::LoadProgramSet(NONSTEAM_REMOVED_FILE);
  if (!removed.insert(orbisdesk::LowerAscii(program)).second) return;
  if (!orbisdesk::SaveProgramSet(NONSTEAM_REMOVED_FILE, removed)) note("PWSTEAM nonsteam removed_list save=0 errno=%d", errno);
}

// A game installed from the desktop (Add/Remove Programs' Install..., a disc's setup, an installer opened in File
// Manager) or from INSTALL A PROGRAM below joins the library by itself: each Desktop and Start shortcut to a game
// (as ADD A NON-STEAM GAME finds them) that is not in the library, not in a listed game's folder and not removed
// from it by the user is added, with a cover found as ADD's. One game per folder: of the shortcuts into one folder,
// the shortest name ("Far Cry", not "Far Cry Sandbox Editor"). Run when the client opens and after an install.
// How many were added.
bool RunRegistrySeed(const std::string& arguments);
constexpr char kRegistrySnapshot[] = "/orbisdesk/registry/install-snapshot.txt";
int AddInstalledGames(Shell& shell) {
  const auto games = orbisdesk::LoadNonSteamGames(NONSTEAM_FILE);
  const auto removed = orbisdesk::LoadProgramSet(NONSTEAM_REMOVED_FILE);
  std::set<std::string> known = removed, folders;
  for (const auto& g : games) known.insert(orbisdesk::LowerAscii(g.program));
  for (const auto& program : known) folders.insert(orbisdesk::LowerAscii(orbisdesk::WindowsFolder(program)));
  const auto start = std::chrono::steady_clock::now();
  const auto found = orbisdesk::FindNonSteamGames(known, NonSteamSkip(shell), true);
  std::map<std::string, const orbisdesk::Candidate*> best;  // lower-case folder -> its shortcut
  for (const auto& c : found) {
    const std::string folder = orbisdesk::LowerAscii(orbisdesk::WindowsFolder(c.program));
    if (folders.count(folder)) continue;
    auto& slot = best[folder];
    if (!slot || c.name.size() < slot->name.size()) slot = &c;
  }
  std::vector<orbisdesk::NonSteamGame> adds;
  for (const auto& [folder, c] : best) adds.push_back(NewGame(*c));
  note("PWSTEAM nonsteam installed shortcuts=%zu looked=%d new=%zu removed=%zu ms=%lld", found.size(),
       orbisdesk::LastSearchFolders(), adds.size(), removed.size(),
       static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count()));
  if (adds.empty()) return 0;
  const std::size_t count = adds.size();
  // the registry values their install wrote, into each game's registry.seed (docs/STEAM_REGISTRY_SEEDS.md), while
  // an install's snapshot is there (Install... or INSTALL A PROGRAM took it)
  std::string seed_folders;
  for (const auto& g : adds) {
    const std::string folder = orbisdesk::WindowsFolder(g.program);
    if (!folder.empty() && folder.find('"') == std::string::npos && seed_folders.size() + folder.size() < 7000)
      seed_folders += " \"" + folder + "\"";
  }
  if (!AddGames(shell, std::move(adds), std::vector<CoverPick>(count), std::vector<bool>(count, false))) return 0;
  if (!seed_folders.empty() && orbisdesk::PathExists(orbisdesk::Roots().z + kRegistrySnapshot)) {
    Splash("KEEPING THE INSTALL'S REGISTRY VALUES");
    note("PWSTEAM registry_seed capture ok=%d", RunRegistrySeed("/capture" + seed_folders));
  }
  return static_cast<int>(count);
}

// registry-seed.exe (native/registry_seed/orbis_registry_seed.c) through Explorer, waited for up to a minute; true
// when it ended with 0
bool RunRegistrySeed(const std::string& arguments) {
  orbisdesk::LaunchEntry entry;
  entry.ok = true;
  entry.image = "C:\\orbis\\registry-seed.exe";
  entry.arguments = arguments;
  entry.directory = "C:\\orbis";
  unsigned token = 0;
  if (!LaunchThroughExplorer(entry, &token)) return false;
  for (int waited = 0; waited < 600; ++waited) {
    unsigned value = 0;
    const int state = LaunchReply(token, &value);
    if (state == 2) return value == 0;
    if (state < 0) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  return false;
}

// The copied disc behind drive M: (disc-image.exe, docs/DISC_IMAGES.md): its label, "" when none is mounted.
bool DiscMounted(std::string* label) {
  const std::string discs = orbisdesk::Roots().z + "/orbisdesk/discs";
  if (!orbisdesk::PathExists(discs + "/mounted")) return false;
  std::string text;
  int error = 0;
  label->clear();
  if (ReadAll(discs + "/mounted.txt", &text, &error)) {
    const auto at = text.find("label=");
    if (at != std::string::npos) *label = text.substr(at + 6, text.find('\n', at) - at - 6);
  }
  return true;
}

// Starts `entry` through Explorer for INSTALL A PROGRAM and EJECT; true once Explorer started it.
bool StartTool(const std::string& label, const orbisdesk::LaunchEntry& entry, unsigned* token) {
  if (!LaunchThroughExplorer(entry, token)) {
    StorageMessage(label + "\nTHE START REQUEST COULD NOT BE WRITTEN.");
    return false;
  }
  int state = 0;
  unsigned value = 0;
  for (int waited = 0; waited < 150 && !(state = LaunchReply(*token, &value)); ++waited)
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  note("PWSTEAM install reply state=%d value=%u", state, value);
  if (state == 0) StorageMessage(label + "\nTHE DESKTOP DID NOT ANSWER THE START REQUEST. TRY AGAIN IN A MOMENT.");
  else if (state < 0) StorageMessage(label + "\nWINDOWS COULD NOT START IT: ERROR " + std::to_string(value) + ".");
  return state > 0;
}

// While an installer started here runs: Play's wait, under an id no game has
constexpr std::uint32_t kInstallerApp = 0xffffffffu;

// INSTALL A PROGRAM (Settings, and TRIANGLE in ADD A NON-STEAM GAME): what Add/Remove Programs' Install... does on
// the desktop. An installer (.exe, .msi) runs; a disc image (.iso, .cue/.bin, .img) is mounted as drive M: by
// disc-image.exe, which reads its files in place and offers the disc's setup. The client stays out of the way until
// it all ends, then the installed games' shortcuts join the library (AddInstalledGames).
void InstallProgram(Shell& shell) {
  const std::string label = "INSTALL A PROGRAM";
  if (!InOrbisDesk()) {
    StorageMessage(label + "\nPROGRAMS ARE INSTALLED INSIDE ORBISDESK.");
    return;
  }
  if (shell.running_app) {
    StorageMessage(label + "\nA GAME STARTED FROM STEAM IS STILL RUNNING. CLOSE IT FIRST.");
    return;
  }
  const std::string file = BrowseFor(label, {".exe", ".msi", ".iso", ".cue", ".bin", ".img"},
                                     "An installer (setup.exe, install.exe, a .msi) or a disc image (.iso, .cue with its "
                                     ".bin, .img). A disc image becomes drive M:, and its setup is offered. Games it "
                                     "installs join the library.");
  if (file.empty()) return;
  const auto dot = file.find_last_of('.');
  const std::string kind = dot == std::string::npos ? "" : orbisdesk::LowerAscii(file.substr(dot));
  orbisdesk::LaunchEntry entry;
  entry.ok = true;
  const bool disc = kind == ".iso" || kind == ".cue" || kind == ".bin" || kind == ".img";
  if (disc) {
    std::string mounted;
    if (DiscMounted(&mounted) &&
        !Confirm(label, mounted.empty() ? "Drive M:" : mounted,
                 "A disc image is already drive M:. The new one replaces it.", "REPLACE",
                 "CANCEL", true, 1))
      return;
    entry.image = "C:\\orbis\\disc-image.exe";
    entry.arguments = "\"" + file + "\"";
    entry.directory = "C:\\orbis";
  } else if (kind == ".msi") {
    entry.image = "C:\\windows\\system32\\msiexec.exe";
    entry.arguments = "/i \"" + file + "\"";
    entry.directory = orbisdesk::WindowsFolder(file);
  } else {
    entry.image = file;
    entry.directory = orbisdesk::WindowsFolder(file);
  }
  // the registry before the install, for the installed games' registry.seed (AddInstalledGames)
  Splash("NOTING THE REGISTRY");
  note("PWSTEAM registry_seed snapshot ok=%d", RunRegistrySeed("/snapshot"));
  const int baseline = OpenPrograms();
  unsigned token = 0;
  Splash(disc ? "MOUNTING THE DISC IMAGE" : "STARTING THE INSTALLER");
  note("PWSTEAM install start kind=%s", kind.empty() ? "none" : kind.c_str() + 1);
  if (!StartTool(label, entry, &token)) return;
  shell.running_app = kInstallerApp;
  shell.running_token = token;
  shell.running_baseline = baseline < 0 ? 0 : baseline;
  const bool ended = WaitForGame(shell);
  // shown over it: it runs on, untracked; the next start of the client adds what it installed
  shell.running_app = 0;
  note("PWSTEAM install ended=%d", ended);
  if (!ended) return;
  Splash("LOOKING FOR WHAT WAS INSTALLED");
  const int added = AddInstalledGames(shell);
  if (added)
    StorageMessage(label + "\n" + std::to_string(added) + (added == 1 ? " GAME WAS" : " GAMES WERE") +
                   " ADDED TO THE LIBRARY (NON-STEAM).");
  else
    StorageMessage(label + "\nNO NEW GAME SHORTCUT WAS FOUND. ADD A NON-STEAM GAME ALSO LOOKS IN GAME FOLDERS, OR "
                   "BROWSES FOR ITS EXE.");
}

// EJECT DISC IMAGE (Settings, while drive M: is there): disc-image.exe /eject
void EjectDiscImage(Shell& shell) {
  std::string mounted;
  if (!DiscMounted(&mounted)) return;
  if (!Confirm("EJECT DISC IMAGE", mounted.empty() ? "Drive M:" : mounted,
               "Drive M: goes away. The image file itself is kept.", "EJECT", "CANCEL", true, 1))
    return;
  orbisdesk::LaunchEntry entry;
  entry.ok = true;
  entry.image = "C:\\orbis\\disc-image.exe";
  entry.arguments = "/eject";
  entry.directory = "C:\\orbis";
  unsigned token = 0;
  Splash("EJECTING");
  if (!StartTool("EJECT DISC IMAGE", entry, &token)) return;
  // its folder is renamed away first, then deleted: M: is gone once the rename is done
  for (int waited = 0; waited < 100 && DiscMounted(&mounted); ++waited)
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  const bool gone = !DiscMounted(&mounted);
  note("PWSTEAM disc eject gone=%d", gone);
  if (!gone) StorageMessage("EJECT DISC IMAGE\nDRIVE M: IS STILL THERE. CLOSE THE PROGRAMS USING IT AND TRY AGAIN.");
  (void)shell;
}

// The add flow from the Library's tile or Settings: the games found on the console, or the browser.
void AddNonSteam(Shell& shell) {
  Splash("LOOKING FOR GAMES ON THIS CONSOLE");
  std::set<std::string> known;
  for (const auto& g : orbisdesk::LoadNonSteamGames(NONSTEAM_FILE)) known.insert(orbisdesk::LowerAscii(g.program));
  const auto skip = NonSteamSkip(shell);
  const auto start = std::chrono::steady_clock::now();
  const auto found = orbisdesk::FindNonSteamGames(known, skip);
  int shortcuts = 0;
  for (const auto& c : found) shortcuts += c.shortcut;
  note("PWSTEAM nonsteam found shortcuts=%d folders=%d looked=%d ms=%lld", shortcuts, static_cast<int>(found.size()) - shortcuts, orbisdesk::LastSearchFolders(),
       static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count()));
  std::vector<bool> ticked(found.size(), false);
  int selected = 0;
  for (;;) {
    bp::FoundView view;
    view.subtitle = "FROM DESKTOP AND START SHORTCUTS, AND GAME FOLDERS ON C: AND THE USB DRIVES \xc2\xb7 STEAM GAMES LEFT OUT";
    for (std::size_t i = 0; i < found.size(); ++i)
      view.rows.push_back({found[i].name, found[i].program, found[i].arch, found[i].shortcut, ticked[i]});
    view.selected = selected;
    view.empty = "NO GAMES WERE FOUND IN SHORTCUTS OR GAME FOLDERS. SQUARE BROWSES FOR AN EXE.";
    view.note = "Setup, uninstall, update and crash-report programs are left out. A game already in the library is not listed "
                "again. Names and covers can be changed later on the game's page.";
    view.hints = {{bp::kNoButton, bp::kUpDown, "CHOOSE"}, {bp::kCross, "", "TICK"}, {bp::kSquare, "", "BROWSE"},
                  {bp::kTriangle, "", "INSTALL"}, {bp::kNoButton, "OPTIONS", "ADD TICKED"}, {bp::kCircle, "", "CANCEL"}};
    Present([&](bp::Painter& p) { bp::DrawFound(p, view); });
    const unsigned button = steam_ui_wait(STEAM_UI_UP | STEAM_UI_DOWN | STEAM_UI_CROSS | STEAM_UI_CIRCLE | STEAM_UI_SQUARE |
                                          STEAM_UI_TRIANGLE | STEAM_UI_OPTIONS);
    const int n = static_cast<int>(found.size());
    if (button == STEAM_UI_CIRCLE) return;
    if (button == STEAM_UI_UP && selected > 0) --selected;
    else if (button == STEAM_UI_DOWN && selected + 1 < n) ++selected;
    else if (button == STEAM_UI_CROSS && selected < n) ticked[static_cast<std::size_t>(selected)] = !ticked[static_cast<std::size_t>(selected)];
    else if (button == STEAM_UI_SQUARE) {
      AddBrowsed(shell);
      return;
    } else if (button == STEAM_UI_TRIANGLE) {
      InstallProgram(shell);
      return;
    } else if (button == STEAM_UI_OPTIONS) {
      std::vector<orbisdesk::NonSteamGame> adds;
      for (std::size_t i = 0; i < found.size(); ++i)
        if (ticked[i]) adds.push_back(NewGame(found[i]));
      if (adds.empty()) continue;
      AddGames(shell, adds, std::vector<CoverPick>(adds.size()), std::vector<bool>(adds.size(), false));
      return;
    }
  }
}

// ---- the game page of a non-Steam game ----
enum NonSteamAction { kNsPlay, kNsResume, kNsCover, kNsEdit, kNsRemove, kNsCheck, kNsHomeTile, kNsMicrosoftVc };

#ifdef GOG_STORE
// The page's look at the game's redistributables (NonSteamRedists): found once per page visit, as the folder walk
// may be on a slow USB drive, and again after Play, Edit or the Visual C++ choice.
std::map<std::uint32_t, std::vector<orbisdesk::gog::RedistStep>> nonsteam_redist_steps;
const std::vector<orbisdesk::gog::RedistStep>& NonSteamRedistSteps(const Game& game) {
  auto found = nonsteam_redist_steps.find(game.ns.id);
  if (found == nonsteam_redist_steps.end()) found = nonsteam_redist_steps.emplace(game.ns.id, NonSteamRedists(game)).first;
  return found->second;
}

// The page's VISUAL C++ choice: Microsoft's package for this game, or Wine's own DLLs (the default). True when changed.
bool ChooseMicrosoftVc(Shell& shell, const Game& game) {
  (void)shell;
  const bool on = orbisdesk::MicrosoftVcChosen(NONSTEAM_MICROSOFT_VC, game.ns.id);
  if (!on && !Confirm("MICROSOFT'S VISUAL C++", game.name,
                      "The game's Visual C++ 2010-2022 installers (else those in /data/orbisdesk/redist) run at its next "
                      "start, and Microsoft's DLLs replace "
                      "Wine's in C:\\windows\\system32 for every game. Choose it only for a game that fails with Wine's. "
                      "Uninstalling the redistributable from Add or Remove Programs puts Wine's back.",
                      "USE MICROSOFT'S", "CANCEL", true, 1))
    return false;
  const bool saved = orbisdesk::SetMicrosoftVc(NONSTEAM_MICROSOFT_VC, game.ns.id, !on);
  note("PWSTEAM nonsteam microsoft_vc on=%d saved=%d", !on, saved);
  nonsteam_redist_steps.erase(game.ns.id);
  return saved;
}
#endif

// What PLAY starts (PlayGame): the program, its launch options, and its folder or the program's own
orbisdesk::LaunchEntry NonSteamEntry(const Game& game) {
  orbisdesk::LaunchEntry entry;
  entry.ok = !game.ns.program.empty();
  entry.image = game.ns.program;
  entry.arguments = game.ns.options;
  entry.directory = game.ns.folder.empty() ? orbisdesk::WindowsFolder(game.ns.program) : game.ns.folder;
  return entry;
}

// ADD TO PS4 HOME / REMOVE PS4 TILE on a non-Steam game's page (docs/HOME_TILES.md): the tile starts what PLAY starts,
// under the game's NonSteamId (the record says kind=nonsteam); its picture is the cover chosen here, if any
void NonSteamHomeTile(Shell& shell, const Game& game) {
  if (HomeTileMade(game.app)) {
    HomeTileRemove(game, true);
    return;
  }
  HomeTileAdd(shell, game, NonSteamEntry(game), {});
}

bool NonSteamRunning(Shell& shell, const Game& game) {
  if (shell.running_app == game.app) return true;
  return pw_hw_steam_exe_running && pw_hw_steam_exe_running(orbisdesk::WindowsBasename(game.ns.program).c_str());
}

bp::GameView NonSteamView(Shell& shell, const Game& game, std::vector<NonSteamAction>* actions) {
  bp::GameView view;
  view.frame = FrameFor(shell, bp::kLibrary);
  view.cover = CoverFor(shell, game);
  const auto& info = Info(shell, game);
  actions->clear();
  auto add = [&](const std::string& label, NonSteamAction action, bool disabled = false) {
    view.buttons.push_back(label);
    view.disabled.push_back(disabled);
    actions->push_back(action);
  };
  const std::string where = info.drive_name.empty() ? "THIS CONSOLE" : Upper(info.drive_name);
  const bool running = !info.offline && NonSteamRunning(shell, game);
  if (info.offline) {
    view.state = bp::kOffline;
    view.cover.offline = true;
    view.status = info.external ? "RECONNECT " + where + " TO PLAY THIS GAME" : "THE PROGRAM IS NOT WHERE IT WAS";
    add("CHECK AGAIN", kNsCheck);
    add("EDIT", kNsEdit);
    view.note = info.external ? "The game stays in the library. Its program is on " + info.letter + ", so it starts again once the drive is back."
                              : "The program was moved or deleted. Edit points the game at its new place.";
    view.note_warn = true;
  } else if (running) {
    view.state = bp::kRunning;
    view.status = "RUNNING \xc2\xb7 STARTED FROM BIG PICTURE";
    add(shell.running_app == game.app ? "RESUME GAME" : "RUNNING", kNsResume, shell.running_app != game.app);
    add("EDIT", kNsEdit, true);
    view.note = "Close the game before editing or removing it (OPTIONS). The overlay menu's Steam entry brings this page back over a running game.";
  } else {
    view.state = bp::kInstalled;
    view.status = "ON " + where;
    view.cross_hint = InOrbisDesk();  // #217: CROSS TO <the selected button>
    if (InOrbisDesk()) add("PLAY", kNsPlay);
    add("CHANGE COVER", kNsCover);
    add("EDIT", kNsEdit);
    if (InOrbisDesk() && HomeTilesAvailable()) add(HomeTileMade(game.app) ? "REMOVE PS4 TILE" : "ADD TO PS4 HOME", kNsHomeTile);
#ifdef GOG_STORE
    if (InOrbisDesk() && OffersMicrosoftVc(NonSteamRedistSteps(game)))
      add(orbisdesk::MicrosoftVcChosen(NONSTEAM_MICROSOFT_VC, game.ns.id) ? "VISUAL C++: MICROSOFT'S" : "VISUAL C++: WINE'S",
          kNsMicrosoftVc);
#endif
    view.note = "Play starts the program through the desktop, the same way Play starts a Steam game. Big Picture comes back when "
                "the game closes. No Steam emulator is used for a non-Steam game.";
  }
  const auto exe = info.offline ? orbisdesk::ExeInfo{} : orbisdesk::ReadExeInfo(orbisdesk::WindowsToUnix(game.ns.program));
  view.facts.push_back({"PROGRAM", game.ns.program});
  if (exe.pe) view.facts.push_back({"STARTS", orbisdesk::WindowsBasename(game.ns.program) + " \xc2\xb7 " + ArchName(exe.arch)});
  view.facts.push_back({"START IN", game.ns.folder});
  view.facts.push_back({"LAUNCH OPTIONS", game.ns.options.empty() ? "None" : game.ns.options});
  const auto played = shell.played.find(game.app);
  view.facts.push_back({"LAST PLAYED", played == shell.played.end() ? "Never from Big Picture" : PlayedWhen(played->second)});
#ifdef GOG_STORE
  // the installers in the game's folder: run once at the next start, or not needed in OrbisDesk's Wine
  if (!info.offline) {
    const std::string redist = orbisdesk::gog::RedistSummary(
        NonSteamRedistSteps(game), NonSteamRedistDone(game), orbisdesk::RegistrySeedPrefixId());
    if (!redist.empty()) view.facts.push_back({"REDISTRIBUTABLES", redist});
  }
#endif
  view.hints = {{bp::kCross, "", view.buttons.empty() ? "" : view.buttons[0]}, {bp::kNoButton, bp::kLeftRight, "ACTIONS"}};
  if (view.state == bp::kInstalled) view.hints.push_back({bp::kSquare, "", "CHANGE COVER"});
  if (view.state != bp::kRunning) view.hints.push_back({bp::kTriangle, "", "EDIT"});
  // as a Steam game's UNINSTALL (8ef7c64): OPTIONS, not a button in the row
  if (view.state != bp::kRunning) view.hints.push_back({bp::kNoButton, "OPTIONS", "REMOVE FROM LIBRARY"});
  view.hints.push_back({bp::kCircle, "", "BACK"});
  return view;
}

// True when the game left the library (the page must close).
// A game with a PS4 Home tile takes it along: the tile would otherwise outlive the only page that can remove it. The
// tile goes first; if it cannot (the installer refused), the game stays in the library and the message says why.
bool RemoveNonSteam(Shell& shell, const Game& game) {
  const bool tile = HomeTileMade(game.app);
  if (!Confirm("REMOVE FROM LIBRARY", game.name,
               std::string("The game leaves Big Picture. Its files and its Desktop and Start shortcuts stay where they are.") +
                   (tile ? " Its PS4 Home tile is removed too." : ""),
               "REMOVE", "CANCEL", true, 1))
    return false;
  if (tile && !HomeTileRemove(game, false)) return false;
  auto games = orbisdesk::LoadNonSteamGames(NONSTEAM_FILE);
  games.erase(std::remove_if(games.begin(), games.end(), [&](const orbisdesk::NonSteamGame& g) { return g.id == game.app; }),
              games.end());
  if (!StoreGames(games)) {
    StorageMessage("REMOVE FROM LIBRARY\nTHE LIST OF GAMES COULD NOT BE SAVED ON THE CONSOLE.");
    return false;
  }
  ForgetFromShortcuts(game.ns.program);  // its shortcut doesn't bring it back (AddInstalledGames)
  unlink((std::string(kArtDir) + "/" + std::to_string(game.app) + ".cov").c_str());
  shell.covers.Forget(game.app);
  if (shell.favorites.erase(game.app)) SaveFavorites(shell.favorites);
  if (shell.played.erase(game.app)) SavePlayed(shell.played);
  shell.nonsteam_dirty = true;
  note("PWSTEAM nonsteam removed=1 app=%u name=%s program=%s", (unsigned)game.app, game.name.c_str(),
       game.ns.program.c_str());
  return true;
}

// Edit: true when the game left the page (its program changed, so it is another entry now).
bool EditNonSteam(Shell& shell, const Game& game) {
  auto edited = game.ns;
  CoverPick cover;
  bool chosen = false;
  if (!DetailsScreen(shell, &edited, false, &cover, &chosen)) return false;
  // a PS4 Home tile belongs to the program's ID: another program would leave it with no page to remove it from
  const bool tile = HomeTileMade(game.app);
  if (tile && edited.id != game.app) {
    StorageMessage("EDIT\n" WARN_LINE "THIS GAME HAS A PS4 HOME TILE. REMOVE THE TILE BEFORE CHOOSING ANOTHER PROGRAM.");
    return false;
  }
  auto games = orbisdesk::LoadNonSteamGames(NONSTEAM_FILE);
  if (edited.id != game.app)
    for (const auto& g : games)
      if (g.id == edited.id) {
        StorageMessage("EDIT\nTHAT PROGRAM IS ALREADY IN THE LIBRARY AS " + Upper(g.name) + ".");
        return false;
      }
  for (auto& g : games)
    if (g.id == game.app) {
      if (chosen) edited.cover = CoverSource(cover);
      g = edited;
    }
  if (!StoreGames(games)) {
    StorageMessage("EDIT\nTHE LIST OF GAMES COULD NOT BE SAVED ON THE CONSOLE.");
    return false;
  }
  const std::string old_cover = std::string(kArtDir) + "/" + std::to_string(game.app) + ".cov";
  if (edited.id != game.app) {
    // another program: the cover, favorite and last-played move with the game
    rename(old_cover.c_str(), (std::string(kArtDir) + "/" + std::to_string(edited.id) + ".cov").c_str());
    if (shell.favorites.erase(game.app)) shell.favorites.insert(edited.id), SaveFavorites(shell.favorites);
    const auto played = shell.played.find(game.app);
    if (played != shell.played.end()) {
      shell.played[edited.id] = played->second;
      shell.played.erase(game.app);
      SavePlayed(shell.played);
    }
    shell.covers.Forget(game.app);
  }
  if (chosen) SaveCover(shell, edited.id, cover);
  if (edited.id != game.app) ForgetFromShortcuts(game.ns.program);  // the shortcut's program isn't added beside it
  note("PWSTEAM nonsteam edited program_changed=%d cover=%d", edited.id != game.app, chosen);
  shell.nonsteam_dirty = true;
  if (edited.id != game.app) return true;
  // the same entry: the page shows the new values at once
  for (auto& g : shell.library.games)
    if (g.app == game.app) g.name = edited.name, g.ns = edited;
  if (tile && (edited.name != game.ns.name || edited.folder != game.ns.folder || edited.options != game.ns.options))
    StorageMessage("EDIT\nSAVED. THE PS4 HOME TILE KEEPS THE NAME, FOLDER AND OPTIONS IT WAS MADE WITH: REMOVE IT AND ADD IT "
                   "AGAIN TO FOLLOW THESE CHANGES.");
  RefreshGame(shell, game);
  return false;
}

void ChangeNonSteamCover(Shell& shell, const Game& game) {
  // the entry as saved: an edit on this page may have renamed it after the page opened
  auto games = orbisdesk::LoadNonSteamGames(NONSTEAM_FILE);
  orbisdesk::NonSteamGame current = game.ns;
  for (const auto& g : games)
    if (g.id == game.app) current = g;
  CoverPick pick;
  if (!ChooseCover(shell, current, &pick)) return;
  for (auto& g : games)
    if (g.id == game.app) g.cover = CoverSource(pick);
  StoreGames(games);
  SaveCover(shell, game.app, pick);
  note("PWSTEAM nonsteam cover kind=%d provider=%s", pick.kind, pick.provider.empty() ? (pick.kind == 1 ? "file" : "-") : pick.provider.c_str());
}

void NonSteamScreen(Shell& shell, const Game& game) {
  int focus = 0;
  trace_note("PWSTEAM bigpicture game_page open non_steam=1");
#ifdef GOG_STORE
  nonsteam_redist_steps.erase(game.ns.id);  // the folder may have changed since the last visit
#endif
  for (;;) {
    std::vector<NonSteamAction> actions;
    bp::GameView view = NonSteamView(shell, game, &actions);
    if (focus >= static_cast<int>(actions.size())) focus = 0;
    view.focus = focus;
    Present([&](bp::Painter& p) { bp::DrawGame(p, view); });
    const unsigned button = steam_ui_wait_for(STEAM_UI_CROSS | STEAM_UI_CIRCLE | STEAM_UI_TRIANGLE | STEAM_UI_SQUARE |
                                                  STEAM_UI_LEFT | STEAM_UI_RIGHT | STEAM_UI_OPTIONS,
                                              2000);
    if (!button) {
      RefreshGame(shell, game);  // a drive plugged in, a game that ended
      continue;
    }
    if (button == STEAM_UI_CIRCLE) return;
    if (button == STEAM_UI_LEFT || button == STEAM_UI_RIGHT) {
      const int n = static_cast<int>(actions.size());
      if (n) focus = (focus + (button == STEAM_UI_RIGHT ? 1 : n - 1)) % n;
      continue;
    }
    NonSteamAction action;
    if (button == STEAM_UI_CROSS) {
      if (actions.empty() || view.disabled[static_cast<std::size_t>(focus)]) continue;
      action = actions[static_cast<std::size_t>(focus)];
    } else if (button == STEAM_UI_SQUARE) {
      if (view.state != bp::kInstalled) continue;
      action = kNsCover;
    } else if (button == STEAM_UI_OPTIONS) {  // its confirmation names the PS4 Home tile it removes too
      if (view.state == bp::kRunning) continue;
      action = kNsRemove;
    } else {  // triangle
      if (view.state == bp::kRunning) continue;
      action = kNsEdit;
    }
    switch (action) {
      case kNsPlay: PlayGame(shell, game); break;
      case kNsResume: WaitForGame(shell); break;
      case kNsCover: ChangeNonSteamCover(shell, game); break;
      case kNsEdit:
        if (EditNonSteam(shell, game)) return;
        break;
      case kNsRemove:
        if (RemoveNonSteam(shell, game)) return;
        break;
      case kNsCheck: break;
      case kNsHomeTile: NonSteamHomeTile(shell, game); break;
      case kNsMicrosoftVc:
#ifdef GOG_STORE
        ChooseMicrosoftVc(shell, game);
#endif
        break;
    }
#ifdef GOG_STORE
    if (action == kNsPlay || action == kNsEdit) nonsteam_redist_steps.erase(game.ns.id);
#endif
    RefreshGame(shell, game);
  }
}

// ---- an installed Steam game's executable (2026-11-29) ----
// The EXECUTABLE button on a Steam game's page edits what Play starts the way Edit does for a non-Steam game: the
// program (any exe in the game's folder), the folder it starts in and its launch options (orbisdesk::LaunchOverride,
// kept in the game's folder). Saving, or going back to Steam's entry, rewrites the launch plan and the shortcuts, as a
// launch mode change does. Logs carry outcomes only.

// `unix_path` as a path in the game's folder `root` ('/' separators, "" for the folder itself); false when outside
bool InGameFolder(const std::string& root, const std::string& unix_path, std::string* relative) {
  const std::string a = orbisdesk::LowerAscii(unix_path), b = orbisdesk::LowerAscii(root);
  if (a == b) {
    relative->clear();
    return true;
  }
  if (a.size() <= b.size() + 1 || a.compare(0, b.size(), b) != 0 || a[b.size()] != '/') return false;
  *relative = unix_path.substr(root.size() + 1);
  return true;
}

void ApplyLaunchChange(const Game& game, const std::string& root, const orbisdesk::InstalledRecord& record) {
  RefreshLaunchPlan(game.app);
  orbisdesk::InstallResult installed;
  installed.ok = true;
  installed.launches = record.launches;
  installed.checks = record.checks;
  const auto links = orbisdesk::WriteGameShortcuts(game.app, game.name, installed, root, record.language, "", ReadColdClient(root).on);
  note("PWSTEAM launch_exe shortcuts desktop=%d start=%d launcher=%d failed=%d", !links.desktop.empty(), !links.start.empty(),
       links.launcher, links.failed);
}

void SteamExecutableScreen(Shell& shell, const Game& game, const orbisdesk::InstalledRecord& record) {
  const std::string root = GameRoot(game.app);
  if (root.empty()) return;
  auto edited = orbisdesk::ReadLaunchOverride(root);
  const bool had = edited.set;
  auto windows = [&](const std::string& relative) {
    return relative.empty() || relative == "." ? orbisdesk::StorageWindowsPath(root, "") : orbisdesk::StorageWindowsPath(root, relative);
  };
  auto program_folder = [&] {
    const auto slash = edited.program.rfind('/');
    return slash == std::string::npos ? std::string() : edited.program.substr(0, slash);
  };
  trace_note("PWSTEAM launch_exe open chosen=%d", had);
  int selected = 0;
  for (;;) {
    bp::DetailsView view;
    view.label = "EXECUTABLE";
    view.cover = CoverFor(shell, game);
    view.title = game.name;
    const std::string steams = record.executable.empty() ? "STEAM'S ENTRY" : "STEAM'S: " + Basename(record.executable);
    view.rows = {{"Program", edited.set ? windows(edited.program) : steams, false, !edited.set},
                 {"Start in", edited.set ? windows(edited.folder.empty() ? program_folder() : edited.folder) : "AS STEAM SAYS", false, !edited.set},
                 {"Launch options", edited.set ? (edited.arguments.empty() ? "NONE" : edited.arguments) : "AS STEAM SAYS", false, !edited.set}};
    view.buttons = {"SAVE", "USE STEAM'S", "CANCEL"};
    view.selected = selected;
    view.note = "Play, the game's Desktop and Start shortcuts and Steam links start the program chosen here, in the launch mode "
                "the game has. It is kept in the game's folder: it stays after restarts, Verify and moves. Only programs in "
                "the game's folder can be chosen.";
    view.hints = {{bp::kNoButton, bp::kUpDown, "CHOOSE"}, {bp::kCross, "", selected < 3 ? "CHANGE" : "SELECT"},
                  {bp::kNoButton, "OPTIONS", "SAVE"}, {bp::kCircle, "", "CANCEL"}};
    Present([&](bp::Painter& p) { bp::DrawDetails(p, view); });
    const unsigned button = steam_ui_wait(STEAM_UI_UP | STEAM_UI_DOWN | STEAM_UI_LEFT | STEAM_UI_RIGHT | STEAM_UI_CROSS |
                                          STEAM_UI_CIRCLE | STEAM_UI_OPTIONS);
    if (button == STEAM_UI_CIRCLE) return;
    if (button == STEAM_UI_UP && selected > 0) --selected;
    else if (button == STEAM_UI_DOWN && selected < 5) ++selected;
    else if ((button == STEAM_UI_LEFT || button == STEAM_UI_RIGHT) && selected >= 3)
      selected = 3 + (selected - 3 + (button == STEAM_UI_RIGHT ? 1 : 2)) % 3;
    else if (button == STEAM_UI_OPTIONS || (button == STEAM_UI_CROSS && (selected == 3 || selected == 4))) {
      if (button == STEAM_UI_CROSS && selected == 4) edited = orbisdesk::LaunchOverride{};
      if (!edited.set && !had) return;  // nothing to change
      const bool saved = orbisdesk::WriteLaunchOverride(root, edited);
      note("PWSTEAM launch_exe set app=%u chosen=%d saved=%d", game.app, edited.set, saved);
      if (!saved) {
        StorageMessage("EXECUTABLE\n" + game.name + "\nTHE CHOICE COULD NOT BE SAVED IN THE GAME'S FOLDER.");
        return;
      }
      ApplyLaunchChange(game, root, record);
      return;
    } else if (button == STEAM_UI_CROSS && selected == 5) {
      return;
    } else if (button == STEAM_UI_CROSS && selected == 0) {
      const std::string program = BrowseFor("CHOOSE THE PROGRAM", {".exe"},
                                            "The game's folder is first. Only folders, .exe files and shortcuts are shown; "
                                            "the name on the right is the one the exe carries.",
                                            root);
      if (program.empty()) continue;
      const std::string unix_path = orbisdesk::WindowsToUnix(program);
      std::string relative;
      if (unix_path.empty() || !InGameFolder(root, unix_path, &relative) || relative.empty()) {
        StorageMessage("EXECUTABLE\nCHOOSE A PROGRAM IN THE GAME'S FOLDER (" + Upper(orbisdesk::StorageWindowsPath(root, "")) + ").");
        continue;
      }
      if (!orbisdesk::ReadExeInfo(unix_path).pe) {
        StorageMessage("EXECUTABLE\nTHIS FILE IS NOT A WINDOWS PROGRAM.");
        continue;
      }
      edited.set = true;
      edited.program = relative;
      edited.folder.clear();
      edited.arguments.clear();
      // Steam's own entry for the same exe brings its arguments
      for (const auto& launch : record.launches)
        if (orbisdesk::LowerAscii(launch.executable) == orbisdesk::LowerAscii(relative)) edited.arguments = launch.arguments;
    } else if (button == STEAM_UI_CROSS && selected == 1) {
      if (!edited.set) {
        StorageMessage("EXECUTABLE\nCHOOSE THE PROGRAM FIRST. UNTIL THEN THE GAME STARTS AS STEAM SAYS.");
        continue;
      }
      std::string folder = windows(edited.folder.empty() ? program_folder() : edited.folder);
      if (!Keyboard("START IN", view.cover, &folder, 240)) continue;
      std::string relative;
      const std::string unix_path = orbisdesk::WindowsToUnix(folder);
      if (unix_path.empty() || !orbisdesk::PathExists(unix_path) || !InGameFolder(root, unix_path, &relative)) {
        StorageMessage("EXECUTABLE\nTHE FOLDER HAS TO BE THE GAME'S FOLDER OR ONE INSIDE IT.");
        continue;
      }
      edited.folder = relative.empty() ? "." : relative;
    } else if (button == STEAM_UI_CROSS && selected == 2) {
      if (!edited.set) {
        StorageMessage("EXECUTABLE\nCHOOSE THE PROGRAM FIRST. UNTIL THEN THE GAME STARTS AS STEAM SAYS.");
        continue;
      }
      std::string options = edited.arguments;
      if (Keyboard("LAUNCH OPTIONS", view.cover, &options, 240)) edited.arguments = options;
    }
  }
}
