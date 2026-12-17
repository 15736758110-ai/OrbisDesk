// SPDX-License-Identifier: GPL-3.0-or-later
// The Epic account worker (native/epic/epic_account.cpp) against a fake Epic: device-code sign-in, the library with
// its filters, the saved sign-in and list on the next start, an expired sign-in, sign-out, and logs without secrets.
// Built and run by tests/test_epic_host.py.
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "epic_account.h"
#include "epic_install.h"
#include "epic_details.h"
#include "epic_launch.h"
#include "epic_library.h"
#include "epic_session.h"
#include "epic/chunk.h"
#include "epic/hash.h"
#include "epic/http.h"
#include "epic/manifest.h"

namespace pe = playden::epic;
namespace oe = orbisdesk::epic;
using playden::steam::HttpRequest;
using playden::steam::HttpResponse;

static int failures = 0;
#define CHECK(cond)                                                    \
  do {                                                                 \
    if (!(cond)) {                                                     \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      ++failures;                                                      \
    }                                                                  \
  } while (0)

constexpr char kGame1[] = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
constexpr char kGame2[] = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
constexpr char kDlc[] = "cccccccccccccccccccccccccccccccc";
constexpr char kEngine[] = "dddddddddddddddddddddddddddddddd";
constexpr char kAccount[] = "0123456789abcdef0123456789abcdef";
// a build of Game1: one 1024-byte program in one chunk of 800 bytes (Playden's epic_api_test JSON manifest)
constexpr char kManifest[] = R"({"ManifestFileVersion":"013000000000","bIsFileData":false,"AppID":"000000000000","AppNameString":"Game1","BuildVersionString":"1.9.1","LaunchExeString":"Bin\\Game.exe","LaunchCommand":"","FileManifestList":[{"Filename":"Bin/Game.exe","FileHash":"001002003004005006007008009010011012013014015016017018019020","FileChunkParts":[{"Guid":"0102030405060708090A0B0C0D0E0F10","Offset":"000000000000","Size":"000004000000"}]}],"ChunkHashList":{"0102030405060708090A0B0C0D0E0F10":"232003000000000000000000"},"ChunkShaList":{"0102030405060708090A0B0C0D0E0F10":"00112233445566778899aabbccddeeff00112233"},"DataGroupList":{"0102030405060708090A0B0C0D0E0F10":"005"},"ChunkFilesizeList":{"0102030405060708090A0B0C0D0E0F10":"032003000000"}})";

// ---- a synthetic Epic build (an update's test): each file in its own uncompressed chunk, named by its content, so a
// file two builds share is the same chunk ----
struct TestBuild {
  std::string version, manifest, sha1;
  std::map<std::string, std::string> chunks;  // ChunksV3/... -> the chunk's bytes on the CDN
};

std::string UeBlob(const void* data, std::size_t n) {
  std::string out;
  char three[4];
  for (std::size_t i = 0; i < n; ++i) {
    std::snprintf(three, sizeof(three), "%03u", static_cast<unsigned>(static_cast<const std::uint8_t*>(data)[i]));
    out += three;
  }
  return out;
}
std::string UeNumber(std::uint64_t value, std::size_t bytes) {
  std::uint8_t b[8];
  for (std::size_t i = 0; i < 8; ++i) b[i] = static_cast<std::uint8_t>(value >> (8 * i));
  return UeBlob(b, bytes);
}
std::string Hex(const pe::Sha1Digest& digest) {
  std::string out;
  char two[3];
  for (const auto byte : digest) {
    std::snprintf(two, sizeof(two), "%02x", byte);
    out += two;
  }
  return out;
}

