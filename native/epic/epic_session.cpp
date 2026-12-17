// SPDX-License-Identifier: GPL-3.0-or-later
// The saved Epic sign-in (epic_session.h). session.bin: "ODES" 1, then steam_session.cpp's sealing over these
// fields: account ID, display name and refresh token, each a u32 length and its bytes, then refresh_expires_at
// (i64). All little-endian.
#include "epic_session.h"

#include <cstdint>
#include <vector>

#include <mbedtls/platform_util.h>

#include "platform/secret.h"

namespace orbisdesk::epic {
namespace {

using Bytes = std::vector<std::uint8_t>;
constexpr std::uint8_t kMagic[5] = {'O', 'D', 'E', 'S', 1};
constexpr std::size_t kMaxString = 8 * 1024;

struct WipeBytes {
  Bytes& bytes;
  ~WipeBytes() {
    if (!bytes.empty()) mbedtls_platform_zeroize(bytes.data(), bytes.size());
  }
};

void Put(Bytes& out, std::uint64_t value, int bytes) {
  for (int i = 0; i < bytes; ++i) out.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
}

void PutString(Bytes& out, const std::string& value) {
  Put(out, value.size(), 4);
  out.insert(out.end(), value.begin(), value.end());
}

class Reader {
 public:
  explicit Reader(const Bytes& bytes) : bytes_(bytes) {}
  bool Get(std::uint64_t* value, int bytes) {
    if (bytes_.size() - at_ < static_cast<std::size_t>(bytes)) return false;
    *value = 0;
    for (int i = 0; i < bytes; ++i) *value |= static_cast<std::uint64_t>(bytes_[at_++]) << (8 * i);
    return true;
  }
  bool GetString(std::string* value) {
    std::uint64_t size = 0;
    if (!Get(&size, 4) || size > kMaxString || size > bytes_.size() - at_) return false;
    value->assign(reinterpret_cast<const char*>(bytes_.data() + at_), size);
    at_ += size;
    return true;
  }
  bool done() const { return at_ == bytes_.size(); }

 private:
  const Bytes& bytes_;
  std::size_t at_ = 0;
};

bool ValidAccountId(const std::string& id) {
  if (id.size() != 32) return false;
  for (const char c : id)
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  return true;
}

}  // namespace

void SavedSession::Wipe() {
  playden::platform::ZeroizeSecret(account_id);
  playden::platform::ZeroizeSecret(display_name);
  playden::platform::ZeroizeSecret(refresh_token);
  refresh_expires_at = 0;
}

SessionFileError LoadSession(const std::string& dir, SavedSession* session) {
  Bytes plain;
  WipeBytes wipe{plain};
  if (const auto got = SealedLoad(dir, "session", kMagic, &plain); got != SessionFileError::kNone) return got;
  Reader reader(plain);
  SavedSession loaded;
  std::uint64_t expires = 0;
  if (!reader.GetString(&loaded.account_id) || !reader.GetString(&loaded.display_name) ||
      !reader.GetString(&loaded.refresh_token) || !reader.Get(&expires, 8) || !reader.done() ||
      !ValidAccountId(loaded.account_id) || loaded.refresh_token.empty())
    return SessionFileError::kFormat;
  loaded.refresh_expires_at = static_cast<std::int64_t>(expires);
  *session = loaded;
  return SessionFileError::kNone;
}

SessionFileError SaveSession(const std::string& dir, const SavedSession& session) {
  Bytes plain;
  WipeBytes wipe{plain};
  PutString(plain, session.account_id);
  PutString(plain, session.display_name);
  PutString(plain, session.refresh_token);
  Put(plain, static_cast<std::uint64_t>(session.refresh_expires_at), 8);
  return SealedSave(dir, "session", kMagic, plain);
}

void ClearSession(const std::string& dir) { SealedClear(dir, "session"); }

}  // namespace orbisdesk::epic
