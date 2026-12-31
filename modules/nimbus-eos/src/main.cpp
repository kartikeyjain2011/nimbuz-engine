// =============================================================================
// nimbus-eos-verify — native in-VM Epic Online Services ownership verifier
// =============================================================================
// Runs ON the gaming VM as part of the pre-launch flow. It authenticates the
// player to Epic with their refresh token and uses the native EOS Ecom
// interface to verify they own the requested game, then prints a single JSON
// line and exits with a status code the launcher / VM agent can branch on.
//
// 1:1 mapping to the EOS SDK (EOS-SDK v1.19.1.2, headers in .eos-sdk-ref):
//   EOS_Initialize                  (EOS_INITIALIZE_API_LATEST = 5)
//   EOS_Platform_Create             (EOS_PLATFORM_OPTIONS_API_LATEST = 15)
//   EOS_Auth_Login (RefreshToken)   (EOS_AUTH_LOGIN_API_LATEST = 3)
//   EOS_Ecom_QueryOwnership         (EOS_ECOM_QUERYOWNERSHIP_API_LATEST = 2)
//   EOS_Ecom_QueryOwnershipToken    (EOS_ECOM_QUERYOWNERSHIPTOKEN_API_LATEST = 2)
//
// Inputs (secrets via env, never argv):
//   env EOS_PRODUCT_ID, EOS_SANDBOX_ID, EOS_DEPLOYMENT_ID,
//       EOS_CLIENT_ID, EOS_CLIENT_SECRET   — EOS client credentials (from vault)
//   env EOS_REFRESH_TOKEN                  — the player's Epic refresh token
//   arg --catalog-item-id <id>             — required; the EGS catalogItemId
//   arg --namespace <catalogNamespace>     — optional; defaults to EOS_SANDBOX_ID
//   arg --timeout-ms <n>                   — optional; default 30000
//
// Output (stdout, single line JSON), e.g.:
//   {"ok":true,"owned":true,"accountId":"...","catalogItemId":"...","ownershipToken":"egoc1~..."}
//
// Exit codes: 0 = owned, 2 = not owned, 3 = auth failed, 1 = error/usage.
// The ownershipToken lets the api-gateway re-verify the verdict via RS512+JWK
// (epic-games.service.verifyGameOwnershipToken), so the VM is not trusted blindly.

#include <eos_sdk.h>
#include <eos_init.h>
#include <eos_auth.h>
#include <eos_ecom.h>
#include <eos_logging.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

namespace {

enum class Stage { Pending, Done, Failed };

struct VerifyState {
  std::atomic<Stage> authStage{Stage::Pending};
  std::atomic<Stage> ownershipStage{Stage::Pending};
  std::atomic<Stage> tokenStage{Stage::Pending};
  EOS_EpicAccountId localUserId = nullptr;
  bool owned = false;
  std::string ownershipToken;
  std::string lastError;
  std::string catalogItemId;
  std::string catalogNamespace;  // empty = the platform's SandboxId

  const char* namespaceOrNull() const {
    return catalogNamespace.empty() ? nullptr : catalogNamespace.c_str();
  }
};

VerifyState g_state;
EOS_HEcom g_ecom = nullptr;

const char* env(const char* key) {
  const char* v = std::getenv(key);
  return (v && *v) ? v : nullptr;
}

std::string jsonEscape(const std::string& in) {
  std::string out;
  out.reserve(in.size() + 8);
  for (char c : in) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default: out += c; break;
    }
  }
  return out;
}

std::string accountIdToString(EOS_EpicAccountId id) {
  if (!id) return "";
  char buf[EOS_EPICACCOUNTID_MAX_LENGTH + 1] = {0};
  int32_t len = sizeof(buf);
  if (EOS_EpicAccountId_ToString(id, buf, &len) == EOS_EResult::EOS_Success) {
    return std::string(buf);
  }
  return "";
}

void EOS_CALL OnLogEvent(const EOS_LogMessage* msg) {
  if (msg && msg->Message) {
    std::fprintf(stderr, "[eos] %s: %s\n", msg->Category ? msg->Category : "?", msg->Message);
  }
}

// ── EOS_Ecom_QueryOwnershipToken completion ─────────────────────────────────
void EOS_CALL OnQueryOwnershipToken(const EOS_Ecom_QueryOwnershipTokenCallbackInfo* Data) {
  if (Data->ResultCode == EOS_EResult::EOS_Success) {
    if (Data->OwnershipToken) g_state.ownershipToken = Data->OwnershipToken;
    g_state.tokenStage = Stage::Done;
  } else {
    // Non-fatal: a missing token doesn't change the boolean ownership result.
    g_state.lastError = std::string("ownership-token: ") + EOS_EResult_ToString(Data->ResultCode);
    g_state.tokenStage = Stage::Failed;
  }
}