TestBuild MakeBuild(const std::string& version, const std::vector<std::pair<std::string, std::string>>& files) {
  TestBuild b;
  b.version = version;
  std::string list, hashes, shas, groups, sizes, windows;
  for (const auto& [path, content] : files) {
    const auto sha = pe::Sha1Of(content.data(), content.size());
    pe::Guid guid;
    std::memcpy(&guid.a, sha.data(), 4);
    std::memcpy(&guid.b, sha.data() + 4, 4);
    std::memcpy(&guid.c, sha.data() + 8, 4);
    std::memcpy(&guid.d, sha.data() + 12, 4);
    playden::Bytes raw;
    CHECK(pe::EncodeTestChunk(guid, content.data(), content.size(), 7, false, nullptr, nullptr, &raw));
    pe::ChunkInfo info;
    info.guid = guid;
    info.rolling_hash = 7;
    info.sha1 = sha;
    info.group_number = pe::JsonChunkGroupNumber(guid);
    info.window_size = static_cast<std::uint32_t>(content.size());
    info.file_size = raw.size();
    b.chunks[pe::ChunkRelativePath(info, 13)] = std::string(raw.begin(), raw.end());
    const std::string g = guid.ToUpperHex(), sep = list.empty() ? "" : ",";
    char group[4];
    std::snprintf(group, sizeof(group), "%03u", static_cast<unsigned>(info.group_number));
    list += sep + "{\"Filename\":\"" + path + "\",\"FileHash\":\"" + UeBlob(sha.data(), 20) +
            "\",\"FileChunkParts\":[{\"Guid\":\"" + g + "\",\"Offset\":\"" + UeNumber(0, 4) + "\",\"Size\":\"" +
            UeNumber(content.size(), 4) + "\"}]}";
    hashes += sep + "\"" + g + "\":\"" + UeNumber(7, 8) + "\"";
    shas += sep + "\"" + g + "\":\"" + Hex(sha) + "\"";
    groups += sep + "\"" + g + "\":\"" + group + "\"";
    sizes += sep + "\"" + g + "\":\"" + UeNumber(raw.size(), 8) + "\"";
    windows += sep + "\"" + g + "\":\"" + UeNumber(content.size(), 4) + "\"";
  }
  b.manifest = "{\"ManifestFileVersion\":\"013000000000\",\"bIsFileData\":false,\"AppID\":\"000000000000\","
               "\"AppNameString\":\"Game1\",\"BuildVersionString\":\"" + version +
               "\",\"LaunchExeString\":\"Bin\\\\Game.exe\",\"LaunchCommand\":\"\",\"FileManifestList\":[" + list +
               "],\"ChunkHashList\":{" + hashes + "},\"ChunkShaList\":{" + shas + "},\"DataGroupList\":{" + groups +
               "},\"ChunkFilesizeList\":{" + sizes + "},\"ChunkWindowSizeList\":{" + windows + "}}";
  b.sha1 = Hex(pe::Sha1Of(b.manifest.data(), b.manifest.size()));
  return b;
}

struct FakeEpic {
  std::mutex mutex;
  int device_polls = 0;
  int catalog_requests = 0;
  int ownership_requests = 0;
  bool refuse_ownership = false;
  bool partner_launcher = false;
  const TestBuild* build = nullptr;  // Game1's live build; none: kManifest, without its chunk
  int chunk_requests = 0;
  int refreshes = 0;
  int kills = 0;
  bool reject_refresh = false;
  int generation = 0;  // the refresh token's number, rotated at each refresh

  HttpResponse Reply(long status, const std::string& body) {
    HttpResponse response;
    response.status_code = status;
    response.body.assign(body.begin(), body.end());
    return response;
  }

  std::string Tokens() {
    ++generation;
    return std::string("{\"access_token\":\"ACCESS-SECRET-") + std::to_string(generation) +
           "\",\"expires_in\":7200,\"refresh_token\":\"REFRESH-SECRET-" + std::to_string(generation) +
           "\",\"refresh_expires\":28800,\"account_id\":\"" + kAccount + "\",\"displayName\":\"Player One\"}";
  }

