// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "auth.hpp"
#include "secrets.hpp"

#include <algorithm>
#include <chrono>

#include "http.hpp"

namespace ftl {

static int64_t now_s() {
  return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

json Account::to_json() const {
  json j;
  j["id"] = id; j["type"] = type; j["name"] = name; j["uuid"] = uuid;
  j["accessToken"] = secret_protect(accessToken); j["refreshToken"] = secret_protect(refreshToken); j["expiresAt"] = expiresAt;
  j["skinUrl"] = skinUrl; j["skinModel"] = skinModel;
  return j;
}
Account Account::from_json(const json& j) {
  Account a;
  a.id = j.value("id", random_hex(8));
  a.type = j.value("type", "offline");
  a.name = j.value("name", "Player");
  a.uuid = j.value("uuid", "");
  // Tokens are stored encrypted; a value that cannot be decrypted (other PC / user) just means "sign in again".
  if (!secret_unprotect(j.value("accessToken", ""), a.accessToken)) a.accessToken.clear();
  if (!secret_unprotect(j.value("refreshToken", ""), a.refreshToken)) a.refreshToken.clear();
  a.expiresAt = j.value("expiresAt", (int64_t)0);
  a.skinUrl = j.value("skinUrl", "");
  a.skinModel = j.value("skinModel", "classic");
  return a;
}

void AccountStore::load() {
  list_.clear();
  json j = load_json(paths().accounts(), json::object());
  bool migrate = false;
  for (auto& a : j.value("accounts", json::array())) {
    list_.push_back(Account::from_json(a));
    for (const char* k : {"accessToken", "refreshToken"})
      if (a.contains(k) && a[k].is_string() && !a[k].get<std::string>().empty() && !secret_is_protected(a[k].get<std::string>())) migrate = true;
  }
  if (migrate) save();   // an older version wrote plain tokens: encrypt them now
}
void AccountStore::save() const {
  json j;
  j["accounts"] = json::array();
  for (auto& a : list_) j["accounts"].push_back(a.to_json());
  save_json(paths().accounts(), j);
#ifndef _WIN32
  // tokens live in this file: keep it private to the user
  std::error_code ec;
  fs::permissions(paths().accounts(), fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);
#endif
}
Account* AccountStore::find(const std::string& id) {
  for (auto& a : list_) if (a.id == id) return &a;
  return nullptr;
}
bool AccountStore::valid_offline_name(const std::string& n) {
  if (n.size() < 3 || n.size() > 16) return false;
  return std::all_of(n.begin(), n.end(), [](unsigned char c) { return isalnum(c) || c == '_'; });
}
std::string AccountStore::add_offline(const std::string& name) {
  if (!valid_offline_name(name)) return "";
  Account a;
  a.id = random_hex(8);
  a.type = "offline";
  a.name = name;
  a.uuid = offline_uuid(name);
  list_.push_back(a);
  save();
  return a.id;
}
void AccountStore::add_or_replace(const Account& a) {
  for (auto& x : list_) {
    if (x.type == a.type && x.uuid == a.uuid) { std::string keep = x.id; x = a; x.id = keep; save(); return; }
  }
  list_.push_back(a);
  save();
}
void AccountStore::remove(const std::string& id) {
  list_.erase(std::remove_if(list_.begin(), list_.end(), [&](const Account& a) { return a.id == id; }), list_.end());
  save();
}
AccountStore& accounts() {
  static AccountStore s;
  return s;
}

// ---------------- Microsoft ----------------
static const char* kScope = "XboxLive.signin offline_access";
static const char* kTenant = "https://login.microsoftonline.com/consumers/oauth2/v2.0/";

DeviceCode ms_request_device_code(const std::string& clientId) {
  if (clientId.empty()) throw std::runtime_error("Microsoft sign-in is not configured in this build.");
  HttpResp r = http_post_form(std::string(kTenant) + "devicecode", {{"client_id", clientId}, {"scope", kScope}});
  json j = json::parse(r.body, nullptr, false);
  if (!r.error.empty()) throw std::runtime_error("network error: " + r.error);
  if (j.is_discarded() || !j.contains("device_code"))
    throw std::runtime_error("Microsoft refused the request: " + (j.is_discarded() ? "HTTP " + std::to_string(r.status) : j.value("error_description", j.value("error", "unknown"))));
  DeviceCode d;
  d.deviceCode = j["device_code"];
  d.userCode = j.value("user_code", "");
  d.verificationUri = j.value("verification_uri", "https://microsoft.com/link");
  d.expiresIn = j.value("expires_in", 900);
  d.interval = std::max(1, j.value("interval", 5));
  return d;
}

namespace {
struct MsTokens { std::string access, refresh; };

// Xbox Live -> XSTS -> Minecraft services -> profile
void minecraft_login(const std::string& msAccess, Account& out) {
  json r1 = {{"Properties", {{"AuthMethod", "RPS"}, {"SiteName", "user.auth.xboxlive.com"}, {"RpsTicket", "d=" + msAccess}}},
             {"RelyingParty", "http://auth.xboxlive.com"}, {"TokenType", "JWT"}};
  HttpResp a = http_post_json("https://user.auth.xboxlive.com/user/authenticate", r1);
  json aj = json::parse(a.body, nullptr, false);
  if (!a.ok() || aj.is_discarded() || !aj.contains("Token")) throw std::runtime_error("Xbox Live sign-in failed (HTTP " + std::to_string(a.status) + ")");
  std::string xblToken = aj["Token"];

  json r2 = {{"Properties", {{"SandboxId", "RETAIL"}, {"UserTokens", json::array({xblToken})}}},
             {"RelyingParty", "rp://api.minecraftservices.com/"}, {"TokenType", "JWT"}};
  HttpResp x = http_post_json("https://xsts.auth.xboxlive.com/xsts/authorize", r2);
  json xj = json::parse(x.body, nullptr, false);
  if (!x.ok() || xj.is_discarded() || !xj.contains("Token")) {
    std::string why = "Xbox authorization failed";
    if (!xj.is_discarded() && xj.contains("XErr")) {
      long long code = xj["XErr"].get<long long>();
      if (code == 2148916233LL) why = "This Microsoft account has no Xbox profile. Sign in once at xbox.com to create one.";
      else if (code == 2148916235LL) why = "Xbox Live is not available in your country/region.";
      else if (code == 2148916236LL || code == 2148916237LL) why = "Adult verification is required on this Xbox account.";
      else if (code == 2148916238LL) why = "This is a child account; it must be added to a Microsoft Family by an adult.";
      else why += " (XErr " + std::to_string(code) + ")";
    }
    throw std::runtime_error(why);
  }
  std::string xsts = xj["Token"];
  std::string uhs = xj["DisplayClaims"]["xui"][0].value("uhs", "");

  json r3 = {{"identityToken", "XBL3.0 x=" + uhs + ";" + xsts}};
  HttpResp m = http_post_json("https://api.minecraftservices.com/authentication/login_with_xbox", r3);
  json mj = json::parse(m.body, nullptr, false);
  if (!m.ok() || mj.is_discarded() || !mj.contains("access_token"))
    throw std::runtime_error("Minecraft services login failed (HTTP " + std::to_string(m.status) + "). The Azure app may not be approved for Minecraft yet.");
  out.accessToken = mj["access_token"];
  out.expiresAt = now_s() + mj.value("expires_in", 86400);

  HttpResp p = http_get("https://api.minecraftservices.com/minecraft/profile", {"Authorization: Bearer " + out.accessToken});
  if (p.status == 404) throw std::runtime_error("This Microsoft account does not own Minecraft Java Edition.");
  json pj = json::parse(p.body, nullptr, false);
  if (!p.ok() || pj.is_discarded() || !pj.contains("id")) throw std::runtime_error("could not read Minecraft profile (HTTP " + std::to_string(p.status) + ")");
  out.uuid = pj["id"];
  out.name = pj.value("name", "Player");
  out.skinUrl.clear();
  out.skinModel = "classic";
  for (auto& s : pj.value("skins", json::array())) {
    if (s.value("state", "") == "ACTIVE") {
      out.skinUrl = s.value("url", "");
      out.skinModel = lower(s.value("variant", "CLASSIC")) == "slim" ? "slim" : "classic";
    }
  }
}
}  // namespace

void ms_complete_login(const std::string& clientId, const DeviceCode& dc, Account& out, std::atomic<bool>& cancel) {
  int64_t deadline = now_s() + dc.expiresIn;
  int interval = dc.interval;
  MsTokens t;
  while (now_s() < deadline) {
    for (int i = 0; i < interval * 10; i++) {  // sleep in 100ms steps so cancel is responsive
      if (cancel) throw std::runtime_error("login cancelled");
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    HttpResp r = http_post_form(std::string(kTenant) + "token",
                                {{"grant_type", "urn:ietf:params:oauth:grant-type:device_code"}, {"client_id", clientId}, {"device_code", dc.deviceCode}});
    json j = json::parse(r.body, nullptr, false);
    if (j.is_discarded()) continue;
    if (j.contains("access_token")) { t.access = j["access_token"]; t.refresh = j.value("refresh_token", ""); break; }
    std::string e = j.value("error", "");
    if (e == "authorization_pending") continue;
    if (e == "slow_down") { interval += 5; continue; }
    if (e == "authorization_declined") throw std::runtime_error("login was declined");
    if (e == "expired_token") throw std::runtime_error("the code expired, please try again");
    throw std::runtime_error("Microsoft login failed: " + j.value("error_description", e));
  }
  if (t.access.empty()) throw std::runtime_error("login timed out");
  out.type = "microsoft";
  out.refreshToken = t.refresh;
  minecraft_login(t.access, out);
  if (out.id.empty()) out.id = random_hex(8);
}

bool ms_refresh_if_needed(Account& a, const std::string& clientId, std::string* err) {
  if (!a.is_ms()) return true;
  if (!a.accessToken.empty() && a.expiresAt > now_s() + 300) return true;
  if (a.refreshToken.empty() || clientId.empty()) {
    if (err) *err = clientId.empty() ? "Microsoft sign-in is not configured in this build." : "session expired, please sign in again";
    return false;
  }
  try {
    HttpResp r = http_post_form(std::string(kTenant) + "token",
                                {{"grant_type", "refresh_token"}, {"client_id", clientId}, {"refresh_token", a.refreshToken}, {"scope", kScope}});
    json j = json::parse(r.body, nullptr, false);
    if (j.is_discarded() || !j.contains("access_token")) {
      if (err) *err = "session expired, please sign in again" + (j.is_discarded() ? std::string() : " (" + j.value("error", "") + ")");
      return false;
    }
    if (j.contains("refresh_token")) a.refreshToken = j["refresh_token"];
    minecraft_login(j["access_token"], a);
    return true;
  } catch (const std::exception& e) {
    if (err) *err = e.what();
    return false;
  }
}

// ---------------- Ely.by ----------------
std::string ely_error_text(const json& body, long status) {
  if (body.is_object()) {
    std::string m = body.value("errorMessage", "");
    if (m.empty()) m = body.value("error", "");
    if (!m.empty()) return m;
  }
  return "HTTP " + std::to_string(status);
}

bool ely_parse_auth(const json& j, const std::string& clientToken, Account& out, std::string* err) {
  auto fail = [&](const std::string& m) { if (err) *err = m; return false; };
  if (!j.is_object() || !j.contains("accessToken") || !j["accessToken"].is_string()) return fail("Ely.by answered with something unexpected");
  json prof = j.contains("selectedProfile") ? j["selectedProfile"] : json();
  if (!prof.is_object() && j.contains("availableProfiles") && j["availableProfiles"].is_array() && !j["availableProfiles"].empty()) prof = j["availableProfiles"][0];
  if (!prof.is_object() || prof.value("id", "").empty() || prof.value("name", "").empty()) return fail("this Ely.by account has no Minecraft profile");
  out.type = "elyby";
  out.name = prof["name"].get<std::string>();
  out.uuid = undash_uuid(prof["id"].get<std::string>());
  out.accessToken = j["accessToken"].get<std::string>();
  out.refreshToken = j.value("clientToken", clientToken);   // Yggdrasil client token
  out.expiresAt = 0;
  return true;
}

void ely_login(const std::string& user, const std::string& password, const std::string& totp, Account& out) {
  if (trim(user).empty() || password.empty()) throw std::runtime_error("enter your Ely.by e-mail (or username) and password");
  std::string clientToken = random_hex(16);
  json body = {{"username", trim(user)}, {"password", trim(totp).empty() ? password : password + ":" + trim(totp)},
               {"clientToken", clientToken}, {"requestUser", true}};
  HttpResp r = http_post_json(std::string(kElyAuthServer) + "/auth/authenticate", body);
  if (!r.error.empty()) throw std::runtime_error("network error: " + r.error);
  json j = json::parse(r.body, nullptr, false);
  if (!r.ok()) throw std::runtime_error(ely_error_text(j.is_discarded() ? json() : j, r.status));
  std::string err;
  Account a;
  if (j.is_discarded() || !ely_parse_auth(j, clientToken, a, &err)) throw std::runtime_error(err.empty() ? "Ely.by answered with something unexpected" : err);
  out = a;
}

bool ely_refresh_if_needed(Account& a, std::string* err) {
  if (!a.is_ely()) return true;
  HttpResp v = http_post_json(std::string(kElyAuthServer) + "/auth/validate", json{{"accessToken", a.accessToken}});
  if (!v.error.empty()) { log_warn("Ely.by: cannot check the token (" + v.error + "), continuing"); return true; }
  if (v.status == 204 || v.ok()) return true;
  HttpResp r = http_post_json(std::string(kElyAuthServer) + "/auth/refresh", json{{"accessToken", a.accessToken}, {"clientToken", a.refreshToken}});
  if (!r.error.empty()) { log_warn("Ely.by: cannot refresh the token (" + r.error + "), continuing"); return true; }
  json j = json::parse(r.body, nullptr, false);
  if (!r.ok()) { if (err) *err = "Ely.by session expired, sign in again (" + ely_error_text(j.is_discarded() ? json() : j, r.status) + ")"; return false; }
  Account fresh;
  std::string e;
  if (j.is_discarded() || !ely_parse_auth(j, a.refreshToken, fresh, &e)) { if (err) *err = e; return false; }
  a.accessToken = fresh.accessToken;
  if (!fresh.refreshToken.empty()) a.refreshToken = fresh.refreshToken;
  return true;
}

bool account_refresh_if_needed(Account& a, const std::string& msClientId, std::string* err) {
  if (a.is_ms()) return ms_refresh_if_needed(a, msClientId, err);
  if (a.is_ely()) return ely_refresh_if_needed(a, err);
  return true;
}

}  // namespace ftl
