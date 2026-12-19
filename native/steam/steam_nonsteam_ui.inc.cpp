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
  return pick.provider == "wikipedia" ? "来自 Wikipedia" : "来自 Steam 商店";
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
  view.hints = {{bp::kCross, "", "输入"}, {bp::kSquare, "", "删除"}, {bp::kTriangle, "", "空格"},
                {bp::kNoButton, "OPTIONS", "完成"}, {bp::kCircle, "", "取消"}};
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
      view.empty = orbisdesk::PathExists(dir) ? "此文件夹中没有可显示内容。" : "此磁盘未连接。";
      view.note = note_text;
      view.hints = {{bp::kNoButton, bp::kUpDown, "选择"}, {bp::kCross, "", "打开 / 选定"}, {bp::kNoButton, bp::kLeftRight, "磁盘"},
                    {bp::kTriangle, "", "上一级目录"}, {bp::kCircle, "", "取消"}};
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
            if (link.ok && orbisdesk::LowerAscii(link.target).find(".exe") != std::string::npos) return link.target;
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
        choice.label = "游戏目录内";
        choice.sub = "名为 cover 的图片";
      } else if (pick.provider == "wikipedia") {
        choice.label = "来自 Wikipedia";
        choice.sub = wiki_term.empty() ? "游戏词条" : "以名称 " + Upper(wiki_term);
      } else {
        choice.label = store_seen == 0 ? "来自 Steam 商店" : "其他匹配 · Steam";
        choice.sub = store_seen == 0 ? "名称最佳匹配" : std::to_string(store_seen + 1) + " / " + std::to_string(store_count);
        ++store_seen;
      }
      view.choices.push_back(choice);
    }
    const int search_at = static_cast<int>(view.choices.size());
    bp::CoverChoice search;
    search.cover.app = game.id;
    search.cover.name = game.name;
    search.label = "搜索 Wikipedia";
    search.sub = wiki_found ? "用其他名称" : "未找到 · 试试其他名称";
    view.choices.push_back(search);
    bp::CoverChoice file;
    file.cover.app = game.id;
    file.cover.name = game.name;
    if (!file_pick.pixels.empty()) {
      images.back() = {orbisdesk::Covers::kWidth, orbisdesk::Covers::kHeight, file_pick.pixels.data()};
      file.cover.art = &images.back();
    }
    file.label = "本机图片";
    file.sub = "你选择的 .jpg 或 .png";
    view.choices.push_back(file);
    bp::CoverChoice plain;
    plain.cover.app = game.id;
    plain.cover.name = game.name;
    plain.label = "纯色磁贴";
    plain.sub = "颜色与首字母";
    view.choices.push_back(plain);
    const int n = static_cast<int>(view.choices.size());
    if (selected >= n) selected = n - 1;
    view.selected = selected;
    view.note = found.empty()
                    ? "游戏目录内没有名为 cover 的图片，Steam 商店与 Wikipedia 也未找到同名游戏，或无法连接。可用搜索 Wikipedia 按你输入的名称重新查找。"
                    : "封面取自游戏目录，其次为 Steam 商店与 Wikipedia，按游戏名称查找并保存在本机。仅取用图片。";
    view.hints = {{bp::kNoButton, bp::kLeftRight, "选择"}, {bp::kCross, "", selected == search_at ? "搜索" : "使用此封面"},
                  {bp::kCircle, "", "返回"}};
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
        if (!Keyboard("搜索 Wikipedia", cover, &term, 100) || orbisdesk::CleanName(term).empty()) continue;
        term = orbisdesk::CleanName(term);
        Splash("正在搜索 Wikipedia");
        auto again = WikipediaCovers(shell, game.name, game.program, true, 1, term);
        if (again.empty()) {
          StorageMessage("搜索 Wikipedia\n未找到名为 " + Upper(term) + " 的带图游戏词条，或无法连接 Wikipedia。");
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
    view.label = adding ? "添加非 Steam 游戏" : "编辑";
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
    const std::string cover_value = *cover_chosen ? (cover->kind == 0 ? ProviderLabel(*cover) : cover->kind == 1 ? "本机图片" : "纯色磁贴")
                                    : adding     ? "按名称找到"
                                                 : "保留当前封面";
    view.rows = {{"名称", game->name, false, false},
                 {"程序", game->program, false, true},
                 {"起始目录", game->folder, false, true},
                 {"启动选项", game->options.empty() ? "无" : game->options, false, true},
                 {"封面", cover_value, false, false}};
    view.buttons = {adding ? "加入库" : "保存", "取消"};
    view.selected = selected;
    view.note = adding ? "添加不会改动游戏文件，也不会改动其桌面与开始菜单快捷方式。" : "";
    view.hints = {{bp::kNoButton, bp::kUpDown, "选择"}, {bp::kCross, "", selected < 5 ? "更改" : "选定"},
                  {bp::kNoButton, "OPTIONS", adding ? "加入库" : "保存"}, {bp::kCircle, "", "取消"}};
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
          if (Keyboard("名称", view.cover, &name, 100) && !name.empty()) {
            game->name = name;
            game->named = true;
          }
          break;
        }
        case 1: {
          const std::string program = BrowseFor("选择程序", {".exe"},
                                                "仅显示文件夹、.exe 文件与快捷方式；右侧名称为 exe 自带名称。");
          if (!program.empty()) {
            game->program = program;
            game->folder = orbisdesk::WindowsFolder(program);
            game->id = orbisdesk::NonSteamId(program);
          }
          break;
        }
        case 2: {
          std::string folder = game->folder;
          if (Keyboard("起始目录", view.cover, &folder, 240) && folder.size() >= 2 && folder[1] == ':') game->folder = folder;
          break;
        }
        case 3: {
          std::string options = game->options;
          if (Keyboard("启动选项", view.cover, &options, 240)) game->options = options;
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
      Splash(adds.size() == 1 ? "正在查找封面"
                              : "正在添加 " + std::to_string(adds.size()) + " 个游戏 · 封面 " + std::to_string(i + 1));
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
  if (!ok) StorageMessage("添加非 Steam 游戏\n游戏列表无法保存到本机。");
  shell.nonsteam_dirty = true;
  return ok;
}

