// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Accounts: offline (with optional Ely.by skins) and Microsoft (device-code OAuth -> Xbox -> XSTS -> Minecraft).
#pragma once
#include "util.hpp"

namespace ftl {

struct Account {
  std::string id;            // internal id
  std::string type;          // "offline" | "microsoft"
  std::string name;          // in-game name
  std::string uuid;          // dashless
  std::string accessToken;   // microsoft only (minecraft services token)
  std::string refreshToken;  // microsoft only (Microsoft OAuth)
  int64_t expiresAt = 0;     // unix seconds, minecraft token expiry
  std::string skinUrl;       // last known skin url (microsoft)
  std::string skinModel;     // "classic" | "slim"
  bool elyBySkin = true;     // offline: look up skin on Ely.by

  bool is_ms() const { return type == "microsoft"; }
  json to_json() const;
  static Account from_json(const json& j);
  std::string launch_token() const { return is_ms() ? accessToken : "0"; }
  std::string user_type() const { return is_ms() ? "msa" : "legacy"; }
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

}  // namespace ftl