// ── EOS_Ecom_QueryOwnership completion ──────────────────────────────────────
void EOS_CALL OnQueryOwnership(const EOS_Ecom_QueryOwnershipCallbackInfo* Data) {
  if (Data->ResultCode != EOS_EResult::EOS_Success) {
    g_state.lastError = std::string("ownership: ") + EOS_EResult_ToString(Data->ResultCode);
    g_state.ownershipStage = Stage::Failed;
    return;
  }
  for (uint32_t i = 0; i < Data->ItemOwnershipCount; ++i) {
    const EOS_Ecom_ItemOwnership& item = Data->ItemOwnership[i];
    if (item.Id && g_state.catalogItemId == item.Id &&
        item.OwnershipStatus == EOS_EOwnershipStatus::EOS_OS_Owned) {
      g_state.owned = true;
    }
  }
  g_state.ownershipStage = Stage::Done;

  // Also request the signed ownership token (best-effort, for backend re-verify).
  const char* ids[1] = {g_state.catalogItemId.c_str()};
  EOS_Ecom_QueryOwnershipTokenOptions tokOpts = {};
  tokOpts.ApiVersion = EOS_ECOM_QUERYOWNERSHIPTOKEN_API_LATEST;
  tokOpts.LocalUserId = g_state.localUserId;
  tokOpts.CatalogItemIds = const_cast<EOS_Ecom_CatalogItemId*>(ids);
  tokOpts.CatalogItemIdCount = 1;
  tokOpts.CatalogNamespace = g_state.namespaceOrNull();
  EOS_Ecom_QueryOwnershipToken(g_ecom, &tokOpts, nullptr, OnQueryOwnershipToken);
}

// ── EOS_Auth_Login completion ───────────────────────────────────────────────
void EOS_CALL OnAuthLogin(const EOS_Auth_LoginCallbackInfo* Data) {
  if (Data->ResultCode == EOS_EResult::EOS_Success) {
    g_state.localUserId = Data->LocalUserId;
    g_state.authStage = Stage::Done;
  } else {
    g_state.lastError = std::string("auth: ") + EOS_EResult_ToString(Data->ResultCode);
    g_state.authStage = Stage::Failed;
  }
}

int emit(bool ok, const char* errOrNull) {
  // Print a single JSON line describing the verdict.
  std::string out = "{";
  out += "\"ok\":" + std::string(ok ? "true" : "false");
  out += ",\"owned\":" + std::string(g_state.owned ? "true" : "false");
  out += ",\"catalogItemId\":\"" + jsonEscape(g_state.catalogItemId) + "\"";
  out += ",\"accountId\":\"" + jsonEscape(accountIdToString(g_state.localUserId)) + "\"";
  if (!g_state.ownershipToken.empty())
    out += ",\"ownershipToken\":\"" + jsonEscape(g_state.ownershipToken) + "\"";
  if (errOrNull && *errOrNull)
    out += ",\"error\":\"" + jsonEscape(errOrNull) + "\"";
  out += "}";
  std::printf("%s\n", out.c_str());
  std::fflush(stdout);
  if (!ok) return 1;
  return g_state.owned ? 0 : 2;
}