  HttpResponse operator()(const HttpRequest& request, const std::atomic<bool>&) {
    std::lock_guard<std::mutex> lock(mutex);
    const std::string body(request.body.begin(), request.body.end());
    const std::string& url = request.url;
    auto has = [&](const char* text) { return url.find(text) != std::string::npos; };
    if (has("/account/api/oauth/token")) {
      if (body.find("grant_type=client_credentials") != std::string::npos)
        return Reply(200, "{\"access_token\":\"CLIENT-SECRET\",\"expires_in\":14400}");
      if (body.find("grant_type=device_code") != std::string::npos) {
        if (++device_polls == 1)
          return Reply(400, "{\"errorCode\":\"errors.com.epicgames.account.oauth.authorization_pending\"}");
        return Reply(200, "{\"access_token\":\"CONSOLE-SECRET\"}");
      }
      if (body.find("grant_type=exchange_code") != std::string::npos) return Reply(200, Tokens());
      if (body.find("grant_type=refresh_token") != std::string::npos) {
        ++refreshes;
        if (reject_refresh)
          return Reply(400, "{\"errorCode\":\"errors.com.epicgames.account.auth_token.invalid_refresh_token\"}");
        if (body.find("REFRESH-SECRET-") == std::string::npos) return Reply(400, "{\"errorCode\":\"bad\"}");
        return Reply(200, Tokens());
      }
      return Reply(400, "{}");
    }
    if (has("/account/api/oauth/deviceAuthorization"))
      return Reply(200,
                   "{\"user_code\":\"ABCD1234\",\"device_code\":\"DEVICE-SECRET\","
                   "\"verification_uri\":\"https://www.epicgames.com/activate\","
                   "\"verification_uri_complete\":\"https://www.epicgames.com/activate?userCode=ABCD1234\","
                   "\"expires_in\":600,\"interval\":0}");
    if (has("/account/api/oauth/exchange")) return Reply(200, "{\"code\":\"EXCHANGE-SECRET\",\"expiresInSeconds\":300}");
    if (has("/account/api/oauth/sessions/kill")) {
      ++kills;
      return Reply(204, "");
    }
    if (has("/ecommerceintegration/api/public/platforms/EPIC/identities/")) {  // an ownership token
      ++ownership_requests;
      if (refuse_ownership) return Reply(403, "{\"errorCode\":\"errors.com.epicgames.ecommerce.not_owned\"}");
      const bool right = has(kAccount) && has("/ownershipToken") && request.method == playden::steam::HttpMethod::kPost &&
                         body == "nsCatalogItemId=8549e5bffe744f67933bf4f8689030c4%3Aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
      return right ? Reply(200, "OVT-SECRET-BYTES") : Reply(400, "{}");
    }
    if (url == "https://cdn.example/Builds/x/m.manifest") return Reply(200, build ? build->manifest : kManifest);
    if (build && url.rfind("https://cdn.example/Builds/x/", 0) == 0) {
      ++chunk_requests;
      const auto chunk = build->chunks.find(url.substr(std::string("https://cdn.example/Builds/x/").size()));
      return chunk == build->chunks.end() ? Reply(404, "") : Reply(200, chunk->second);
    }
    if (has("/launcher/api/public/assets/v2/platform/Windows/namespace/"))  // a manifest location, with its sidecar
      return Reply(200, "{\"elements\":[{\"hash\":\"" + (build ? build->sha1 : "71a98f230da730d1cab6c76a50574ad8ce9bdde1") +
                            "\",\"buildVersion\":\"" + (build ? build->version : "1.9.1") + "\","
                        "\"manifests\":[{\"uri\":\"https://cdn.example/Builds/x/m.manifest\"}],"
                        "\"sidecar\":{\"config\":\"{\\\"deploymentId\\\":\\\"dep0123\\\"}\"}}]}");
    if (has("/launcher/api/public/assets/Windows"))
      return Reply(200, std::string("[") +
                            "{\"appName\":\"Game1\",\"buildVersion\":\"1\",\"catalogItemId\":\"" + kGame1 +
                            "\",\"namespace\":\"ns1\",\"labelName\":\"Live\",\"assetId\":\"Game1\"}," +
                            "{\"appName\":\"Game2\",\"buildVersion\":\"1\",\"catalogItemId\":\"" + kGame2 +
                            "\",\"namespace\":\"ns2\",\"labelName\":\"Live\",\"assetId\":\"Game2\"}," +
                            "{\"appName\":\"Game2Dlc\",\"buildVersion\":\"1\",\"catalogItemId\":\"" + kDlc +
                            "\",\"namespace\":\"ns2\",\"labelName\":\"Live\",\"assetId\":\"Game2Dlc\"}," +
                            "{\"appName\":\"Engine\",\"buildVersion\":\"1\",\"catalogItemId\":\"" + kEngine +
                            "\",\"namespace\":\"ue\",\"labelName\":\"Live\",\"assetId\":\"Engine\"}]");
    if (has("/library/api/public/items"))
      return Reply(200, std::string("{\"records\":[{\"namespace\":\"ns1\",\"catalogItemId\":\"") + kGame1 +
                            "\",\"appName\":\"Game1\",\"sandboxType\":\"PUBLIC\"}],\"responseMetadata\":{}}");
    if (has("/catalog/api/shared/namespace/")) {
      ++catalog_requests;
      const char* ids[] = {kGame1, kGame2, kDlc};
      const char* titles[] = {"Zeta Game", "alpha game", "Alpha DLC"};
      for (int i = 0; i < 3; ++i) {
        if (!has(ids[i])) continue;
        std::string entry = std::string("{\"") + ids[i] + "\":{\"id\":\"" + ids[i] + "\",\"title\":\"" + titles[i] +
                            "\",\"keyImages\":[{\"type\":\"DieselGameBoxTall\",\"url\":\"https://cdn1.epicgames.com/" +
                            ids[i] + ".jpg\"}],\"categories\":[{\"path\":\"games\"}]";
        if (i == 2) entry += std::string(",\"mainGameItem\":{\"id\":\"") + kGame2 + "\"}";
        if (i == 0 && partner_launcher)
          entry += ",\"customAttributes\":{\"ThirdPartyManagedApp\":{\"type\":\"STRING\",\"value\":\"Origin\"}}";
        else if (i == 0)
          entry += ",\"developer\":\"Zeta Studio\",\"customAttributes\":{\"CanRunOffline\":{\"type\":\"STRING\","
                   "\"value\":\"false\"},\"OwnershipToken\":{\"type\":\"STRING\",\"value\":\"true\"}}";

        return Reply(200, entry + "}}");
      }
      return Reply(404, "{}");
    }
    return Reply(404, "{}");
  }
};

