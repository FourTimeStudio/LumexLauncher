// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Accounts: offline (with optional Ely.by skins) and Microsoft (device-code OAuth -> Xbox -> XSTS -> Minecraft).
#pragma once
#include "util.hpp"

namespace ftl {

struct Account {
  std::string id;            // internal id
  std::string type;          // "offline" | "microsoft" | "elyby"
  std::string name;          // in-game name
  std::string uuid;          // dashless
  std::string accessToken;   // microsoft: minecraft services token; elyby: Ely.by access token
  std::string refreshToken;  // microsoft: Microsoft OAuth refresh token; elyby: the client token
  int64_t expiresAt = 0;     // unix seconds, minecraft token expiry
  std::string skinUrl;       // last known skin url (microsoft)
  std::string skinModel;     // "classic" | "slim"
  bool elyBySkin = true;     // offline: look up skin on Ely.by

  bool is_ms() const { return type == "microsoft"; }
  bool is_ely() const { return type == "elyby"; }      // real Ely.by login (skins work in game through authlib-injector)
  bool has_token() const { return is_ms() || is_ely(); }
  const char* type_label() const { return is_ms() ? "Microsoft" : is_ely() ? "Ely.by" : "Offline"; }
  json to_json() const;
  static Account from_json(const json& j);
  std::string launch_token() const { return has_token() ? accessToken : "0"; }
  std::string user_type() const { return is_ms() ? "msa" : is_ely() ? "mojang" : "legacy"; }
};

class AccountStore {
 public:
  void load();
  void save() const;
  std::vector<Account>& all() { return list_; }
  Account* find(const std::string& id);
  std::string add_offline(const std::string& name, bool elyBy);
  void add_or_replace(const Account& a);  // microsoft: replace by uuid
  void remove(const std::string& id);
  static bool valid_offline_name(const std::string& n);
 private:
  std::vector<Account> list_;
};
AccountStore& accounts();

// ---- Microsoft ----
struct DeviceCode {
  std::string deviceCode, userCode, verificationUri;
  int expiresIn = 900, interval = 5;
};
// Step 1: ask Microsoft for a code the user types at verificationUri. Throws on failure.
DeviceCode ms_request_device_code(const std::string& clientId);
// Step 2: poll until the user finishes (or cancel/expiry). Fills `out`. Throws with readable message on failure.
void ms_complete_login(const std::string& clientId, const DeviceCode& dc, Account& out, std::atomic<bool>& cancel);
// Refreshes the Minecraft token if it expires within 5 minutes. Returns false + err when the user must log in again.
bool ms_refresh_if_needed(Account& a, const std::string& clientId, std::string* err);


// ---- Ely.by (Yggdrasil-compatible; the game side is authlib-injector, see launch.hpp) ----
constexpr const char* kElyAuthServer = "https://authserver.ely.by";
constexpr const char* kElyInjectorUrl = "https://authserver.ely.by/api/authlib-injector";
// Pure (tested): readable text from an error answer ({"error","errorMessage"}) or a bare HTTP status.
std::string ely_error_text(const json& body, long status);
// Pure (tested): fills `out` from an authenticate/refresh answer. The client token is stored in refreshToken.
bool ely_parse_auth(const json& answer, const std::string& clientToken, Account& out, std::string* err);
// Signs in with an Ely.by e-mail/username and password. `totp` is the two-factor code (empty if the account has none;
// when it is needed the thrown message contains "two factor"). The password is never stored. Throws on failure.
void ely_login(const std::string& user, const std::string& password, const std::string& totp, Account& out);
// Checks the token and refreshes it when it was rejected. A network error is not fatal (returns true).
bool ely_refresh_if_needed(Account& a, std::string* err);
// Any account type: refreshes what needs refreshing before the game starts.
bool account_refresh_if_needed(Account& a, const std::string& msClientId, std::string* err);

}  // namespace ftl