// One game, browsed for: its details first.
void AddBrowsed(Shell& shell) {
  const std::string program = BrowseFor("浏览选择 exe", {".exe"},
                                        "仅显示文件夹、.exe 文件与快捷方式；右侧名称为 exe 自带名称。");
  if (program.empty()) return;
  for (const auto& g : orbisdesk::LoadNonSteamGames(NONSTEAM_FILE))
    if (g.id == orbisdesk::NonSteamId(program)) {
      StorageMessage("添加非 Steam 游戏\n此程序已在库中，名称为 " + Upper(g.name) + "。");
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

// The add flow from the Library's tile or Settings: the games found on the console, or the browser.
void AddNonSteam(Shell& shell) {
  Splash("LOOKING FOR GAMES ON THIS CONSOLE");
  std::set<std::string> known;
  for (const auto& g : orbisdesk::LoadNonSteamGames(NONSTEAM_FILE)) known.insert(orbisdesk::LowerAscii(g.program));
  std::vector<std::string> skip = {orbisdesk::Roots().drive_c + "/orbis", orbisdesk::Roots().drive_c + "/windows",
                                   orbisdesk::Roots().z + "/orbisdesk"};
  for (const auto& game : shell.library.games)
    if (!game.non_steam && Info(shell, game).installed) skip.push_back(GameRoot(game.app));
  for (const auto& usb : orbisdesk::Roots().usb) skip.push_back(usb + "/Steam Games");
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
    view.subtitle = "来自桌面与开始菜单快捷方式，以及 C: 与 USB 磁盘上的游戏文件夹 · 不含 Steam 游戏";
    for (std::size_t i = 0; i < found.size(); ++i)
      view.rows.push_back({found[i].name, found[i].program, found[i].arch, found[i].shortcut, ticked[i]});
    view.selected = selected;
    view.empty = "未在快捷方式或游戏文件夹中找到游戏。按方块键浏览选择 exe。";
    view.note = "安装、卸载、更新与崩溃报告程序已排除。已在库中的游戏不再列出。名称与封面可稍后在游戏页面更改。";
    view.hints = {{bp::kNoButton, bp::kUpDown, "选择"}, {bp::kCross, "", "勾选"}, {bp::kSquare, "", "浏览"},
                  {bp::kNoButton, "OPTIONS", "添加已勾选"}, {bp::kCircle, "", "取消"}};
    Present([&](bp::Painter& p) { bp::DrawFound(p, view); });
    const unsigned button = steam_ui_wait(STEAM_UI_UP | STEAM_UI_DOWN | STEAM_UI_CROSS | STEAM_UI_CIRCLE | STEAM_UI_SQUARE |
                                          STEAM_UI_OPTIONS);
    const int n = static_cast<int>(found.size());
    if (button == STEAM_UI_CIRCLE) return;
    if (button == STEAM_UI_UP && selected > 0) --selected;
    else if (button == STEAM_UI_DOWN && selected + 1 < n) ++selected;
    else if (button == STEAM_UI_CROSS && selected < n) ticked[static_cast<std::size_t>(selected)] = !ticked[static_cast<std::size_t>(selected)];
    else if (button == STEAM_UI_SQUARE) {
      AddBrowsed(shell);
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
enum NonSteamAction { kNsPlay, kNsResume, kNsCover, kNsEdit, kNsRemove, kNsCheck, kNsHomeTile };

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
  const std::string where = info.drive_name.empty() ? "本机" : Upper(info.drive_name);
  const bool running = !info.offline && NonSteamRunning(shell, game);
  if (info.offline) {
    view.state = bp::kOffline;
    view.cover.offline = true;
    view.status = info.external ? "重新连接 " + where + " 以游玩此游戏" : "程序已不在原位置";
    add("重新检查", kNsCheck);
    add("编辑", kNsEdit);
    view.note = info.external ? "游戏仍保留在库中。程序位于 " + info.letter + "，磁盘重新连接后即可再次启动。"
                              : "程序已被移动或删除。可用编辑将游戏指向新位置。";
    view.note_warn = true;
  } else if (running) {
    view.state = bp::kRunning;
    view.status = "运行中 · 由大屏幕模式启动";
    add(shell.running_app == game.app ? "继续游戏" : "运行中", kNsResume, shell.running_app != game.app);
    add("编辑", kNsEdit, true);
    view.note = "编辑或移除游戏前请先关闭游戏（OPTIONS）。覆盖层菜单的 Steam 入口可在游戏运行时返回本页。";
  } else {
    view.state = bp::kInstalled;
    view.status = "位于 " + where;
    view.cross_hint = InOrbisDesk();  // #217: CROSS TO <the selected button>
    if (InOrbisDesk()) add("开始游戏", kNsPlay);
    add("更换封面", kNsCover);
    add("编辑", kNsEdit);
    if (InOrbisDesk() && HomeTilesAvailable()) add(HomeTileMade(game.app) ? "移除 PS4 磁贴" : "添加到 PS4 主屏幕", kNsHomeTile);
    view.note = "开始游戏会通过桌面启动程序，与启动 Steam 游戏方式相同。游戏关闭后返回大屏幕模式。非 Steam 游戏不使用 Steam 模拟器。";
  }
  const auto exe = info.offline ? orbisdesk::ExeInfo{} : orbisdesk::ReadExeInfo(orbisdesk::WindowsToUnix(game.ns.program));
  view.facts.push_back({"程序", game.ns.program});
  if (exe.pe) view.facts.push_back({"启动程序", orbisdesk::WindowsBasename(game.ns.program) + " · " + ArchName(exe.arch)});
  view.facts.push_back({"起始目录", game.ns.folder});
  view.facts.push_back({"启动选项", game.ns.options.empty() ? "无" : game.ns.options});
  const auto played = shell.played.find(game.app);
  view.facts.push_back({"上次游玩", played == shell.played.end() ? "从未在大屏幕模式游玩" : PlayedWhen(played->second)});
  view.hints = {{bp::kCross, "", view.buttons.empty() ? "" : view.buttons[0]}, {bp::kNoButton, bp::kLeftRight, "操作"}};
  if (view.state == bp::kInstalled) view.hints.push_back({bp::kSquare, "", "更换封面"});
  if (view.state != bp::kRunning) view.hints.push_back({bp::kTriangle, "", "编辑"});
  // as a Steam game's UNINSTALL (8ef7c64): OPTIONS, not a button in the row
  if (view.state != bp::kRunning) view.hints.push_back({bp::kNoButton, "OPTIONS", "从库中移除"});
  view.hints.push_back({bp::kCircle, "", "返回"});
  return view;
}

// True when the game left the library (the page must close).
// A game with a PS4 Home tile takes it along: the tile would otherwise outlive the only page that can remove it. The
// tile goes first; if it cannot (the installer refused), the game stays in the library and the message says why.
bool RemoveNonSteam(Shell& shell, const Game& game) {
  const bool tile = HomeTileMade(game.app);
  if (!Confirm("从库中移除", game.name,
               std::string("游戏将从大屏幕模式移除。其文件与桌面、开始菜单快捷方式保留在原处。") +
                   (tile ? " PS4 主屏幕磁贴也将一并移除。" : ""),
               "移除", "取消", true, 1))
    return false;
  if (tile && !HomeTileRemove(game, false)) return false;
  auto games = orbisdesk::LoadNonSteamGames(NONSTEAM_FILE);
  games.erase(std::remove_if(games.begin(), games.end(), [&](const orbisdesk::NonSteamGame& g) { return g.id == game.app; }),
              games.end());
  if (!StoreGames(games)) {
    StorageMessage("从库中移除\n游戏列表无法保存到本机。");
    return false;
  }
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
    StorageMessage("编辑\n" WARN_LINE "此游戏已有 PS4 主屏幕磁贴。选择其他程序前请先移除磁贴。");
    return false;
  }
  auto games = orbisdesk::LoadNonSteamGames(NONSTEAM_FILE);
  if (edited.id != game.app)
    for (const auto& g : games)
      if (g.id == edited.id) {
        StorageMessage("编辑\n该程序已在库中，名称为 " + Upper(g.name) + "。");
        return false;
      }
  for (auto& g : games)
    if (g.id == game.app) {
      if (chosen) edited.cover = CoverSource(cover);
      g = edited;
    }
  if (!StoreGames(games)) {
    StorageMessage("编辑\n游戏列表无法保存到本机。");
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
  note("PWSTEAM nonsteam edited program_changed=%d cover=%d", edited.id != game.app, chosen);
  shell.nonsteam_dirty = true;
  if (edited.id != game.app) return true;
  // the same entry: the page shows the new values at once
  for (auto& g : shell.library.games)
    if (g.app == game.app) g.name = edited.name, g.ns = edited;
  if (tile && (edited.name != game.ns.name || edited.folder != game.ns.folder || edited.options != game.ns.options))
    StorageMessage("编辑\n已保存。PS4 主屏幕磁贴仍沿用创建时的名称、目录与选项：如需跟随这些更改，请移除后重新添加。");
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
    }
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
    view.label = "可执行文件";
    view.cover = CoverFor(shell, game);
    view.title = game.name;
    const std::string steams = record.executable.empty() ? "Steam 默认入口" : "Steam 默认： " + Basename(record.executable);
    view.rows = {{"程序", edited.set ? windows(edited.program) : steams, false, !edited.set},
                 {"起始目录", edited.set ? windows(edited.folder.empty() ? program_folder() : edited.folder) : "按 Steam 默认", false, !edited.set},
                 {"启动选项", edited.set ? (edited.arguments.empty() ? "无" : edited.arguments) : "按 Steam 默认", false, !edited.set}};
    view.buttons = {"保存", "用 Steam 默认", "取消"};
    view.selected = selected;
    view.note = "开始游戏、游戏的桌面与开始菜单快捷方式及 Steam 链接都将启动此处选定的程序，沿用游戏原有启动模式。选择保存在游戏目录：重启、校验与移动后保留。仅可选择游戏目录内的程序。";
    view.hints = {{bp::kNoButton, bp::kUpDown, "选择"}, {bp::kCross, "", selected < 3 ? "更改" : "选定"},
                  {bp::kNoButton, "OPTIONS", "保存"}, {bp::kCircle, "", "取消"}};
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
        StorageMessage("可执行文件\n" + game.name + "\n选择未能保存到游戏目录。");
        return;
      }
      ApplyLaunchChange(game, root, record);
      return;
    } else if (button == STEAM_UI_CROSS && selected == 5) {
      return;
    } else if (button == STEAM_UI_CROSS && selected == 0) {
      const std::string program = BrowseFor("选择程序", {".exe"},
                                            "先显示游戏目录。仅显示文件夹、.exe 文件与快捷方式；右侧名称为 exe 自带名称。",
                                            root);
      if (program.empty()) continue;
      const std::string unix_path = orbisdesk::WindowsToUnix(program);
      std::string relative;
      if (unix_path.empty() || !InGameFolder(root, unix_path, &relative) || relative.empty()) {
        StorageMessage("可执行文件\n请在游戏目录内选择程序（" + Upper(orbisdesk::StorageWindowsPath(root, "")) + "）。");
        continue;
      }
      if (!orbisdesk::ReadExeInfo(unix_path).pe) {
        StorageMessage("可执行文件\n此文件不是 Windows 程序。");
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
        StorageMessage("可执行文件\n请先选择程序。在此之前游戏将按 Steam 默认启动。");
        continue;
      }
      std::string folder = windows(edited.folder.empty() ? program_folder() : edited.folder);
      if (!Keyboard("起始目录", view.cover, &folder, 240)) continue;
      std::string relative;
      const std::string unix_path = orbisdesk::WindowsToUnix(folder);
      if (unix_path.empty() || !orbisdesk::PathExists(unix_path) || !InGameFolder(root, unix_path, &relative)) {
        StorageMessage("可执行文件\n目录必须是游戏目录或其子目录。");
        continue;
      }
      edited.folder = relative.empty() ? "." : relative;
    } else if (button == STEAM_UI_CROSS && selected == 2) {
      if (!edited.set) {
        StorageMessage("可执行文件\n请先选择程序。在此之前游戏将按 Steam 默认启动。");
        continue;
      }
      std::string options = edited.arguments;
      if (Keyboard("启动选项", view.cover, &options, 240)) edited.arguments = options;
    }
  }
}