struct Logs {
  std::mutex mutex;
  std::vector<std::string> lines;
  void Add(const std::string& line) {
    std::lock_guard<std::mutex> lock(mutex);
    lines.push_back(line);
  }
  bool Leaks() {
    std::lock_guard<std::mutex> lock(mutex);
    for (const auto& line : lines)
      for (const char* secret : {"SECRET", "ABCD1234", "Player One", kAccount})
        if (line.find(secret) != std::string::npos) return true;
    return false;
  }
};

template <typename Ready>
bool WaitFor(oe::Account& account, Ready ready) {
  for (int i = 0; i < 3000; ++i) {
    if (ready(account.View())) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return false;
}

oe::Account::Options MakeOptions(const std::string& dir, FakeEpic& fake, Logs& logs) {
  oe::Account::Options options;
  options.dir = dir;
  options.transport = [&fake](const HttpRequest& request, const std::atomic<bool>& cancel) {
    return fake(request, cancel);
  };
  options.log = [&logs](const std::string& line) { logs.Add(line); };
  options.min_poll_seconds = 0;
  return options;
}

bool Exists(const std::string& path) {
  struct stat st;
  return stat(path.c_str(), &st) == 0;
}

std::string ReadFile(const std::string& path) {
  std::string text;
  if (FILE* file = std::fopen(path.c_str(), "rb")) {
    char buffer[4096];
    std::size_t got;
    while ((got = std::fread(buffer, 1, sizeof(buffer), file)) > 0) text.append(buffer, got);
    std::fclose(file);
  }
  return text;
}

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  const std::string dir = std::string(argv[1]) + "/epic";
  FakeEpic fake;
  Logs logs;

  {  // a corrective action: its name and Epic's page, also when Epic gives the page relative to its site
    auto parse = [](const std::string& body) {
      return playden::epic::ParseEpicError(std::vector<std::uint8_t>(body.begin(), body.end()));
    };
    const auto info = parse(R"({"errorCode":"errors.com.epicgames.oauth.corrective_action_required",)"
                            R"("correctiveAction":"PRIVACY_POLICY_ACCEPTANCE","continuationUrl":"/id/login/fix?c=1"})");
    CHECK(info.is_corrective_action());
    CHECK(info.corrective_action == "PRIVACY_POLICY_ACCEPTANCE");
    CHECK(info.continuation_url == "https://www.epicgames.com/id/login/fix?c=1");
    const auto odd = parse(R"({"errorCode":"x.corrective_action_required","correctiveAction":"A B
C",)"
                           R"("continuationUrl":"//example.com/x"})");
    CHECK(odd.corrective_action.empty());
    CHECK(odd.continuation_url.empty());
    CHECK(parse(R"({"continuationUrl":"https://example.com/x"})").continuation_url.empty());
  }

  {  // nothing saved: signed out; then a device-code sign-in and the library
    oe::Account account(MakeOptions(dir, fake, logs));
    account.Start();
    CHECK(WaitFor(account, [](const oe::AccountView& v) { return v.state == oe::AccountState::kSignedOut; }));
    account.SignIn();
    CHECK(WaitFor(account, [](const oe::AccountView& v) {
      return v.state == oe::AccountState::kSignedIn && !v.loading;
    }));
    const auto view = account.View();
    CHECK(view.display_name == "Player One");
    CHECK(fake.device_polls == 2);
    // the engine asset is never asked about; the DLC is read and hidden; titles sort without case
    CHECK(fake.catalog_requests == 3);
    CHECK(view.games.size() == 2);
    if (view.games.size() == 2) {
      CHECK(view.games[0].title == "alpha game");
      CHECK(view.games[1].title == "Zeta Game");
      CHECK(view.games[1].cover_url == std::string("https://cdn1.epicgames.com/") + kGame1 + ".jpg");
    }
    CHECK(Exists(dir + "/session.bin"));
    CHECK(Exists(dir + "/library.txt"));
  }

  {  // the code page shows the code and the page with it in
    FakeEpic slow;
    Logs quiet;
    const std::string other = std::string(argv[1]) + "/epic-code";
    auto options = MakeOptions(other, slow, quiet);
    options.min_poll_seconds = 60;  // stays on the code until canceled
    oe::Account account(options);
    account.Start();
    CHECK(WaitFor(account, [](const oe::AccountView& v) { return v.state == oe::AccountState::kSignedOut; }));
    account.SignIn();
    CHECK(WaitFor(account, [](const oe::AccountView& v) { return v.state == oe::AccountState::kCode; }));
    const auto view = account.View();
    CHECK(view.user_code == "ABCD1234");
    CHECK(view.verify_url == "https://www.epicgames.com/activate?userCode=ABCD1234");
    account.CancelSignIn();
    CHECK(WaitFor(account, [](const oe::AccountView& v) { return v.state == oe::AccountState::kSignedOut; }));
    CHECK(slow.device_polls == 0);
  }

  {  // the next start: the saved sign-in is refreshed and the saved list needs no catalog requests
    const int catalog_before = fake.catalog_requests;
    oe::Account account(MakeOptions(dir, fake, logs));
    account.Start();
    CHECK(WaitFor(account, [](const oe::AccountView& v) {
      return v.state == oe::AccountState::kSignedIn && !v.loading;
    }));
    CHECK(fake.refreshes == 1);
    CHECK(fake.catalog_requests == catalog_before);
    CHECK(account.View().games.size() == 2);
    CHECK(account.View().message.empty());
    // the rotated refresh token was saved
    oe::SavedSession saved;
    CHECK(oe::LoadSession(dir, &saved) == orbisdesk::SessionFileError::kNone);
    CHECK(saved.refresh_token == "REFRESH-SECRET-" + std::to_string(fake.generation));
    CHECK(saved.display_name == "Player One");
  }

  {  // Epic refuses the saved sign-in: signed out, and nothing of it is kept
    fake.reject_refresh = true;
    oe::Account account(MakeOptions(dir, fake, logs));
    account.Start();
    CHECK(WaitFor(account, [](const oe::AccountView& v) { return v.state == oe::AccountState::kSignedOut; }));
    CHECK(!account.View().message.empty());
    CHECK(account.View().games.empty());
    CHECK(!Exists(dir + "/session.bin"));
    CHECK(!Exists(dir + "/library.txt"));
    fake.reject_refresh = false;
  }

  {  // sign in again, then sign out: Epic's session is ended and the files are gone
    oe::Account account(MakeOptions(dir, fake, logs));
    account.Start();
    CHECK(WaitFor(account, [](const oe::AccountView& v) { return v.state == oe::AccountState::kSignedOut; }));
    fake.device_polls = 0;
    account.SignIn();
    CHECK(WaitFor(account, [](const oe::AccountView& v) {
      return v.state == oe::AccountState::kSignedIn && !v.loading;
    }));
    // a token for the installer, from another thread: refreshed when Epic refused it, none once canceled
    std::atomic<bool> go{false}, stop{true};
    oe::WorkToken first;
    std::thread asker([&] { first = account.Token(go); });
    asker.join();
    CHECK(first.status == oe::WorkToken::Status::kOk);
    CHECK(first.token.rfind("ACCESS-SECRET-", 0) == 0);
    CHECK(first.account_id == kAccount);
    CHECK(first.generation > 0);
    const int refreshes_before = fake.refreshes;
    CHECK(account.Token(go).generation == first.generation);  // still good: no refresh
    CHECK(fake.refreshes == refreshes_before);
    account.InvalidateToken(first.generation);
    const auto second = account.Token(go);
    CHECK(second.status == oe::WorkToken::Status::kOk);
    CHECK(second.generation > first.generation);
    CHECK(second.token != first.token);
    CHECK(fake.refreshes == refreshes_before + 1);
    account.InvalidateToken(first.generation);  // an older generation changes nothing
    CHECK(account.Token(go).generation == second.generation);
    CHECK(account.Token(stop).status == oe::WorkToken::Status::kCanceled);

    // Play's sign-in arguments: a fresh exchange code, the account and the game, as Epic's launcher gives them
    {
      oe::InstallRecord record;
      record.app_name = "1fb35ad93dd64570a1a8b08525ea83de";
      record.namespace_id = "8549e5bffe744f67933bf4f8689030c4";
      record.catalog_item_id = kGame1;
      std::vector<std::string> lines;
      const auto transport = [&fake](const HttpRequest& request, const std::atomic<bool>& cancel) {
        return fake(request, cancel);
      };
      auto sign_in = oe::PrepareSignIn(account, record, transport, "", go, [&](const std::string& line) { lines.push_back(line); });
      CHECK(sign_in.status == oe::LaunchSignIn::Status::kOk);
      CHECK(sign_in.arguments == "-AUTH_LOGIN=unused -AUTH_PASSWORD=EXCHANGE-SECRET -AUTH_TYPE=exchangecode "
                                 "-epicapp=1fb35ad93dd64570a1a8b08525ea83de -epicenv=Prod -EpicPortal "
                                 "-epicusername=\"Player One\" -epicuserid=" + std::string(kAccount) +
                                 " -epiclocale=en -epicsandboxid=8549e5bffe744f67933bf4f8689030c4"
                                 " -epicdeploymentid=dep0123");
      CHECK(sign_in.learned_deployment && record.deployment_id == "dep0123");
      CHECK(sign_in.ownership_token.empty() && fake.ownership_requests == 0);  // this game needs none
      // a game whose manifest asks for an ownership token gets one, named by -epicovt
      record.ownership_token = true;
      auto owned = oe::PrepareSignIn(account, record, transport, "Z:\\orbisdesk\\epic\\launch.ovt", go,
                                     [&](const std::string& line) { lines.push_back(line); });
      CHECK(owned.status == oe::LaunchSignIn::Status::kOk && owned.ownership_token == "OVT-SECRET-BYTES");
      CHECK(owned.arguments.find(" -epicovt=Z:\\orbisdesk\\epic\\launch.ovt") != std::string::npos);
      for (const auto& line : lines) CHECK(line.find("OVT-SECRET") == std::string::npos);
      // Epic refusing it: no start, whatever the game's offline flag says
      fake.refuse_ownership = true;
      auto refused = oe::PrepareSignIn(account, record, transport, "Z:\\x.ovt", go, nullptr);
      CHECK(refused.ownership_failed && refused.status == oe::LaunchSignIn::Status::kRejected &&
            refused.arguments.empty() && refused.ownership_token.empty());
      fake.refuse_ownership = false;
      record.ownership_token = false;
      // a record that has its deployment id isn't asked again, and keeps it through a save
      CHECK(!oe::PrepareSignIn(account, record, transport, "", go, nullptr).learned_deployment);
      // a game's page details before it is installed: the manifest's sizes and the catalog's flags
      std::vector<std::string> said;
      auto details = oe::FetchGameDetails(account, "ns1", kGame1, "Game1", transport, go,
                                          [&](const std::string& line) { said.push_back(line); });
      CHECK(details.status == oe::GameDetails::Status::kOk);
      CHECK(details.download_bytes == 800 && details.install_bytes == 1024 && details.files == 1);
      CHECK(details.build_version == "1.9.1" && details.launch_exe == "Bin/Game.exe");
      CHECK(!details.can_run_offline && details.ownership_token && !details.installer_only);
      CHECK(details.developer == "Zeta Studio");
      CHECK(!said.empty() && said.back().find("download=800 install=1024") != std::string::npos);
      for (const auto& line : said) CHECK(line.find("ACCESS-SECRET") == std::string::npos);
      CHECK(details.dlc.empty() && !details.dlc_failed && details.base_install_bytes == 1024);
      // a game's DLC: Game2's own catalog item lists none, the DLC names Game2 as its main game; counted in the sizes
      auto with_dlc = oe::FetchGameDetails(account, "ns2", kGame2, "Game2", transport, go, nullptr);
      CHECK(with_dlc.status == oe::GameDetails::Status::kOk && !with_dlc.dlc_failed && with_dlc.dlc.size() == 1);
      if (with_dlc.dlc.size() == 1) {
        CHECK(with_dlc.dlc[0].catalog_item_id == kDlc && with_dlc.dlc[0].title == "Alpha DLC");
        CHECK(with_dlc.dlc[0].install_bytes == 1024 && with_dlc.dlc[0].build_version == "1.9.1");
      }
      CHECK(with_dlc.base_install_bytes == 1024 && with_dlc.install_bytes == 2048 && with_dlc.download_bytes == 1600);
      fake.partner_launcher = true;
      details = oe::FetchGameDetails(account, "ns1", kGame1, "Game1", transport, go, nullptr);
      CHECK(details.status == oe::GameDetails::Status::kNotInstallable && !details.why.empty());
      fake.partner_launcher = false;
      CHECK(oe::FetchGameDetails(account, "ns1", "", "Game1", transport, go, nullptr).status ==
            oe::GameDetails::Status::kFailed);
      CHECK(oe::FetchGameDetails(account, "ns1", kGame1, "Game1", transport, stop, nullptr).status ==
            oe::GameDetails::Status::kCanceled);
      const auto again = oe::DecodeInstallRecord(oe::EncodeInstallRecord(record));
      CHECK(again && again->deployment_id == "dep0123");
      for (const auto& line : lines) CHECK(line.find("EXCHANGE-SECRET") == std::string::npos);  // never logged
      CHECK(oe::PrepareSignIn(account, record, transport, "", stop, nullptr).status == oe::LaunchSignIn::Status::kCanceled);
      oe::InstallRecord empty;
      CHECK(oe::PrepareSignIn(account, empty, transport, "", go, nullptr).status == oe::LaunchSignIn::Status::kRejected);
      CHECK(oe::WindowsArgument("plain") == "plain");
      CHECK(oe::WindowsArgument("") == "\"\"");
      CHECK(oe::WindowsArgument("a b") == "\"a b\"");
      CHECK(oe::WindowsArgument("say \"hi\"") == "\"say \\\"hi\\\"\"");
      CHECK(oe::WindowsArgument("dir\\ x\\") == "\"dir\\ x\\\\\"");
    }

    // an install Epic has no build for stops with an error and leaves no install record; one that can never go on
    // removes the folder it made (a folder without a record reads as a stopped download)
    const std::string root = std::string(argv[1]) + "/epic-games/" + kGame1;
    oe::InstallHooks hooks;
    hooks.make_transport = [&fake]() -> playden::epic::Transport {
      return [&fake](const HttpRequest& request, const std::atomic<bool>& cancel) { return fake(request, cancel); };
    };
    hooks.free_bytes = [](const std::string&) { return std::uint64_t(1) << 40; };
    hooks.log = [&logs](const std::string& line) { logs.Add(line); };
    hooks.parallel = 2;
    oe::InstallJob job;
    job.catalog_item_id = kGame1;
    job.title = "Zeta Game";
    job.root = root;
    const auto outcome = oe::RunInstall(account, job, hooks, go);
    std::printf("install outcome=%s\n", oe::InstallErrorName(outcome.error));
    CHECK(outcome.error != oe::InstallOutcome::Error::kNone);
    CHECK(!outcome.record_saved);
    CHECK(!Exists(root + "/" + oe::kInstallRecordName));
    using E = oe::InstallOutcome::Error;
    const bool never = outcome.error == E::kNoBuild || outcome.error == E::kNotOwned || outcome.error == E::kPartnerLauncher;
    CHECK(Exists(root) != never);  // kept when the install could go on (a damaged file, Epic unreachable)
    CHECK(!oe::InstallErrorText(outcome.error).empty());

    {  // an update: install 1.0, then 2.0 stages only what changed, waits while the game runs, then goes in place
      const std::string exe1(3000, 'a'), exe2(3500, 'b'), same(2000, 's'), old_file(500, 'o'), new_file(700, 'n');
      const TestBuild v1 = MakeBuild("1.0", {{"Bin/Game.exe", exe1}, {"Data/same.bin", same}, {"Data/old.txt", old_file}});
      const TestBuild v2 = MakeBuild("2.0", {{"Bin/Game.exe", exe2}, {"Data/same.bin", same}, {"Data/new.txt", new_file}});
      const std::string game = std::string(argv[1]) + "/epic-update/" + kGame1;
      fake.build = &v1;
      oe::InstallJob first = job;
      first.root = game;
      const auto installed = oe::RunInstall(account, first, hooks, go);
      CHECK(installed.error == oe::InstallOutcome::Error::kNone && installed.record.build_version == "1.0");
      CHECK(ReadFile(game + "/Bin/Game.exe") == exe1 && ReadFile(game + "/Data/old.txt") == old_file);
      CHECK(oe::PendingUpdate(game) == oe::UpdateStep::kNone);

      fake.build = &v2;
      fake.chunk_requests = 0;
      const auto waiting = oe::RunUpdate(account, game, "Zeta Game", hooks, go, {}, [] { return false; });
      CHECK(waiting.waiting_for_game && waiting.staged_files == 2 && waiting.removed_files == 1);
      CHECK(fake.chunk_requests == 2);  // the new exe and new.txt; same.bin is the game's already
      CHECK(oe::PendingUpdate(game) == oe::UpdateStep::kStaging);
      CHECK(ReadFile(game + "/Bin/Game.exe") == exe1);  // nothing changed while the game runs
      CHECK(oe::ReadInstallRecord(game)->build_version == "1.0");

      fake.chunk_requests = 0;
      const auto done = oe::RunUpdate(account, game, "Zeta Game", hooks, go, {}, [] { return true; });
      CHECK(done.error == oe::InstallOutcome::Error::kNone && done.record.build_version == "2.0");
      CHECK(done.replaced == 2 && done.deleted == 1 && fake.chunk_requests == 0);  // staged already: no download
      CHECK(ReadFile(game + "/Bin/Game.exe") == exe2 && ReadFile(game + "/Data/new.txt") == new_file);
      CHECK(ReadFile(game + "/Data/same.bin") == same && !Exists(game + "/Data/old.txt"));
      CHECK(oe::PendingUpdate(game) == oe::UpdateStep::kNone && !Exists(game + "/.playden-update"));
      const auto after = oe::ReadInstallRecord(game);
      CHECK(after && after->build_version == "2.0" && after->title == "Zeta Game" &&
            after->manifest_sha1 == v2.sha1 && after->install_bytes == exe2.size() + same.size() + new_file.size());

      // a stopped update is discarded, and the game stays as it is
      const TestBuild v3 = MakeBuild("3.0", {{"Bin/Game.exe", exe1}, {"Data/same.bin", same}});
      fake.build = &v3;
      CHECK(oe::RunUpdate(account, game, "", hooks, stop).error == oe::InstallOutcome::Error::kCanceled);
      CHECK(oe::PendingUpdate(game) == oe::UpdateStep::kStaging);
      CHECK(oe::DiscardUpdate(game) && oe::PendingUpdate(game) == oe::UpdateStep::kNone);
      CHECK(ReadFile(game + "/Bin/Game.exe") == exe2 && oe::ReadInstallRecord(game)->build_version == "2.0");
      fake.build = nullptr;
      CHECK(!logs.Leaks());
    }

    const int kills_before = fake.kills;
    account.SignOut();
    CHECK(WaitFor(account, [](const oe::AccountView& v) { return v.state == oe::AccountState::kSignedOut; }));
    CHECK(fake.kills == kills_before + 1);
    CHECK(!Exists(dir + "/session.bin"));
    CHECK(!Exists(dir + "/session.key"));
    CHECK(!Exists(dir + "/library.txt"));
  }

  {  // the install record's format, and where games go
    oe::InstallRecord record;
    record.catalog_item_id = kGame1;
    record.title = "Line\nbreak";
    record.launch_exe = "Binaries/Win64/Game.exe";
    record.launch_arguments = "-a=b";
    record.install_bytes = 123456789012ull;
    record.files = 42;
    record.can_run_offline = false;
    record.installed_at = 1700000000;
    record.dlc.push_back({kDlc, "Game2Dlc", "ns2", "1.0 beta", "0123456789abcdef0123456789abcdef01234567"});
    record.excluded_dlc.push_back(kGame2);
    const auto back = oe::DecodeInstallRecord(oe::EncodeInstallRecord(record));
    CHECK(back.has_value());
    if (back) {
      CHECK(back->title == "Line break");
      CHECK(back->launch_exe == record.launch_exe);
      CHECK(back->launch_arguments == "-a=b");
      CHECK(back->install_bytes == record.install_bytes);
      CHECK(back->files == 42);
      CHECK(!back->can_run_offline);
      CHECK(back->installed_at == 1700000000);
      CHECK(back->dlc.size() == 1 && back->dlc[0].catalog_item_id == kDlc && back->dlc[0].app_name == "Game2Dlc" &&
            back->dlc[0].build_version == "1.0 beta" && back->dlc[0].namespace_id == "ns2");
      CHECK(back->excluded_dlc.size() == 1 && back->excluded_dlc[0] == kGame2);
    }
    CHECK(!oe::DecodeInstallRecord("odepic-install 1\ntitle=x\n"));  // no catalog item
    const std::string root = std::string(argv[1]) + "/record";
    mkdir(root.c_str(), 0755);
    CHECK(oe::WriteInstallRecord(root, record));
    CHECK(oe::ReadInstallRecord(root).has_value());
    CHECK(oe::EpicGamesDir("") == "/data/orbisdesk/epic-games");
    CHECK(oe::EpicGameRoot("/mnt/usb0", kGame1) == std::string("/mnt/usb0/Epic Games/") + kGame1);
  }

  {  // the saved list's format
    std::vector<oe::LibraryGame> games(2);
    games[0].catalog_item_id = kGame1;
    games[0].namespace_id = "ns1";
    games[0].app_name = "Game1";
    games[0].title = "Tab\there";
    games[0].cover_url = "https://cdn1.epicgames.com/a.jpg";
    games[0].fetched_at = 123;
    games[1] = games[0];
    games[1].catalog_item_id = kDlc;
    games[1].hidden = true;
    games[1].cover_url = "https://evil.example.com/a.jpg";
    std::vector<oe::LibraryGame> back;
    CHECK(oe::DecodeLibrary(oe::EncodeLibrary(games), &back));
    CHECK(back.size() == 2);
    if (back.size() == 2) {
      CHECK(back[0].title == "Tab here");
      CHECK(back[0].fetched_at == 123);
      CHECK(!back[0].hidden && back[1].hidden);
      CHECK(back[0].cover_url == "https://cdn1.epicgames.com/a.jpg");
      CHECK(back[1].cover_url.empty());  // not an Epic image host
    }
    CHECK(!oe::DecodeLibrary("something else\n", &back));
  }

  CHECK(!logs.Leaks());
  {
    std::lock_guard<std::mutex> lock(logs.mutex);
    for (const auto& line : logs.lines) std::printf("%s\n", line.c_str());
  }
  if (failures) {
    std::fprintf(stderr, "%d failure(s)\n", failures);
    return 1;
  }
  std::printf("epic account host test: ok\n");
  return 0;
}