bool waitFor(const std::atomic<Stage>& stage, EOS_HPlatform platform, int timeoutMs) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
  while (stage.load() == Stage::Pending) {
    EOS_Platform_Tick(platform);
    if (std::chrono::steady_clock::now() > deadline) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  // ── Parse args ──
  std::string catalogItemId;
  std::string nsOverride;
  int timeoutMs = 30000;
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    auto next = [&]() -> const char* { return (i + 1 < argc) ? argv[++i] : nullptr; };
    if (a == "--catalog-item-id") { const char* v = next(); if (v) catalogItemId = v; }
    else if (a == "--namespace") { const char* v = next(); if (v) nsOverride = v; }
    else if (a == "--timeout-ms") { const char* v = next(); if (v) timeoutMs = std::atoi(v); }
  }

  const char* productId = env("EOS_PRODUCT_ID");
  // SandboxId and DeploymentId identify our own product and must match each
  // other; another catalog is addressed with CatalogNamespace (eos_ecom_types.h).
  const char* sandboxId = env("EOS_SANDBOX_ID");
  g_state.catalogNamespace = nsOverride;
  const char* deploymentId = env("EOS_DEPLOYMENT_ID");
  const char* clientId = env("EOS_CLIENT_ID");
  const char* clientSecret = env("EOS_CLIENT_SECRET");
  const char* refreshToken = env("EOS_REFRESH_TOKEN");

  if (catalogItemId.empty() || !productId || !sandboxId || !deploymentId || !clientId || !clientSecret) {
    std::fprintf(stderr,
      "usage: nimbus-eos-verify --catalog-item-id <id> [--namespace <sandbox>] [--timeout-ms <n>]\n"
      "  env required: EOS_PRODUCT_ID EOS_SANDBOX_ID EOS_DEPLOYMENT_ID EOS_CLIENT_ID EOS_CLIENT_SECRET EOS_REFRESH_TOKEN\n");
    g_state.lastError = "missing required arguments or environment";
    return emit(false, g_state.lastError.c_str());
  }
  if (!refreshToken) {
    g_state.lastError = "EOS_REFRESH_TOKEN not set (player not linked / token missing)";
    g_state.catalogItemId = catalogItemId;
    return emit(false, g_state.lastError.c_str());
  }
  g_state.catalogItemId = catalogItemId;

  // ── EOS_Initialize ──
  EOS_InitializeOptions initOpts = {};
  initOpts.ApiVersion = EOS_INITIALIZE_API_LATEST;
  initOpts.ProductName = "NimbusPlay";
  initOpts.ProductVersion = "1.0";
  if (EOS_Initialize(&initOpts) != EOS_EResult::EOS_Success) {
    g_state.lastError = "EOS_Initialize failed";
    return emit(false, g_state.lastError.c_str());
  }
  EOS_Logging_SetCallback(&OnLogEvent);
  EOS_Logging_SetLogLevel(EOS_ELogCategory::EOS_LC_ALL_CATEGORIES, EOS_ELogLevel::EOS_LOG_Warning);

  // ── EOS_Platform_Create ──
  EOS_Platform_Options platformOpts = {};
  platformOpts.ApiVersion = EOS_PLATFORM_OPTIONS_API_LATEST;
  platformOpts.ProductId = productId;
  platformOpts.SandboxId = sandboxId;
  platformOpts.DeploymentId = deploymentId;
  platformOpts.ClientCredentials.ClientId = clientId;
  platformOpts.ClientCredentials.ClientSecret = clientSecret;
  platformOpts.bIsServer = EOS_FALSE;
  platformOpts.Flags = EOS_PF_DISABLE_OVERLAY;  // headless console tool

  EOS_HPlatform platform = EOS_Platform_Create(&platformOpts);
  if (!platform) {
    g_state.lastError = "EOS_Platform_Create failed";
    EOS_Shutdown();
    return emit(false, g_state.lastError.c_str());
  }

  EOS_HAuth auth = EOS_Platform_GetAuthInterface(platform);
  g_ecom = EOS_Platform_GetEcomInterface(platform);

  // ── EOS_Auth_Login with the player's refresh token (headless, no UI) ──
  EOS_Auth_Credentials creds = {};
  creds.ApiVersion = EOS_AUTH_CREDENTIALS_API_LATEST;
  creds.Id = nullptr;
  creds.Token = refreshToken;
  creds.Type = EOS_ELoginCredentialType::EOS_LCT_RefreshToken;

  EOS_Auth_LoginOptions loginOpts = {};
  loginOpts.ApiVersion = EOS_AUTH_LOGIN_API_LATEST;
  loginOpts.Credentials = &creds;
  loginOpts.ScopeFlags = EOS_EAuthScopeFlags::EOS_AS_BasicProfile;
  loginOpts.LoginFlags = EOS_LF_NO_USER_INTERFACE;

  EOS_Auth_Login(auth, &loginOpts, nullptr, OnAuthLogin);

  int exitCode;
  if (!waitFor(g_state.authStage, platform, timeoutMs) || g_state.authStage.load() != Stage::Done) {
    if (g_state.lastError.empty()) g_state.lastError = "auth timed out";
    exitCode = 3; // auth failed
    std::string err = g_state.lastError;
    EOS_Platform_Release(platform);
    EOS_Shutdown();
    emit(false, err.c_str());
    return exitCode;
  }

  // ── EOS_Ecom_QueryOwnership ──
  const char* ids[1] = {g_state.catalogItemId.c_str()};
  EOS_Ecom_QueryOwnershipOptions ownOpts = {};
  ownOpts.ApiVersion = EOS_ECOM_QUERYOWNERSHIP_API_LATEST;
  ownOpts.LocalUserId = g_state.localUserId;
  ownOpts.CatalogItemIds = const_cast<EOS_Ecom_CatalogItemId*>(ids);
  ownOpts.CatalogItemIdCount = 1;
  ownOpts.CatalogNamespace = g_state.namespaceOrNull();
  EOS_Ecom_QueryOwnership(g_ecom, &ownOpts, nullptr, OnQueryOwnership);

  if (!waitFor(g_state.ownershipStage, platform, timeoutMs) || g_state.ownershipStage.load() != Stage::Done) {
    if (g_state.lastError.empty()) g_state.lastError = "ownership query timed out";
    std::string err = g_state.lastError;
    EOS_Platform_Release(platform);
    EOS_Shutdown();
    return emit(false, err.c_str());
  }

  // Best-effort: let the ownership-token request (started in OnQueryOwnership)
  // finish so we can return the signed token for backend re-verification.
  waitFor(g_state.tokenStage, platform, 10000);

  exitCode = emit(true, nullptr);

  EOS_Platform_Release(platform);
  EOS_Shutdown();
  return exitCode;
}
