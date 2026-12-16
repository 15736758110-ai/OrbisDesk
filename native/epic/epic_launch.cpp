// SPDX-License-Identifier: GPL-3.0-or-later
#include "epic_launch.h"

#include "epic/api.h"
#include "epic/auth.h"
#include "epic/client_config.h"
#include "platform/secret.h"

namespace orbisdesk::epic {
namespace {
namespace pe = playden::epic;
using playden::platform::ZeroizeSecret;
}  // namespace

std::string WindowsArgument(const std::string& value) {
  if (!value.empty() && value.find_first_of(" \t\"") == std::string::npos) return value;
  std::string out = "\"";
  std::size_t backslashes = 0;
  for (const char c : value) {
    if (c == '\\') {
      ++backslashes;
      continue;
    }
    // backslashes before a quote are doubled, and the quote escaped; before anything else they stay as they are
    out.append(c == '"' ? backslashes * 2 + 1 : backslashes, '\\');
    backslashes = 0;
    out += c;
  }
  out.append(backslashes * 2, '\\');  // before the closing quote
  return out + "\"";
}

std::string SignInArguments(const InstallRecord& record, const SignInFacts& facts) {
  std::string out = std::string("-AUTH_LOGIN=unused ") + kExchangeCodeArgument + facts.exchange_code +
                    " -AUTH_TYPE=exchangecode -epicapp=" + WindowsArgument(record.app_name) +
                    " -epicenv=Prod -EpicPortal -epicusername=" + WindowsArgument(facts.display_name) +
                    " -epicuserid=" + facts.account_id + " -epiclocale=" +
                    WindowsArgument(facts.locale.empty() ? "en" : facts.locale) +
                    " -epicsandboxid=" + WindowsArgument(record.namespace_id);
  if (!record.deployment_id.empty()) out += " -epicdeploymentid=" + WindowsArgument(record.deployment_id);
  if (!facts.ovt_path.empty()) out += " -epicovt=" + WindowsArgument(facts.ovt_path);
  return out;
}

LaunchSignIn::~LaunchSignIn() {
  ZeroizeSecret(arguments);
  ZeroizeSecret(ownership_token);
}


const char* LaunchSignInName(LaunchSignIn::Status status) {
  switch (status) {
    case LaunchSignIn::Status::kOk: return "ok";
    case LaunchSignIn::Status::kSignedOut: return "signed_out";
    case LaunchSignIn::Status::kNetwork: return "network";
    case LaunchSignIn::Status::kRejected: return "rejected";
    case LaunchSignIn::Status::kCanceled: return "canceled";
  }
  return "?";
}

LaunchSignIn PrepareSignIn(Account& account, InstallRecord& record, const playden::epic::Transport& transport,
                           const std::string& ovt_windows_path, const std::atomic<bool>& cancel, const std::function<void(const std::string&)>& log) {
  LaunchSignIn out;
  const auto say = [&](const std::string& line) {
    if (log) log(line);
  };
  if (record.app_name.empty() || record.namespace_id.empty()) {
    say("PWEPIC play sign_in=missing_record");
    out.status = LaunchSignIn::Status::kRejected;
    return out;
  }
  const pe::ClientConfig config = pe::ClientConfig::Default();
  pe::Transport http = transport;
  // a token Epic refuses is refreshed once, as the installer does
  for (int attempt = 0; attempt < 2; ++attempt) {
    WorkToken work = account.Token(cancel);
    switch (work.status) {
      case WorkToken::Status::kOk: break;
      case WorkToken::Status::kSignedOut: out.status = LaunchSignIn::Status::kSignedOut; return out;
      case WorkToken::Status::kCanceled: out.status = LaunchSignIn::Status::kCanceled; return out;
      case WorkToken::Status::kNetwork: out.status = LaunchSignIn::Status::kNetwork; return out;
    }
    pe::ExchangeCodeResult code = pe::RequestExchangeCode(http, config, work.token, cancel);
    say("PWEPIC play sign_in exchange=" + std::to_string(static_cast<int>(code.kind)) +
        " status=" + std::to_string(code.status) + " attempt=" + std::to_string(attempt));
    if (cancel) {
      out.status = LaunchSignIn::Status::kCanceled;
      return out;
    }
    if (code.kind == pe::ExchangeCodeResult::Kind::kOk && !code.code.empty()) {
      if (record.deployment_id.empty() && !record.catalog_item_id.empty()) {
        const pe::ManifestLocationResult where = pe::FetchManifestLocation(
            http, config, record.namespace_id, record.catalog_item_id, record.app_name, work.token, cancel);
        if (where.status == pe::ApiStatus::kOk && !where.location.deployment_id.empty()) {
          record.deployment_id = where.location.deployment_id;
          out.learned_deployment = true;
        }
        say("PWEPIC play deployment status=" + std::to_string(static_cast<int>(where.status)) +
            " http=" + std::to_string(where.http_status) + " found=" + (out.learned_deployment ? "1" : "0"));
      }
      SignInFacts facts;
      if (record.ownership_token) {
        long status = 0;
        bool got = false;
        if (!ovt_windows_path.empty()) {
          // as Legendary and Playden's epic-launch ask for it: the ecommerce service, by namespace and catalog item
          pe::DownloadBytesResult token = pe::FetchOwnershipToken(http, config, work.account_id, record.namespace_id,
                                                                  record.catalog_item_id, work.token, cancel);
          status = token.http_status;
          got = token.status == pe::ApiStatus::kOk && !token.bytes.empty();
          if (got) out.ownership_token.assign(token.bytes.begin(), token.bytes.end());
          ZeroizeSecret(token.bytes);
        }
        say("PWEPIC play ownership_token status=" + std::to_string(status) + " ok=" + (got ? "1" : "0") +
            " bytes=" + std::to_string(out.ownership_token.size()));
        if (!got) {
          ZeroizeSecret(code.code);
          out.ownership_failed = true;
          out.status = status == 0 ? LaunchSignIn::Status::kNetwork : LaunchSignIn::Status::kRejected;
          return out;
        }
        facts.ovt_path = ovt_windows_path;
      }
      facts.exchange_code = code.code;
      facts.account_id = work.account_id;
      facts.display_name = account.View().display_name;
      out.arguments = SignInArguments(record, facts);
      ZeroizeSecret(facts.exchange_code);
      out.status = LaunchSignIn::Status::kOk;
      return out;
    }
    if (code.kind == pe::ExchangeCodeResult::Kind::kRejected && attempt == 0) {
      account.InvalidateToken(work.generation);
      continue;
    }
    out.status = code.kind == pe::ExchangeCodeResult::Kind::kNetwork ? LaunchSignIn::Status::kNetwork
                                                                      : LaunchSignIn::Status::kRejected;
    return out;
  }
  out.status = LaunchSignIn::Status::kRejected;
  return out;
}

}  // namespace orbisdesk::epic
