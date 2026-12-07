// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#define IMGUI_DEFINE_MATH_OPERATORS
#include "ui.hpp"
#include "headless.hpp"
#include "extimport.hpp"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <fstream>
#include <chrono>
#include <cmath>
#include <ctime>
#include <map>
#include <set>
#include <unordered_map>

#include "auth.hpp"
#include "imgui.h"
#include "imgui_stdlib.h"
#include "iconcache.hpp"
#include "crash.hpp"
#include "theme.hpp"
#include "updater.hpp"
#include "i18n.hpp"
#include "java.hpp"
#include "instance.hpp"
#include "launch.hpp"
#include "loaders.hpp"
#include "modpack.hpp"
#include "packs.hpp"
#include "packfiles.hpp"
#include "servers.hpp"
#include "discord.hpp"
#include "mods.hpp"
#include "mojang.hpp"
#include "process.hpp"
#include "settings.hpp"
#include "skin.hpp"
#include "worlds.hpp"

#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif

namespace ftl::ui {
namespace {

enum class Page { Instances, Instance, Accounts, Skin, Console, Settings };
enum class InstTab { Mods, Browse, Packs, Servers, Worlds, Screenshots, Settings, Info };

GLFWwindow* g_window = nullptr;
std::string discord_client_id() {
  if (!global_settings().discordClientId.empty()) return global_settings().discordClientId;
#ifdef LUMEX_DISCORD_ID
  return LUMEX_DISCORD_ID;
#else
  return "";
#endif
}

ImFont* g_mono = nullptr;
Page g_page = Page::Instances;
InstTab g_instTab = InstTab::Mods;
std::string g_selInst;      // selected / open instance id
bool g_settingsDirty = false;
int g_consoleSel = -1;      // console tab: -1 = launcher log

// ---------- toast ----------
std::string g_toast;
double g_toastUntil = 0;
void toast(const std::string& s) { g_toast = s; g_toastUntil = ImGui::GetTime() + 6.0; }

int64_t now_s() { return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }

// Translated text with %s placeholders filled in order (arguments are std::string, so no printf type hazards).
std::string trs(const char* key, const std::string& a = "", const std::string& b = "") {
  std::string s = tr(key), out;
  const std::string* args[] = {&a, &b};
  size_t ai = 0;
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] == '%' && i + 1 < s.size() && s[i + 1] == 's' && ai < 2) { out += *args[ai++]; i++; }
    else out += s[i];
  }
  return out;
}

// Runs a job; failures show up as a toast.
JobPtr ui_job(const std::string& title, std::function<void(Job&)> fn, std::function<void(Job&)> ok = nullptr) {
  return start_job(title, std::move(fn), [ok, title](Job& j) {
    std::string e = j.get_error();
    if (!e.empty()) {
      launcher_log().push("[error] " + title + " failed: " + e);   // full text stays in Console > Launcher
      toast(trs("%s failed: %s (see Console)", title, e.substr(0, e.find('\n')).substr(0, 160)));
      if (title.rfind("Launch ", 0) == 0) { g_page = Page::Console; g_consoleSel = -1; }
    }
    else if (ok) ok(j);
  });
}

std::string fmt_count(int64_t n) {
  char b[32];
  if (n >= 1000000) snprintf(b, sizeof b, "%.1fM", n / 1e6);
  else if (n >= 1000) snprintf(b, sizeof b, "%.1fk", n / 1e3);
  else snprintf(b, sizeof b, "%lld", (long long)n);
  return b;
}
std::string fmt_time(int64_t sec) {
  char b[32];
  if (sec < 60) return "<1 min";
  if (sec < 3600) snprintf(b, sizeof b, "%lld min", (long long)(sec / 60));
  else snprintf(b, sizeof b, "%.1f h", sec / 3600.0);
  return b;
}
std::string fmt_date(int64_t t) {
  if (!t) return "never";
  std::time_t tt = (std::time_t)t;
  char b[32];
  std::strftime(b, sizeof b, "%Y-%m-%d %H:%M", std::localtime(&tt));
  return b;
}

void open_folder(const fs::path& p) {
  std::error_code ec;
  fs::create_directories(p, ec);
#ifdef _WIN32
  std::string cmd = "explorer \"" + p.string() + "\"";
#elif defined(__APPLE__)
  std::string cmd = "open '" + p.string() + "' >/dev/null 2>&1 &";
#else
  std::string cmd = "xdg-open '" + p.string() + "' >/dev/null 2>&1 &";
#endif
  int rc = std::system(cmd.c_str());
  (void)rc;
}

void open_path(const fs::path& p) {  // opens a file with the system viewer
#ifdef _WIN32
  std::string cmd = "start \"\" \"" + p.string() + "\"";
#elif defined(__APPLE__)
  std::string cmd = "open '" + p.string() + "' >/dev/null 2>&1 &";
#else
  std::string cmd = "xdg-open '" + p.string() + "' >/dev/null 2>&1 &";
#endif
  int rc = std::system(cmd.c_str());
  (void)rc;
}

// ---------- async value holder ----------
template <class T>
struct Async {
  std::mutex m;
  T value{};
  std::string err;
  bool loading = false;
  std::string key;
};

// ============================================================ sessions (running games)
struct SessionShared {
  std::atomic<bool> exited{false};
  std::atomic<int> code{0};
  bool accounted = false;  // UI thread only
};
struct Session {
  std::string instId, title;
  std::shared_ptr<LogBuffer> log = std::make_shared<LogBuffer>();
  std::shared_ptr<SessionShared> st = std::make_shared<SessionShared>();
  std::unique_ptr<Process> proc;
  int64_t started = 0;
  int uid = 0;        // stable tab id
  bool hidden = false;  // console tab closed by the user
};
std::vector<std::shared_ptr<Session>> g_sessions;
int g_sessionUid = 0;

bool instance_running(const std::string& id) {
  for (auto& s : g_sessions) if (s->instId == id && !s->st->exited) return true;
  return false;
}

Account* resolve_account(const Instance& inst) {
  auto& as = accounts();
  if (!inst.settings.accountId.empty()) if (Account* a = as.find(inst.settings.accountId)) return a;
  if (Account* a = as.find(global_settings().selectedAccount)) return a;
  return as.all().empty() ? nullptr : &as.all()[0];
}

void start_session(const std::string& instId, const std::string& title, const std::shared_ptr<LaunchPlan>& plan, const Account& acc) {
  auto s = std::make_shared<Session>();
  s->instId = instId;
  s->title = title;
  s->started = now_s();
  s->uid = ++g_sessionUid;
  std::string cmdline = "$";
  for (auto& a : plan->argv) {
    std::string shown = (acc.has_token() && !acc.accessToken.empty() && a == acc.accessToken) ? "<token>" : a;
    cmdline += " " + shown;
  }
  s->log->push(cmdline);
  s->proc = std::make_unique<Process>();
  ProcSpec spec{plan->argv, plan->cwd, plan->env};
  auto log = s->log;
  auto st = s->st;
  std::string post = plan->postExit;
  fs::path cwd = plan->cwd;
  std::string err;
  bool ok = s->proc->start(
      spec, [log](const std::string& l) { log->push(l); },
      [log, st, post, cwd](int code) {
        log->push("[launcher] game exited with code " + std::to_string(code));
        if (!post.empty()) run_shell(post, cwd, [log](const std::string& l) { log->push("[post-exit] " + l); });
        st->code = code;
        st->exited = true;
      },
      &err);
  if (!ok) {
    toast(trs("Could not start the game: %s", err));
    s->log->push("[launcher] " + err);
    s->st->exited = true;
  }
  g_sessions.push_back(s);
  g_consoleSel = (int)g_sessions.size() - 1;
  if (plan->showConsole) g_page = Page::Console;
  if (plan->minimize && ok && g_window) glfwIconifyWindow(g_window);
}

void launch_instance(const std::string& instId, const std::string& joinServer = "") {
  Instance* inst = instances().find(instId);
  if (!inst) return;
  Account* a = resolve_account(*inst);
  if (!a) { toast(tr("Add an account first (Accounts page).")); g_page = Page::Accounts; return; }
  if (instance_running(instId)) { toast(tr("This instance is already running.")); return; }
  auto acc = std::make_shared<Account>(*a);
  auto copy = std::make_shared<Instance>(*inst);
  if (!joinServer.empty()) copy->settings.joinServer = joinServer;   // one-off: the saved setting is not touched
  auto plan = std::make_shared<LaunchPlan>();
  GlobalSettings g = global_settings();
  ui_job("Launch " + inst->name,
         [=](Job& j) {
           std::string err;
           j.prog.set_msg("Checking account");
           if (!account_refresh_if_needed(*acc, g.msClientId, &err)) throw std::runtime_error("sign-in: " + err);
           *plan = prepare_launch(*copy, *acc, g, &j.prog);
           launcher_log().push("[launch] java: " + plan->javaPath + " | game dir: " + plan->cwd.string() + " | args: " + std::to_string(plan->argv.size()));
           if (!plan->preLaunch.empty()) {
             j.prog.set_msg("Running pre-launch command");
             int rc = run_shell(plan->preLaunch, plan->cwd, [](const std::string& l) { launcher_log().push("[pre-launch] " + l); });
             if (rc != 0) throw std::runtime_error("pre-launch command failed (exit " + std::to_string(rc) + ")");
           }
         },
         [=](Job&) {
           if (Instance* i = instances().find(copy->id)) {
             i->versionId = copy->versionId;
             i->lastPlayed = now_s();
             i->save();
           }
           if (Account* a2 = accounts().find(acc->id)) { *a2 = *acc; accounts().save(); }  // refreshed tokens
           start_session(copy->id, copy->name, plan, *acc);
         });
}

// ---------- crash analysis dialog ----------
struct CrashDialog {
  bool wantOpen = false, open = false;
  std::string instName, source, text;
  fs::path file;
  std::vector<CrashFinding> findings;
  std::shared_ptr<std::string> url = std::make_shared<std::string>();   // filled by the upload job
  bool uploading = false;
} g_crash;

std::vector<std::string> log_secrets() {
  std::vector<std::string> s;
  for (auto& a : accounts().all()) { if (!a.accessToken.empty()) s.push_back(a.accessToken); if (!a.refreshToken.empty()) s.push_back(a.refreshToken); }
  return s;
}

// Reads the crash report / log of this run (falls back to the console text) and opens the dialog.
void open_crash_dialog(const std::string& instId, int64_t since, const std::string& consoleText) {
  CrashDialog d;
  Instance* inst = instances().find(instId);
  d.instName = inst ? inst->name : instId;
  if (inst) d.text = gather_crash_text(*inst, since, &d.source, &d.file);
  if (d.text.empty()) { d.text = consoleText; d.source = "console output"; d.file.clear(); }
  d.findings = analyze_crash_text(d.text);
  if (d.findings.empty() && !consoleText.empty() && d.source != "console output") {   // the log file said nothing: the console may
    auto f = analyze_crash_text(consoleText);
    if (!f.empty()) { d.findings = f; d.text += "\n\n--- console ---\n" + consoleText; }
  }
  d.wantOpen = true;
  g_crash = std::move(d);
}

std::set<std::string> g_killed;  // instances the user stopped on purpose (no crash notice)

void account_time_update() {
  for (auto& s : g_sessions) {
    if (s->st->exited && !s->st->accounted) {
      s->st->accounted = true;
      if (Instance* i = instances().find(s->instId)) {
        i->playTimeSec += std::max<int64_t>(0, now_s() - s->started);
        i->save();
      }
      if (s->st->code != 0 && !g_killed.count(s->instId)) {
        open_crash_dialog(s->instId, s->started, s->log->all());
      }
      g_killed.erase(s->instId);
    }
  }
}

// ============================================================ manifest / loader versions
Async<std::vector<McVersion>> g_manifest;

void ensure_manifest() {
  std::lock_guard<std::mutex> l(g_manifest.m);
  if (g_manifest.loading || !g_manifest.value.empty()) return;
  g_manifest.loading = true;
  g_manifest.err.clear();
  start_job("Load Minecraft versions", [](Job&) {
    std::vector<McVersion> v;
    std::string err;
    try { v = fetch_manifest(); } catch (const std::exception& e) { err = e.what(); }
    std::lock_guard<std::mutex> l(g_manifest.m);
    g_manifest.value = v;
    g_manifest.err = err;
    g_manifest.loading = false;
  });
}

std::vector<McVersion> filtered_versions() {
  std::vector<McVersion> out;
  std::lock_guard<std::mutex> l(g_manifest.m);
  auto& g = global_settings();
  for (auto& v : g_manifest.value) {
    if (v.type == "release" || (v.type == "snapshot" && g.showSnapshots) || ((v.type == "old_beta" || v.type == "old_alpha") && g.showOldVersions))
      out.push_back(v);
  }
  return out;
}

Async<std::vector<std::string>> g_loaderVers;
void request_loader_versions(Loader l, const std::string& mc) {
  std::string key = std::string(loader_name(l)) + "|" + mc;
  {
    std::lock_guard<std::mutex> lk(g_loaderVers.m);
    if (g_loaderVers.key == key) return;
    g_loaderVers.key = key;
    g_loaderVers.value.clear();
    g_loaderVers.err.clear();
    g_loaderVers.loading = (l != Loader::Vanilla);
  }
  if (l == Loader::Vanilla) return;
  start_job("Load " + std::string(loader_label(l)) + " versions", [l, mc, key](Job&) {
    std::vector<std::string> v;
    std::string err;
    try { v = loader_versions(l, mc); } catch (const std::exception& e) { err = e.what(); }
    std::lock_guard<std::mutex> lk(g_loaderVers.m);
    if (g_loaderVers.key != key) return;  // user moved on
    g_loaderVers.value = v;
    g_loaderVers.err = err;
    g_loaderVers.loading = false;
  });
}

// ============================================================ widgets
void help(const char* text) {
  ImGui::SameLine();
  ImGui::TextDisabled("(?)");
  if (ImGui::IsItemHovered()) ImGui::SetTooltip(tr("%s"), text);
}

// Where the editors of the per-instance settings start: wide enough for the longest label + "(?)" at any UI scale.
float override_col() { return std::max(210.f, ImGui::GetFontSize() * 17.f); }

// "Override" checkbox + editor. When unchecked the instance inherits the global value.
template <class T, class Editor>
bool override_row(const char* label, std::optional<T>& opt, const T& globalValue, Editor editor, const char* tip = nullptr) {
  ImGui::PushID(label);
  bool changed = false;
  bool on = opt.has_value();
  if (ImGui::Checkbox("##ov", &on)) {
    if (on) opt = globalValue; else opt.reset();
    changed = true;
  }
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Override the global setting for this instance"));
  ImGui::SameLine();
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(label);
  if (tip) help(tip);
  ImGui::SameLine(override_col());
  ImGui::SetNextItemWidth(320.f);
  if (on) {
    changed |= editor(*opt);
  } else {
    ImGui::BeginDisabled();
    T tmp = globalValue;
    editor(tmp);
    ImGui::EndDisabled();
  }
  ImGui::PopID();
  return changed;
}

bool edit_bool(bool& v) { return ImGui::Checkbox("##v", &v); }
bool edit_str(std::string& v) { return ImGui::InputText("##v", &v); }
bool edit_mem(int& v) { return ImGui::SliderInt("##v", &v, 256, 32768, "%d MB", ImGuiSliderFlags_Logarithmic); }
bool edit_int(int& v) { return ImGui::InputInt("##v", &v, 0, 0); }
bool edit_multiline(std::string& v) { return ImGui::InputTextMultiline("##v", &v, ImVec2(320, 60)); }

// ============================================================ design system
ImVec4 col(uint32_t rgb, float a = 1.f) { return ImVec4(((rgb >> 16) & 255) / 255.f, ((rgb >> 8) & 255) / 255.f, (rgb & 255) / 255.f, a); }
ImU32 col32(uint32_t rgb, float a = 1.f) { return ImGui::ColorConvertFloat4ToU32(col(rgb, a)); }
ImU32 with_alpha(ImU32 c, float k) {
  ImU32 a = (ImU32)std::clamp((float)((c >> 24) & 255) * k, 0.f, 255.f);
  return (c & 0x00FFFFFF) | (a << 24);
}
namespace pal {
// The palette is computed from the active theme (see theme.hpp). Values are runtime so a theme change can cross-fade.
uint32_t bg, side, panel, panel2, panel3, border, text, dim, accent, accentHi, accentLo, danger, warn, blue, ink,
    mute, soft, faint, mid, strong, disabled, hoverBtn, activeBtn, frameActive, scrollHover, plot, glyphBright, glyphMid, glyph90, ov;
// Same order as the slots in theme.cpp.
uint32_t* const ptrs[] = {&bg, &side, &panel, &panel2, &panel3, &border, &text, &dim, &accent, &accentHi, &accentLo, &danger, &warn, &blue, &ink,
                          &mute, &soft, &faint, &mid, &strong, &disabled, &hoverBtn, &activeBtn, &frameActive, &scrollHover, &plot, &glyphBright, &glyphMid, &glyph90, &ov};
constexpr size_t kCount = sizeof(ptrs) / sizeof(ptrs[0]);
uint32_t from[kCount], to[kCount];
float mix = 1.f;          // 0 = `from`, 1 = `to`
std::string sig;          // what the current palette was built from (theme id + revision)
uint32_t lerp(uint32_t a, uint32_t b, float t) {
  auto ch = [&](int sh) {
    float x = (float)((a >> sh) & 255), y = (float)((b >> sh) & 255);
    return (uint32_t)std::clamp((int)std::lround(x + (y - x) * t), 0, 255);
  };
  return (ch(16) << 16) | (ch(8) << 8) | ch(0);
}
void apply_mix() { for (size_t i = 0; i < kCount; i++) *ptrs[i] = lerp(from[i], to[i], mix); }
// Switches to a new palette, fading from the colours on screen when `animate` is set.
void set_target(const std::vector<uint32_t>& p, bool animate) {
  for (size_t i = 0; i < kCount && i < p.size(); i++) { from[i] = animate ? *ptrs[i] : p[i]; to[i] = p[i]; }
  mix = animate ? 0.f : 1.f;
  apply_mix();
}
// Moves towards the target palette; returns true while the palette changed this frame.
bool step(float dt, bool animate) {
  if (mix >= 1.f) return false;
  mix = animate ? std::min(1.f, mix + dt * 4.5f) : 1.f;
  apply_mix();
  return true;
}
bool init_once = (set_target(base_palette(false), false), true);
}  // namespace pal

// ---------------- themes ----------------
std::vector<Theme> g_themes;
int g_themesRev = 0;
void reload_themes() {
  g_themes = builtin_themes();
  for (auto& u : load_user_themes(paths().root / "themes")) g_themes.push_back(u);
  g_themesRev++;
}
const Theme& find_theme(const std::string& id) {
  if (g_themes.empty()) reload_themes();
  for (auto& t : g_themes) if (t.id == id) return t;
  return g_themes[0];
}
struct ThemeEdit {
  bool active = false, advanced = false;
  Theme t;
  int rev = 0;
  std::string err;
} g_tedit;
// ---------------- animation helpers ----------------
bool g_animLive = false;   // true while something is still moving -> keep redrawing
std::unordered_map<ImGuiID, float> g_anim;
// Eases a per-widget value towards `target` (0..1). With animations off it jumps.
float anim_to(ImGuiID id, float target, float rate = 16.f) {
  float& v = g_anim.try_emplace(id, target).first->second;
  if (!global_settings().animations) { v = target; return v; }
  float k = 1.f - std::exp(-rate * ImGui::GetIO().DeltaTime);
  v += (target - v) * k;
  if (std::fabs(target - v) < 0.004f) v = target; else g_animLive = true;
  return v;
}
float anim_hover(bool on, float rate = 16.f) { return anim_to(ImGui::GetItemID(), on ? 1.f : 0.f, rate); }
ImU32 mix32(uint32_t a, uint32_t b, float t, float alpha = 1.f) { return col32(pal::lerp(a, b, t), alpha); }

uint32_t loader_color(Loader) { return pal::mute; }
uint32_t avatar_color(const std::string& s) {
  static const uint32_t cs[] = {0x7a7a7a, 0x8c8c8c, 0x9e9e9e, 0xb0b0b0, 0x6a6a6a, 0xc2c2c2};
  return cs[std::hash<std::string>{}(s) % 6];
}
std::string first_glyph(const std::string& s) {
  if (s.empty()) return "?";
  unsigned char c = (unsigned char)s[0];
  size_t n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
  std::string g = s.substr(0, std::min(n, s.size()));
  if (g.size() == 1) g[0] = (char)toupper((unsigned char)g[0]);
  else if (g.size() == 2 && (unsigned char)g[0] == 0xD0 && (unsigned char)g[1] >= 0xB0 && (unsigned char)g[1] <= 0xBF) g[1] = (char)((unsigned char)g[1] - 0x20);
  else if (g.size() == 2 && (unsigned char)g[0] == 0xD1 && (unsigned char)g[1] >= 0x80 && (unsigned char)g[1] <= 0x8F) { g[0] = (char)0xD0; g[1] = (char)(0xA0 + ((unsigned char)g[1] - 0x80)); }
  return g;
}

// Button that never clips its text when a translation is longer than the width the layout assumed.
// Registers the sentences friendly_network_error() can return, so they are extracted for translation.
[[maybe_unused]] const char* const kNetMsgs[] = {
  N_("The site is limiting requests. Wait a minute and try again."), N_("The site refused the request (access denied)."),
  N_("Not found on the site."), N_("The site has a problem right now. Try again later."),
  N_("Could not find the server. Check your internet connection."), N_("The server took too long to answer. Try again."),
  N_("A secure connection could not be made. Check the date and time on this computer."),
  N_("Could not reach the server. Check your internet connection and try again."),
};

// Error line: a short human sentence, the raw text on hover.
void draw_error_text(const std::string& raw) {
  std::string f = friendly_network_error(raw);
  ImGui::PushStyleColor(ImGuiCol_Text, col(pal::accentHi));
  ImGui::PushTextWrapPos();
  ImGui::TextUnformatted(f.empty() ? raw.substr(0, 240).c_str() : tr(f.c_str()));
  ImGui::PopTextWrapPos();
  ImGui::PopStyleColor();
  if (!f.empty() && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", raw.substr(0, 400).c_str());
}

// Splits the card's inner width between Install / Versions / Page so buttons never look squashed.
void card_button_widths(float out[3]) {
  float avail = ImGui::GetContentRegionAvail().x - 16.f;
  float pad = ImGui::GetStyle().FramePadding.x * 2 + 12.f;
  float wi = ImGui::CalcTextSize(tr("Install")).x + pad;
  float wv = ImGui::CalcTextSize(tr("Versions...")).x + pad;
  float wp = ImGui::CalcTextSize(tr("Page")).x + pad;
  float sum = wi + wv + wp, extra = avail - sum;
  if (extra < 0) extra = 0;
  out[0] = wi + extra * 0.30f; out[1] = wv + extra * 0.45f; out[2] = wp + extra * 0.25f;
}

bool fit_button(const char* label, ImVec2 size = ImVec2(0, 0)) {
  if (size.x > 0.f) size.x = std::max(size.x, ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.f + 4.f);
  return ImGui::Button(label, size);
}
bool accent_button(const char* label, ImVec2 size = ImVec2(0, 0)) {
  ImGui::PushStyleColor(ImGuiCol_Button, col(pal::accent));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, col(pal::accentHi));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, col(pal::accentLo));
  ImGui::PushStyleColor(ImGuiCol_Text, col(pal::ink));
  bool r = fit_button(label, size);
  ImGui::PopStyleColor(4);
  return r;
}
bool danger_button(const char* label, ImVec2 size = ImVec2(0, 0)) {
  ImGui::PushStyleColor(ImGuiCol_Button, col(pal::panel2));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, col(pal::panel3));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, col(pal::activeBtn));
  ImGui::PushStyleColor(ImGuiCol_Border, col(pal::strong));
  ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.f);
  bool r = fit_button(label, size);
  ImGui::PopStyleVar();
  ImGui::PopStyleColor(4);
  return r;
}
bool ghost_button(const char* label, ImVec2 size = ImVec2(0, 0)) {
  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, col(pal::panel3));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, col(pal::panel3, 0.7f));
  bool r = fit_button(label, size);
  ImGui::PopStyleColor(3);
  return r;
}
void chip(const char* text, uint32_t color, float alpha = 0.16f) {
  ImVec2 ts = ImGui::CalcTextSize(text), pad(9, 3), p = ImGui::GetCursorScreenPos();
  ImVec2 sz(ts.x + pad.x * 2, ts.y + pad.y * 2);
  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(p, p + sz, col32(color, alpha), sz.y * 0.5f);
  dl->AddText(p + pad, col32(color), text);
  ImGui::Dummy(sz);
}
void title(const char* text) {
  ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.65f);
  ImGui::TextUnformatted(text);
  ImGui::PopFont();
}
void section(const char* text) {
  ImGui::Dummy(ImVec2(0, 6));
  std::string up;
  for (const char* c = text; *c; c++) up += (char)toupper((unsigned char)*c);
  ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 0.82f);
  ImGui::PushStyleColor(ImGuiCol_Text, col(pal::dim));
  ImGui::TextUnformatted(up.c_str());
  ImGui::PopStyleColor();
  ImGui::PopFont();
  ImVec2 p = ImGui::GetCursorScreenPos();
  ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x, p.y), ImVec2(p.x + ImGui::GetContentRegionAvail().x, p.y), col32(pal::border), 1.f);
  ImGui::Dummy(ImVec2(0, 6));
}
void begin_panel(const char* id, float height = 0, float width = 0) {
  ImGui::PushStyleColor(ImGuiCol_ChildBg, col(pal::panel));
  ImGui::PushStyleColor(ImGuiCol_Border, col(pal::border));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16, 14));
  ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 6.f);
  ImGuiChildFlags f = ImGuiChildFlags_Borders | (height <= 0 ? ImGuiChildFlags_AutoResizeY : 0);
  ImGui::BeginChild(id, ImVec2(width, height), f);
  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor(2);
}
void end_panel() {
  ImGui::EndChild();
  ImGui::Dummy(ImVec2(0, 4));
}

void draw_icon(Page p, ImVec2 c, float s, ImU32 color) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  switch (p) {
    case Page::Instances:
    case Page::Instance:
      for (int i = 0; i < 4; i++) {
        float ox = (i % 2) ? 0.12f * s : -s, oy = (i / 2) ? 0.12f * s : -s;
        dl->AddRectFilled(ImVec2(c.x + ox, c.y + oy), ImVec2(c.x + ox + 0.88f * s, c.y + oy + 0.88f * s), color, 2.5f);
      }
      break;
    case Page::Accounts:
      dl->AddCircleFilled(ImVec2(c.x, c.y - 0.38f * s), 0.46f * s, color, 20);
      dl->AddRectFilled(ImVec2(c.x - 0.9f * s, c.y + 0.22f * s), ImVec2(c.x + 0.9f * s, c.y + 0.95f * s), color, 0.55f * s, ImDrawFlags_RoundCornersTop);
      break;
    case Page::Skin: {
      ImVec2 top[4] = {{c.x, c.y - s}, {c.x + 0.87f * s, c.y - 0.5f * s}, {c.x, c.y}, {c.x - 0.87f * s, c.y - 0.5f * s}};
      ImVec2 left[4] = {{c.x - 0.87f * s, c.y - 0.5f * s}, {c.x, c.y}, {c.x, c.y + s}, {c.x - 0.87f * s, c.y + 0.5f * s}};
      ImVec2 right[4] = {{c.x, c.y}, {c.x + 0.87f * s, c.y - 0.5f * s}, {c.x + 0.87f * s, c.y + 0.5f * s}, {c.x, c.y + s}};
      dl->AddConvexPolyFilled(top, 4, color);
      dl->AddConvexPolyFilled(left, 4, with_alpha(color, 0.62f));
      dl->AddConvexPolyFilled(right, 4, with_alpha(color, 0.38f));
      break;
    }
    case Page::Console:
      dl->AddRect(ImVec2(c.x - s, c.y - 0.8f * s), ImVec2(c.x + s, c.y + 0.8f * s), color, 3.5f, 0, 1.7f);
      dl->AddLine(ImVec2(c.x - 0.55f * s, c.y - 0.28f * s), ImVec2(c.x - 0.15f * s, c.y + 0.02f * s), color, 1.8f);
      dl->AddLine(ImVec2(c.x - 0.15f * s, c.y + 0.02f * s), ImVec2(c.x - 0.55f * s, c.y + 0.32f * s), color, 1.8f);
      dl->AddLine(ImVec2(c.x + 0.05f * s, c.y + 0.38f * s), ImVec2(c.x + 0.55f * s, c.y + 0.38f * s), color, 1.8f);
      break;
    case Page::Settings:
      dl->AddCircle(c, 0.5f * s, color, 20, 2.2f);
      for (int k = 0; k < 8; k++) {
        float a = k * 0.7853982f;
        ImVec2 d(std::cos(a), std::sin(a));
        dl->AddLine(ImVec2(c.x + d.x * 0.72f * s, c.y + d.y * 0.72f * s), ImVec2(c.x + d.x * 1.02f * s, c.y + d.y * 1.02f * s), color, 2.8f);
      }
      break;
  }
}

void draw_avatar(ImVec2 center, float radius, const std::string& name, uint32_t color, bool square = false) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  if (square) dl->AddRectFilled(ImVec2(center.x - radius, center.y - radius), ImVec2(center.x + radius, center.y + radius), col32(color), radius * 0.45f);
  else dl->AddCircleFilled(center, radius, col32(color), 32);
  std::string g = first_glyph(name);
  float fs = radius * 1.05f;
  ImFont* f = ImGui::GetFont();
  ImVec2 ts = f->CalcTextSizeA(fs, FLT_MAX, 0.f, g.c_str());
  dl->AddText(f, fs, ImVec2(center.x - ts.x * 0.5f, center.y - ts.y * 0.5f), col32(pal::ink), g.c_str());
}

void draw_crash_dialog() {
  if (g_crash.wantOpen) { ImGui::OpenPopup(tr("Game crashed")); g_crash.wantOpen = false; g_crash.open = true; }
  if (!g_crash.open) return;
  ImGui::SetNextWindowSize(ImVec2(680, 0), ImGuiCond_Appearing);
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  bool open = true;
  if (!ImGui::BeginPopupModal(tr("Game crashed"), &open, ImGuiWindowFlags_AlwaysAutoResize)) { if (!open) g_crash.open = false; return; }
  ImGui::TextWrapped("%s", trs("\"%s\" stopped unexpectedly. Analysed: %s", g_crash.instName, g_crash.source).c_str());
  ImGui::Spacing();
  if (g_crash.findings.empty()) {
    ImGui::TextWrapped("%s", tr("No known problem was recognised. Upload the log and ask for help, or look at the Console page."));
  } else {
    ImGui::BeginChild("findings", ImVec2(0, std::min(380.f, 120.f * (float)g_crash.findings.size() + 20.f)), ImGuiChildFlags_Borders);
    for (auto& f : g_crash.findings) {
      ImGui::PushStyleColor(ImGuiCol_Text, col(f.level == CrashFinding::Error ? pal::accentHi : pal::text));
      ImGui::TextWrapped("%s", tr(f.title.c_str()));
      ImGui::PopStyleColor();
      if (!f.detail.empty()) { ImGui::PushTextWrapPos(); ImGui::TextDisabled("%s", tr(f.detail.c_str())); ImGui::PopTextWrapPos(); }
      if (!f.advice.empty()) { ImGui::PushTextWrapPos(); ImGui::Text("> %s", tr(f.advice.c_str())); ImGui::PopTextWrapPos(); }
      ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
    }
    ImGui::EndChild();
  }
  ImGui::Spacing();
  if (!g_crash.url->empty()) {
    ImGui::TextWrapped("%s", trs("Log uploaded: %s (link copied)", *g_crash.url).c_str());
    if (fit_button(tr("Open link"))) open_url(*g_crash.url);
    ImGui::SameLine();
  } else {
    if (g_crash.uploading) ImGui::BeginDisabled();
    if (fit_button(tr("Upload log to mclo.gs"))) {
      g_crash.uploading = true;
      std::string text = redact_log(g_crash.text, log_secrets());
      auto url = g_crash.url;
      ui_job("Upload log", [text, url](Job&) {
        std::string err;
        std::string u = upload_log_mclogs(text, &err);
        if (u.empty()) throw std::runtime_error(err);
        *url = u;
      }, [url](Job&) { g_crash.uploading = false; ImGui::SetClipboardText(url->c_str()); toast(tr("Log uploaded, the link is copied.")); });
    }
    if (g_crash.uploading) ImGui::EndDisabled();
    ImGui::TextDisabled("%s", tr("The log is public for anyone with the link. Access tokens and your user name are removed."));
    ImGui::SameLine();
  }
  ImGui::NewLine();
  if (!g_crash.file.empty() && ghost_button(tr("Open crash file folder"))) open_folder(g_crash.file.parent_path());
  if (!g_crash.file.empty()) ImGui::SameLine();
  if (fit_button(tr("Copy log"))) ImGui::SetClipboardText(redact_log(g_crash.text, log_secrets()).c_str());
  ImGui::SameLine();
  if (fit_button(tr("Close"), ImVec2(100, 0))) { g_crash.open = false; ImGui::CloseCurrentPopup(); }
  ImGui::EndPopup();
}

// ---------- launcher self-update ----------
struct UpdateState {
  UpdateInfo info;
  bool checking = false, wantOpen = false, open = false, installing = false, canInstall = false;
  std::shared_ptr<UpdateInfo> result = std::make_shared<UpdateInfo>();
} g_upd;

bool any_game_running() {
  for (auto& s : g_sessions) if (!s->st->exited) return true;
  return false;
}

// manual = the user pressed "Check now": report "up to date" and errors; otherwise stay silent.
void check_launcher_update(bool manual) {
  if (g_upd.checking || g_upd.installing) return;
  g_upd.checking = true;
  auto res = g_upd.result;
  start_job("Check launcher update", [res](Job&) {
    std::string err;
    if (!check_for_update(*res, &err)) throw std::runtime_error(err);
  }, [manual, res](Job& j) {
    g_upd.checking = false;
    std::string e = j.get_error();
    if (!e.empty()) {
      launcher_log().push("[update] check failed: " + e);
      if (manual) toast(trs("%s failed: %s (see Console)", "Check launcher update", e.substr(0, 160)));
      return;
    }
    g_upd.info = *res;
    bool skipped = global_settings().skippedUpdate == res->version;
    if (res->available && (manual || !skipped)) { g_upd.wantOpen = true; }
    else if (manual) toast(tr("Lumex Launcher is up to date."));
  });
}

void install_launcher_update() {
  if (g_upd.installing) return;
  g_upd.installing = true;
  UpdateInfo info = g_upd.info;
  start_job("Updating Lumex Launcher", [info](Job& j) {
    std::string err;
    fs::path exe = self_exe();
    fs::path appimage = appimage_path();
    if (exe.empty()) throw std::runtime_error("cannot find the launcher executable");
    j.prog.set_msg("Downloading " + info.version);
    fs::path pkg, root;
    if (!download_update(info, pkg, &j.prog, &err)) throw std::runtime_error(err);
    if (!appimage.empty()) {
      j.prog.set_msg("Replacing the AppImage");
      if (!apply_appimage_update(pkg, appimage, &err)) throw std::runtime_error(err);
    } else {
      j.prog.set_msg("Unpacking");
      if (!stage_update(pkg, exe.filename().string(), root, &err)) throw std::runtime_error(err);
      j.prog.set_msg("Replacing files");
      if (!apply_update(root, exe.parent_path(), &err)) throw std::runtime_error(err);
    }
    std::error_code ec; fs::remove_all(pkg.parent_path(), ec);
  }, [](Job& j) {
    g_upd.installing = false;
    std::string e = j.get_error();
    if (!e.empty()) {
      launcher_log().push("[update] install failed: " + e);
      toast(trs("Update failed: %s", e.substr(0, e.find('\n')).substr(0, 160)));
      return;
    }
    if (relaunch_self({"--root", paths().root.string()})) { if (g_window) glfwSetWindowShouldClose(g_window, 1); }
    else toast(tr("Updated. Please start the launcher again."));
  });
}

void draw_update_dialog() {
  if (g_upd.wantOpen) { ImGui::OpenPopup(tr("Update available")); g_upd.wantOpen = false; g_upd.open = true; }
  if (!g_upd.open) return;
  ImGui::SetNextWindowSize(ImVec2(560, 0), ImGuiCond_Appearing);
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  bool open = true;
  if (!ImGui::BeginPopupModal(tr("Update available"), &open, ImGuiWindowFlags_AlwaysAutoResize)) { if (!open) g_upd.open = false; return; }
  ImGui::TextWrapped("%s", trs("Lumex Launcher %s is available. You have %s.", g_upd.info.version, kAppVersion).c_str());
  if (!g_upd.info.notes.empty()) {
    ImGui::Spacing();
    ImGui::BeginChild("updnotes", ImVec2(0, 200), ImGuiChildFlags_Borders);
    ImGui::PushTextWrapPos();
    ImGui::TextUnformatted(g_upd.info.notes.substr(0, 4000).c_str());
    ImGui::PopTextWrapPos();
    ImGui::EndChild();
  }
  ImGui::Spacing();
  bool block = !g_upd.canInstall || g_upd.installing || any_game_running();
  if (!g_upd.canInstall) ImGui::TextWrapped("%s", tr("The launcher folder is not writable, so it cannot update itself. Download the new version from the release page."));
  else if (any_game_running()) ImGui::TextWrapped("%s", tr("Close the running game before updating."));
  if (block) ImGui::BeginDisabled();
  if (fit_button(tr("Update and restart"))) install_launcher_update();
  if (block) ImGui::EndDisabled();
  ImGui::SameLine();
  if (ghost_button(tr("Release page"))) open_url(g_upd.info.pageUrl);
  ImGui::SameLine();
  if (ghost_button(tr("Skip this version"))) {
    global_settings().skippedUpdate = g_upd.info.version; g_settingsDirty = true;
    g_upd.open = false; ImGui::CloseCurrentPopup();
  }
  ImGui::SameLine();
  if (fit_button(tr("Later"), ImVec2(100, 0))) { g_upd.open = false; ImGui::CloseCurrentPopup(); }
  ImGui::EndPopup();
}

// ---------- "find installed Java" picker ----------
struct JavaPick {
  bool wantOpen = false, open = false;
  std::function<void(const std::string&)> apply;
  std::shared_ptr<std::mutex> m = std::make_shared<std::mutex>();
  std::shared_ptr<std::vector<JavaInstall>> list = std::make_shared<std::vector<JavaInstall>>();
  std::shared_ptr<bool> loading = std::make_shared<bool>(false);
} g_javaPick;

void open_java_picker(std::function<void(const std::string&)> apply) {
  g_javaPick.apply = std::move(apply);
  g_javaPick.wantOpen = true;
  auto m = g_javaPick.m; auto list = g_javaPick.list; auto loading = g_javaPick.loading;
  { std::lock_guard<std::mutex> l(*m); *loading = true; list->clear(); }
  std::thread([=] {
    auto r = find_installed_javas();
    std::lock_guard<std::mutex> l(*m);
    *list = r; *loading = false;
  }).detach();
}

void draw_java_picker() {
  if (g_javaPick.wantOpen) { ImGui::OpenPopup(tr("Installed Java")); g_javaPick.wantOpen = false; g_javaPick.open = true; }
  if (!g_javaPick.open) return;
  ImGui::SetNextWindowSize(ImVec2(620, 0), ImGuiCond_Appearing);
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  bool open = true;
  if (!ImGui::BeginPopupModal(tr("Installed Java"), &open, ImGuiWindowFlags_AlwaysAutoResize)) { if (!open) g_javaPick.open = false; return; }
  std::vector<JavaInstall> list; bool loading;
  { std::lock_guard<std::mutex> l(*g_javaPick.m); list = *g_javaPick.list; loading = *g_javaPick.loading; }
  if (loading) ImGui::TextDisabled("%s", tr("Searching for Java..."));
  else if (list.empty()) ImGui::TextDisabled("%s", tr("No Java found. Turn on automatic Java, or type the path to java manually."));
  for (auto& j : list) {
    std::string label = "Java " + std::to_string(j.major) + "   " + j.exe.u8string() + "   (" + j.source + ")";
    ImGui::PushID(j.exe.u8string().c_str());
    if (ImGui::Selectable(label.c_str())) {
      if (g_javaPick.apply) g_javaPick.apply(j.exe.u8string());
      g_javaPick.open = false;
      ImGui::CloseCurrentPopup();
    }
    ImGui::PopID();
  }
  ImGui::Spacing();
  if (fit_button(tr("Close"), ImVec2(100, 0))) { g_javaPick.open = false; ImGui::CloseCurrentPopup(); }
  ImGui::EndPopup();
}

// ============================================================ glyphs (instance icons, toolbar icons)
constexpr int kInstIcons = 8;
int auto_icon(const Instance& i) {
  switch (i.loader) {
    case Loader::Fabric: return 1;
    case Loader::Forge: return 3;
    case Loader::NeoForge: return 6;
    case Loader::Quilt: return 2;
    default: return 0;
  }
}
int icon_of(const Instance& i) { return (i.icon >= 0 && i.icon < kInstIcons) ? i.icon : auto_icon(i); }

// c = centre, s = half-size. `hole` is the colour of cut-outs (the background behind the glyph).
void draw_inst_glyph(int idx, ImVec2 c, float s, ImU32 color, ImU32 hole) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  switch (idx) {
    case 0: {  // cube
      ImVec2 top[4] = {{c.x, c.y - s}, {c.x + 0.87f * s, c.y - 0.5f * s}, {c.x, c.y}, {c.x - 0.87f * s, c.y - 0.5f * s}};
      ImVec2 left[4] = {{c.x - 0.87f * s, c.y - 0.5f * s}, {c.x, c.y}, {c.x, c.y + s}, {c.x - 0.87f * s, c.y + 0.5f * s}};
      ImVec2 right[4] = {{c.x, c.y}, {c.x + 0.87f * s, c.y - 0.5f * s}, {c.x + 0.87f * s, c.y + 0.5f * s}, {c.x, c.y + s}};
      dl->AddConvexPolyFilled(top, 4, color);
      dl->AddConvexPolyFilled(left, 4, with_alpha(color, 0.62f));
      dl->AddConvexPolyFilled(right, 4, with_alpha(color, 0.36f));
      break;
    }
    case 1: {  // gem
      ImVec2 g[5] = {{c.x - 0.55f * s, c.y - 0.75f * s}, {c.x + 0.55f * s, c.y - 0.75f * s}, {c.x + 0.95f * s, c.y - 0.2f * s}, {c.x, c.y + 0.95f * s}, {c.x - 0.95f * s, c.y - 0.2f * s}};
      dl->AddConvexPolyFilled(g, 5, color);
      float t = std::max(1.f, s * 0.07f);
      dl->AddLine(ImVec2(c.x - 0.95f * s, c.y - 0.2f * s), ImVec2(c.x + 0.95f * s, c.y - 0.2f * s), hole, t);
      dl->AddLine(ImVec2(c.x - 0.55f * s, c.y - 0.75f * s), ImVec2(c.x - 0.28f * s, c.y - 0.2f * s), hole, t);
      dl->AddLine(ImVec2(c.x - 0.28f * s, c.y - 0.2f * s), ImVec2(c.x, c.y + 0.95f * s), hole, t);
      dl->AddLine(ImVec2(c.x + 0.55f * s, c.y - 0.75f * s), ImVec2(c.x + 0.28f * s, c.y - 0.2f * s), hole, t);
      dl->AddLine(ImVec2(c.x + 0.28f * s, c.y - 0.2f * s), ImVec2(c.x, c.y + 0.95f * s), hole, t);
      break;
    }
    case 2: {  // star
      ImVec2 outer[5], inner[5];
      for (int k = 0; k < 5; k++) {
        float a = -1.5707963f + k * 1.2566371f, b = a + 0.6283185f;
        outer[k] = ImVec2(c.x + std::cos(a) * s, c.y + std::sin(a) * s);
        inner[k] = ImVec2(c.x + std::cos(b) * s * 0.42f, c.y + std::sin(b) * s * 0.42f);
      }
      ImVec2 pent[5];
      for (int k = 0; k < 5; k++) pent[k] = inner[k];
      dl->AddConvexPolyFilled(pent, 5, color);
      for (int k = 0; k < 5; k++) dl->AddTriangleFilled(outer[k], inner[(k + 4) % 5], inner[k], color);
      break;
    }
    case 3:  // bolt
      dl->AddTriangleFilled(ImVec2(c.x + 0.25f * s, c.y - s), ImVec2(c.x - 0.65f * s, c.y + 0.15f * s), ImVec2(c.x + 0.1f * s, c.y + 0.15f * s), color);
      dl->AddTriangleFilled(ImVec2(c.x - 0.25f * s, c.y + s), ImVec2(c.x + 0.65f * s, c.y - 0.15f * s), ImVec2(c.x - 0.1f * s, c.y - 0.15f * s), color);
      break;
    case 4:  // heart
      dl->AddCircleFilled(ImVec2(c.x - 0.46f * s, c.y - 0.3f * s), 0.56f * s, color, 24);
      dl->AddCircleFilled(ImVec2(c.x + 0.46f * s, c.y - 0.3f * s), 0.56f * s, color, 24);
      dl->AddTriangleFilled(ImVec2(c.x - 0.98f * s, c.y - 0.02f * s), ImVec2(c.x + 0.98f * s, c.y - 0.02f * s), ImVec2(c.x, c.y + 0.98f * s), color);
      break;
    case 5:  // leaf
      dl->AddEllipseFilled(c, ImVec2(0.55f * s, 1.0f * s), color, 0.7f, 32);
      dl->AddLine(ImVec2(c.x - 0.55f * s, c.y + 0.75f * s), ImVec2(c.x + 0.4f * s, c.y - 0.65f * s), hole, std::max(1.f, s * 0.08f));
      break;
    case 6:  // flame
      dl->AddCircleFilled(ImVec2(c.x, c.y + 0.3f * s), 0.66f * s, color, 28);
      dl->AddTriangleFilled(ImVec2(c.x - 0.62f * s, c.y + 0.12f * s), ImVec2(c.x + 0.62f * s, c.y + 0.12f * s), ImVec2(c.x + 0.08f * s, c.y - 1.0f * s), color);
      dl->AddCircleFilled(ImVec2(c.x, c.y + 0.46f * s), 0.28f * s, hole, 20);
      break;
    default:  // 3x3 grid
      for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
          float x = c.x + (i - 1) * 0.68f * s, y = c.y + (j - 1) * 0.68f * s, h = 0.28f * s;
          dl->AddRectFilled(ImVec2(x - h, y - h), ImVec2(x + h, y + h), color, 1.5f);
        }
  }
}

void draw_tool_icon(int id, ImVec2 c, float s, ImU32 color) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  float t = std::max(1.5f, s * 0.17f);
  switch (id) {
    case 0:  // plus in rounded square
      dl->AddRect(ImVec2(c.x - s, c.y - s), ImVec2(c.x + s, c.y + s), color, s * 0.3f, 0, t);
      dl->AddLine(ImVec2(c.x - 0.5f * s, c.y), ImVec2(c.x + 0.5f * s, c.y), color, t);
      dl->AddLine(ImVec2(c.x, c.y - 0.5f * s), ImVec2(c.x, c.y + 0.5f * s), color, t);
      break;
    case 1:  // folder
      dl->AddRectFilled(ImVec2(c.x - s, c.y - 0.65f * s), ImVec2(c.x - 0.1f * s, c.y - 0.2f * s), color, 2.f, ImDrawFlags_RoundCornersTop);
      dl->AddRectFilled(ImVec2(c.x - s, c.y - 0.4f * s), ImVec2(c.x + s, c.y + 0.75f * s), color, 3.f);
      break;
    case 2: draw_icon(Page::Settings, c, s, color); break;
    case 3: draw_icon(Page::Console, c, s, color); break;
    case 4: draw_icon(Page::Skin, c, s, color); break;
    case 5: draw_icon(Page::Accounts, c, s, color); break;
    case 6:  // launch
      dl->AddTriangleFilled(ImVec2(c.x - 0.6f * s, c.y - 0.85f * s), ImVec2(c.x - 0.6f * s, c.y + 0.85f * s), ImVec2(c.x + 0.9f * s, c.y), color);
      break;
    case 7:  // kill
      dl->AddLine(ImVec2(c.x - 0.7f * s, c.y - 0.7f * s), ImVec2(c.x + 0.7f * s, c.y + 0.7f * s), color, t * 1.2f);
      dl->AddLine(ImVec2(c.x + 0.7f * s, c.y - 0.7f * s), ImVec2(c.x - 0.7f * s, c.y + 0.7f * s), color, t * 1.2f);
      break;
    case 8:  // edit (pencil)
      dl->AddLine(ImVec2(c.x - 0.75f * s, c.y + 0.75f * s), ImVec2(c.x + 0.55f * s, c.y - 0.55f * s), color, t * 1.8f);
      dl->AddTriangleFilled(ImVec2(c.x - 0.95f * s, c.y + 0.95f * s), ImVec2(c.x - 0.85f * s, c.y + 0.45f * s), ImVec2(c.x - 0.45f * s, c.y + 0.85f * s), color);
      break;
    case 9:  // group (stacked bars)
      for (int k = 0; k < 3; k++) dl->AddRectFilled(ImVec2(c.x - s, c.y - s + k * 0.72f * s), ImVec2(c.x + s, c.y - 0.5f * s + k * 0.72f * s), with_alpha(color, 1.f - k * 0.22f), 2.f);
      break;
    case 10:  // copy
      dl->AddRect(ImVec2(c.x - 0.2f * s, c.y - 0.2f * s), ImVec2(c.x + 0.9f * s, c.y + 0.9f * s), color, 2.f, 0, t);
      dl->AddRect(ImVec2(c.x - 0.9f * s, c.y - 0.9f * s), ImVec2(c.x + 0.2f * s, c.y + 0.2f * s), color, 2.f, 0, t);
      break;
    case 11:  // trash
      dl->AddRectFilled(ImVec2(c.x - 0.65f * s, c.y - 0.45f * s), ImVec2(c.x + 0.65f * s, c.y + 0.95f * s), color, 2.f);
      dl->AddLine(ImVec2(c.x - 0.95f * s, c.y - 0.6f * s), ImVec2(c.x + 0.95f * s, c.y - 0.6f * s), color, t);
      dl->AddLine(ImVec2(c.x - 0.3f * s, c.y - 0.85f * s), ImVec2(c.x + 0.3f * s, c.y - 0.85f * s), color, t);
      break;
    case 12:  // import (arrow into tray)
      dl->AddLine(ImVec2(c.x, c.y - s), ImVec2(c.x, c.y + 0.35f * s), color, t * 1.2f);
      dl->AddTriangleFilled(ImVec2(c.x - 0.6f * s, c.y - 0.1f * s), ImVec2(c.x + 0.6f * s, c.y - 0.1f * s), ImVec2(c.x, c.y + 0.6f * s), color);
      dl->AddLine(ImVec2(c.x - s, c.y + 0.95f * s), ImVec2(c.x + s, c.y + 0.95f * s), color, t);
      break;
    case 13:  // export (arrow out of tray)
      dl->AddLine(ImVec2(c.x, c.y + 0.3f * s), ImVec2(c.x, c.y - 0.6f * s), color, t * 1.2f);
      dl->AddTriangleFilled(ImVec2(c.x - 0.6f * s, c.y - 0.45f * s), ImVec2(c.x + 0.6f * s, c.y - 0.45f * s), ImVec2(c.x, c.y - s), color);
      dl->AddLine(ImVec2(c.x - s, c.y + 0.95f * s), ImVec2(c.x + s, c.y + 0.95f * s), color, t);
      break;
    case 14:  // sun
      dl->AddCircleFilled(c, 0.48f * s, color, 20);
      for (int k = 0; k < 8; k++) {
        float a = k * 0.7853982f;
        dl->AddLine(ImVec2(c.x + std::cos(a) * 0.75f * s, c.y + std::sin(a) * 0.75f * s), ImVec2(c.x + std::cos(a) * 1.0f * s, c.y + std::sin(a) * 1.0f * s), color, t);
      }
      break;
    case 16:  // magnifier
      dl->AddCircle(ImVec2(c.x - 0.15f * s, c.y - 0.15f * s), 0.65f * s, color, 24, t);
      dl->AddLine(ImVec2(c.x + 0.32f * s, c.y + 0.32f * s), ImVec2(c.x + 0.95f * s, c.y + 0.95f * s), color, t * 1.3f);
      break;
    case 15:  // moon (crescent cut with the toolbar colour)
      dl->AddCircleFilled(c, 0.85f * s, color, 28);
      dl->AddCircleFilled(ImVec2(c.x + 0.42f * s, c.y - 0.32f * s), 0.72f * s, col32(pal::side), 28);
      break;
    default: break;
  }
}

// ---------------- remote / jar icon textures ----------------
std::unordered_map<std::string, GLuint> g_iconTex;
std::set<std::string> g_iconFailed;
std::unordered_map<std::string, float> g_iconAspect;   // original width / height (screenshots)

void pump_icons() {
  for (auto& r : IconCache::get().take_ready(6)) {
    if (!r.ok || !r.img.valid()) { g_iconFailed.insert(r.key); continue; }
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, r.img.w, r.img.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, r.img.rgba.data());
    g_iconTex[r.key] = t;
    if (r.srcW > 0 && r.srcH > 0) g_iconAspect[r.key] = (float)r.srcW / (float)r.srcH;
  }
}

// Draws a loaded icon, or a neutral placeholder tile (first letter) while loading / when it has none.
void draw_icon_tile(const std::string& key, ImVec2 p, float size, const std::string& name) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  auto it = g_iconTex.find(key);
  float r = size * 0.18f;
  if (it != g_iconTex.end()) {
    dl->AddImageRounded((ImTextureID)(intptr_t)it->second, p, ImVec2(p.x + size, p.y + size), ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, r);
    return;
  }
  bool failed = g_iconFailed.count(key) > 0;
  dl->AddRectFilled(p, ImVec2(p.x + size, p.y + size), col32(pal::panel3), r);
  std::string g = first_glyph(name);
  ImFont* f = ImGui::GetFont();
  float fs = size * 0.46f;
  ImVec2 ts = f->CalcTextSizeA(fs, FLT_MAX, 0.f, g.c_str());
  dl->AddText(f, fs, ImVec2(p.x + (size - ts.x) * 0.5f, p.y + (size - ts.y) * 0.5f), col32(pal::dim, failed ? 0.55f : 0.9f), g.c_str());
}

std::string ellipsize(const std::string& s, float maxW) {
  if (ImGui::CalcTextSize(s.c_str()).x <= maxW) return s;
  std::string t = s;
  while (!t.empty()) {
    do { t.pop_back(); } while (!t.empty() && ((unsigned char)t.back() & 0xC0) == 0x80);  // drop a whole UTF-8 character
    if (ImGui::CalcTextSize((t + "...").c_str()).x <= maxW) return t + "...";
  }
  return "...";
}

// ============================================================ skin texture
GLuint g_skinTex = 0;
constexpr int kSkinW = 340, kSkinH = 420;
void upload_skin_texture(const std::vector<uint8_t>& px) {
  if (!g_skinTex) {
    glGenTextures(1, &g_skinTex);
    glBindTexture(GL_TEXTURE_2D, g_skinTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kSkinW, kSkinH, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
  } else {
    glBindTexture(GL_TEXTURE_2D, g_skinTex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kSkinW, kSkinH, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
  }
}

// ============================================================ pages
// ---------- instances ----------
struct NewInstanceState {
  bool open = false;
  std::string name;
  int mcIdx = 0;
  int loader = 0;
  int lvIdx = 0;
} g_new;

void draw_new_instance_popup() {
  if (g_new.open) { ImGui::OpenPopup(tr("New instance")); g_new.open = false; ensure_manifest(); }
  ImGui::SetNextWindowSizeConstraints(ImVec2(560, 0), ImVec2(560, FLT_MAX));
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (!ImGui::BeginPopupModal(tr("New instance"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;

  ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x);
  ImGui::TextDisabled("%s", tr("Set up a fresh Minecraft installation. You can add mods and change settings later."));
  ImGui::PopTextWrapPos();

  auto vers = filtered_versions();
  auto& gs = global_settings();

  section(tr("Name"));
  ImGui::SetNextItemWidth(-1);
  ImGui::InputTextWithHint("##name", tr("My modded world"), &g_new.name);
  ImGui::TextDisabled("%s", tr("Leave empty to name the instance after the Minecraft version."));

  section(tr("Game"));
  {
    std::lock_guard<std::mutex> l(g_manifest.m);
    if (g_manifest.loading) ImGui::TextDisabled("%s", tr("Loading versions..."));
    if (!g_manifest.err.empty()) draw_error_text(g_manifest.err);
  }
  if (g_new.mcIdx >= (int)vers.size()) g_new.mcIdx = 0;
  std::string mc = vers.empty() ? "" : vers[g_new.mcIdx].id;

  ImGui::TextDisabled("%s", tr("Minecraft version"));
  ImGui::SetNextItemWidth(-1);
  if (ImGui::BeginCombo("##mcver", mc.empty() ? tr("(none)") : mc.c_str())) {
    for (int i = 0; i < (int)vers.size(); i++)
      if (ImGui::Selectable(vers[i].id.c_str(), i == g_new.mcIdx)) { g_new.mcIdx = i; g_new.lvIdx = 0; }
    ImGui::EndCombo();
  }

  ImGui::Spacing();
  ImGui::TextDisabled("%s", tr("Mod loader"));
  const char* loaders[] = {"Vanilla", "Fabric", "Forge", "NeoForge", "Quilt"};
  const float loaderGap = 8.f;
  const float loaderW = (ImGui::GetContentRegionAvail().x - loaderGap * 4.f) / 5.f;
  for (int i = 0; i < 5; i++) {
    if (i) ImGui::SameLine(0, loaderGap);
    bool active = g_new.loader == i;
    ImVec2 bs(loaderW, 32.f);
    if (active ? accent_button(loaders[i], bs) : fit_button(loaders[i], bs)) {
      g_new.loader = i;
      g_new.lvIdx = 0;
    }
  }

  Loader L = (Loader)g_new.loader;
  std::string lv;
  bool canCreate = !mc.empty();
  if (L != Loader::Vanilla && !mc.empty()) {
    request_loader_versions(L, mc);
    std::lock_guard<std::mutex> l(g_loaderVers.m);
    if (g_loaderVers.loading) { ImGui::TextDisabled("%s", trs("Loading %s versions...", loader_label(L)).c_str()); canCreate = false; }
    else if (!g_loaderVers.err.empty()) { draw_error_text(g_loaderVers.err); canCreate = false; }
    else if (g_loaderVers.value.empty()) { ImGui::TextColored(col(pal::soft), "%s has no builds for Minecraft %s", loader_label(L), mc.c_str()); canCreate = false; }
    else {
      if (g_new.lvIdx >= (int)g_loaderVers.value.size()) g_new.lvIdx = 0;
      lv = g_loaderVers.value[g_new.lvIdx];
      ImGui::Spacing();
      ImGui::TextDisabled("%s", tr("Loader version"));
      ImGui::SetNextItemWidth(-1);
      if (ImGui::BeginCombo("##lvver", lv.c_str())) {
        for (int i = 0; i < (int)g_loaderVers.value.size(); i++)
          if (ImGui::Selectable(g_loaderVers.value[i].c_str(), i == g_new.lvIdx)) g_new.lvIdx = i;
        ImGui::EndCombo();
      }
    }
  }

  section(tr("Options"));
  if (ImGui::Checkbox(tr("Snapshots"), &gs.showSnapshots)) { g_settingsDirty = true; g_new.mcIdx = 0; }
  help(tr("Also list snapshot versions of the game."));
  ImGui::SameLine(0, 24.f);
  if (ImGui::Checkbox(tr("Old versions"), &gs.showOldVersions)) { g_settingsDirty = true; g_new.mcIdx = 0; }
  help(tr("Also list old alpha and beta versions."));

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  std::string summary = mc.empty() ? tr("No version selected") : ("Minecraft " + mc);
  if (L != Loader::Vanilla) {
    summary += "  ·  ";
    summary += loader_label(L);
    if (!lv.empty()) summary += " " + lv;
  }
  const float btnW = 120.f;
  ImGui::TextDisabled("%s", summary.c_str());
  float rightX = ImGui::GetContentRegionMax().x - (btnW * 2.f + 8.f);
  if (rightX > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(rightX);
  if (!canCreate) ImGui::BeginDisabled();
  if (accent_button(tr("Create"), ImVec2(btnW, 0))) {
    std::string id = instances().create(g_new.name.empty() ? mc : g_new.name, mc, L, lv);
    g_selInst = id;
    g_new = NewInstanceState();
    toast(tr("Instance created. Press Play to download and install it."));
    ImGui::CloseCurrentPopup();
  }
  if (!canCreate) ImGui::EndDisabled();
  ImGui::SameLine();
  if (ghost_button(tr("Cancel"), ImVec2(btnW, 0))) { g_new = NewInstanceState(); ImGui::CloseCurrentPopup(); }
  ImGui::EndPopup();
}

std::string g_deleteId;
bool g_wantDelete = false;
std::string g_instFilter;
std::string g_editId, g_groupBuf;
bool g_wantGroup = false, g_wantIcon = false;

void kill_instance(const std::string& id) {
  g_killed.insert(id);
  for (auto& s : g_sessions) if (s->instId == id && s->proc && !s->st->exited) s->proc->kill();
}

// Modpack discovery dialog (search Modrinth / CurseForge, install straight into a new instance).
struct PackVersionsShared {
  std::mutex m;
  std::vector<PackVersion> versions;
  std::string err;
  bool loading = true;
};
struct PackBrowseState {
  bool open = false, wantOpen = false;
  int source = 0, sort = 1, offset = 0;
  std::string query, mc;
  bool searched = false;
  Async<SearchResult> res;
  // version picker
  bool pickWant = false, pickOpen = false, showAll = false;
  ModHit pick;
  int sel = 0;
  std::shared_ptr<PackVersionsShared> sh;
} g_packs;
void draw_pack_browser();

// ---------- import from other launchers ----------
struct ExtState {
  bool open = false, scanned = false;
  std::vector<ExtCandidate> cands;
  std::vector<char> sel;
  bool worlds = true;
  std::string folder;
} g_ext;

void ext_scan() {
  g_ext.cands = detect_external(g_ext.folder.empty() ? fs::path() : fs::u8path(trim(g_ext.folder)));
  g_ext.sel.assign(g_ext.cands.size(), 1);
  g_ext.scanned = true;
}

int ext_selected_count() { int n = 0; for (char c : g_ext.sel) n += c ? 1 : 0; return n; }

// Creates the selected instances right away; their files are copied in the background.
void ext_import_selected() {
  auto done = std::make_shared<std::atomic<int>>(0);
  int total = ext_selected_count();
  ExtCopyOptions opt; opt.worlds = g_ext.worlds;
  for (size_t i = 0; i < g_ext.cands.size() && i < g_ext.sel.size(); i++) {
    if (!g_ext.sel[i]) continue;
    ExtCandidate c = g_ext.cands[i];
    std::string id = instances().create(c.name, c.mcVersion, c.loader, c.loaderVersion);
    Instance* inst = instances().find(id);
    if (!inst) continue;
    fs::path dest = inst->gameDir();
    g_selInst = id;
    ui_job("Import " + c.name, [c, dest, opt](Job& j) { copy_external(c, dest, opt, &j.prog); },
           [done, total, c](Job&) { if (++*done == total) toast(total == 1 ? trs("Imported \"%s\".", c.name) : trs("Imported %s instances.", std::to_string(total))); });
  }
}

void draw_ext_list(float listH) {
  if (!g_ext.scanned) ext_scan();
  if (g_ext.cands.empty()) {
    ImGui::TextDisabled("%s", tr("No instances from other launchers found. Choose a folder below (a .minecraft folder or a Prism/MultiMC instances folder)."));
  } else {
    ImGui::BeginChild("extlist", ImVec2(0, listH), ImGuiChildFlags_Borders);
    for (size_t i = 0; i < g_ext.cands.size(); i++) {
      auto& c = g_ext.cands[i];
      bool on = g_ext.sel[i] != 0;
      std::string label = c.name + "##ext" + std::to_string(i);
      if (ImGui::Checkbox(label.c_str(), &on)) g_ext.sel[i] = on;
      std::string info = c.source + "  ·  " + c.mcVersion;
      if (c.loader != Loader::Vanilla) info += "  ·  " + std::string(loader_label(c.loader)) + (c.loaderVersion.empty() ? "" : " " + c.loaderVersion);
      ImGui::Indent(30.f);
      ImGui::TextDisabled("%s", info.c_str());
      ImGui::Unindent(30.f);
      ImGui::Dummy(ImVec2(0, 4));
    }
    ImGui::EndChild();
    ImGui::Checkbox(tr("Copy worlds too"), &g_ext.worlds);
    help(tr("Worlds can be large. Mods, configs, resource packs, shaders, settings and the server list are always copied. The original files stay untouched."));
  }
  ImGui::SetNextItemWidth(300);
  ImGui::InputTextWithHint("##extfolder", tr("Other folder (optional)"), &g_ext.folder);
  ImGui::SameLine();
  if (ghost_button(tr("Scan"))) ext_scan();
}

void draw_ext_popup() {
  if (g_ext.open) { ImGui::OpenPopup(tr("Import from another launcher")); g_ext.open = false; g_ext.scanned = false; }
  ImGui::SetNextWindowSizeConstraints(ImVec2(620, 0), ImVec2(620, FLT_MAX));
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (!ImGui::BeginPopupModal(tr("Import from another launcher"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
  ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x);
  ImGui::TextDisabled("%s", tr("Bring instances over from TLauncher, the official launcher, Prism Launcher or MultiMC."));
  ImGui::PopTextWrapPos();
  ImGui::Spacing();
  draw_ext_list(220);
  ImGui::Spacing();
  const float bw = 120.f;
  float rx = ImGui::GetContentRegionMax().x - bw * 2 - 8;
  if (rx > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(rx);
  bool any = ext_selected_count() > 0;
  if (!any) ImGui::BeginDisabled();
  if (accent_button(tr("Import"), ImVec2(bw, 0))) { ext_import_selected(); ImGui::CloseCurrentPopup(); }
  if (!any) ImGui::EndDisabled();
  ImGui::SameLine();
  if (ghost_button(tr("Cancel"), ImVec2(bw, 0))) ImGui::CloseCurrentPopup();
  ImGui::EndPopup();
}

struct ImportState {
  bool open = false;
  std::string path;
} g_import;

// ---------- MultiMC-like widgets ----------
// Icon above a label; used for the main toolbar.
bool toolbar_button(const char* label, int toolIcon, Page pageIcon, bool usePage, bool active, float w = 82.f) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  ImVec2 p = ImGui::GetCursorScreenPos();
  float h = 62.f;
  w = std::max(w, ImGui::CalcTextSize(label).x + 22.f);
  ImGui::PushID(label);
  ImGui::InvisibleButton("tb", ImVec2(w, h));
  bool hov = ImGui::IsItemHovered(), clicked = ImGui::IsItemClicked();
  ImGuiID aid = ImGui::GetItemID();
  float hv = anim_to(aid, hov ? 1.f : 0.f), av = anim_to(aid + 1, active ? 1.f : 0.f);
  ImGui::PopID();
  if (hv > 0.f) dl->AddRectFilled(p + ImVec2(2, 2), p + ImVec2(w - 2, h - 2), col32(pal::panel2, hv), 5.f);
  if (av > 0.f) dl->AddRectFilled(p + ImVec2(2, 2), p + ImVec2(w - 2, h - 2), col32(pal::panel3, av), 5.f);
  ImU32 c = mix32(pal::mute, pal::accentHi, std::max(hv, av));
  p.y -= 1.5f * hv;
  ImVec2 ic(p.x + w * 0.5f, p.y + 22);
  if (usePage) draw_icon(pageIcon, ic, 10.f, c);
  else draw_tool_icon(toolIcon, ic, 10.f, c);
  ImVec2 ts = ImGui::CalcTextSize(label);
  dl->AddText(ImVec2(p.x + (w - ts.x) * 0.5f, p.y + 38), c, label);
  return clicked;
}

void draw_toolbar() {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  ImGui::SetCursorPos(ImVec2(8, 0));
  ImGui::SetCursorPosY(2);
  if (toolbar_button(tr("Instances"), 0, Page::Instances, true, g_page == Page::Instances || g_page == Page::Instance)) g_page = Page::Instances;
  ImGui::SameLine(0, 0);
  if (toolbar_button(tr("Add"), 0, Page::Instances, false, false, 70)) { g_page = Page::Instances; g_new.open = true; }
  ImGui::SameLine(0, 0);
  if (toolbar_button(tr("Import"), 12, Page::Instances, false, false, 70)) { g_page = Page::Instances; g_import.open = true; }
  ImGui::SameLine(0, 0);
  if (toolbar_button(tr("Modpacks"), 16, Page::Instances, false, false, 86)) { g_page = Page::Instances; g_packs.open = true; }
  ImGui::SameLine(0, 0);
  if (toolbar_button(tr("Folders"), 1, Page::Instances, false, false, 74)) open_folder(paths().instances());
  ImGui::SameLine(0, 0);
  ImVec2 sp = ImGui::GetCursorScreenPos();
  dl->AddLine(ImVec2(sp.x + 8, sp.y + 8), ImVec2(sp.x + 8, sp.y + 54), col32(pal::border));
  ImGui::SetCursorScreenPos(ImVec2(sp.x + 16, sp.y));
  if (toolbar_button(tr("Settings"), 2, Page::Settings, true, g_page == Page::Settings)) g_page = Page::Settings;
  ImGui::SameLine(0, 0);
  if (toolbar_button(tr("Console"), 3, Page::Console, true, g_page == Page::Console)) g_page = Page::Console;
  ImGui::SameLine(0, 0);
  if (toolbar_button(tr("Skins"), 4, Page::Skin, true, g_page == Page::Skin)) g_page = Page::Skin;
  ImGui::SameLine(0, 0);
  int running = 0;
  for (auto& s : g_sessions) if (!s->st->exited) running++;

  // account pill, right side
  float w = ImGui::GetWindowWidth();
  Account* shown = accounts().find(global_settings().selectedAccount);
  if (!shown && !accounts().all().empty()) shown = &accounts().all()[0];
  std::string label = shown ? shown->name : tr("No account");
  float tw = ImGui::CalcTextSize(label.c_str()).x;
  float pw = tw + 62, ph = 40;
  ImVec2 pp(ImGui::GetWindowPos().x + w - pw - 12, ImGui::GetWindowPos().y + 11);
  {
    bool light = find_theme(global_settings().theme).light;
    ImVec2 tp(pp.x - 46, pp.y + 2);
    ImGui::SetCursorScreenPos(tp);
    ImGui::InvisibleButton("themebtn", ImVec2(36, 36));
    float thv = anim_hover(ImGui::IsItemHovered());
    if (ImGui::IsItemHovered()) ImGui::SetTooltip(tr("%s"), light ? "Switch to dark theme" : "Switch to light theme");
    if (ImGui::IsItemClicked()) { global_settings().theme = light ? "dark" : "light"; global_settings().save(); }
    if (thv > 0.f) dl->AddRectFilled(tp, tp + ImVec2(36, 36), col32(pal::panel2, thv), 5.f);
    draw_tool_icon(light ? 15 : 14, ImVec2(tp.x + 18, tp.y + 18 - thv), 8.5f, mix32(pal::mute, pal::accentHi, thv));
  }
  ImGui::SetCursorScreenPos(pp);
  ImGui::InvisibleButton("acct", ImVec2(pw, ph));
  bool hov = ImGui::IsItemHovered();
  if (ImGui::IsItemClicked()) g_page = Page::Accounts;
  bool act = g_page == Page::Accounts;
  dl->AddRectFilled(pp, pp + ImVec2(pw, ph), col32(act ? pal::panel3 : hov ? pal::panel2 : pal::panel), 5.f);
  dl->AddRect(pp, pp + ImVec2(pw, ph), col32(pal::border), 5.f);
  draw_avatar(ImVec2(pp.x + 22, pp.y + ph * 0.5f), 12, label, shown ? avatar_color(shown->name) : pal::disabled, true);
  dl->AddText(ImVec2(pp.x + 42, pp.y + (ph - ImGui::GetFontSize()) * 0.5f - (shown ? 7 : 0)), col32(pal::text), label.c_str());
  if (shown) dl->AddText(ImGui::GetFont(), ImGui::GetStyle().FontSizeBase * 0.78f, ImVec2(pp.x + 42, pp.y + ph * 0.5f + 3), col32(pal::dim), shown->is_ms() ? "Microsoft" : shown->is_ely() ? "Ely.by" : tr("Offline"));
  if (running) {
    std::string t = std::to_string(running) + (running == 1 ? " running" : " running");
    float rw = ImGui::CalcTextSize(t.c_str()).x;
    dl->AddCircleFilled(ImVec2(pp.x - 46 - rw - 24, pp.y + ph * 0.5f), 4.f, col32(pal::accentHi));
    dl->AddText(ImVec2(pp.x - 46 - rw - 14, pp.y + (ph - ImGui::GetFontSize()) * 0.5f), col32(pal::text), t.c_str());
  }
  dl->AddLine(ImVec2(ImGui::GetWindowPos().x, ImGui::GetWindowPos().y + ImGui::GetWindowHeight() - 1),
              ImVec2(ImGui::GetWindowPos().x + w, ImGui::GetWindowPos().y + ImGui::GetWindowHeight() - 1), col32(pal::border));
}

// Full-width button in the actions column: glyph + label.
bool action_button(const char* label, int toolIcon, bool enabled = true) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  ImVec2 p = ImGui::GetCursorScreenPos();
  float w = ImGui::GetContentRegionAvail().x, h = 32;
  ImGui::PushID(label);
  ImGui::InvisibleButton("ab", ImVec2(w, h));
  bool hov = ImGui::IsItemHovered() && enabled, clicked = ImGui::IsItemClicked() && enabled;
  float hv = anim_hover(hov);
  ImGui::PopID();
  if (hv > 0.f) dl->AddRectFilled(p, p + ImVec2(w, h), col32(pal::panel3, hv), 4.f);
  ImU32 c = enabled ? mix32(pal::text, pal::accentHi, hv) : col32(pal::disabled);
  draw_tool_icon(toolIcon, ImVec2(p.x + 20 + 2 * hv, p.y + h * 0.5f), 7.5f, c);
  dl->AddText(ImVec2(p.x + 40 + 2 * hv, p.y + (h - ImGui::GetFontSize()) * 0.5f), c, label);
  return clicked;
}

void instance_context_menu(Instance& i) {
  bool running = instance_running(i.id);
  if (ImGui::MenuItem(running ? "Kill" : "Launch")) { if (running) kill_instance(i.id); else launch_instance(i.id); }
  if (ImGui::MenuItem(tr("Edit instance..."))) { g_page = Page::Instance; g_instTab = InstTab::Mods; }
  if (ImGui::MenuItem(tr("Change group..."))) { g_editId = i.id; g_groupBuf = i.group; g_wantGroup = true; }
  if (ImGui::MenuItem(tr("Change icon..."))) { g_editId = i.id; g_wantIcon = true; }
  if (ImGui::MenuItem(tr("Instance folder"))) open_folder(i.dir());
  if (ImGui::MenuItem(tr("Copy instance"))) { std::string id = instances().duplicate(i.id); if (!id.empty()) g_selInst = id; }
  if (ImGui::MenuItem(tr("Create desktop shortcut"))) {
    std::string err, p = create_desktop_shortcut(i.id, i.name, &err);
    toast(p.empty() ? tr("Could not create the shortcut: ") + err : tr("Shortcut created: ") + p);
  }
  if (ImGui::MenuItem(tr("Copy shortcut command"))) {
    ImGui::SetClipboardText(("\"" + (appimage_path().empty() ? self_exe() : appimage_path()).u8string() + "\" --launch " + i.id).c_str());
    toast(tr("Copied. Use it as the target of a desktop shortcut to start this instance without the launcher window."));
  }
  ImGui::Separator();
  if (ImGui::MenuItem(tr("Delete..."))) { g_deleteId = i.id; g_wantDelete = true; }
}

void draw_instance_tile(Instance& i, float w, float h) {
  ImGui::PushID(i.id.c_str());
  ImVec2 p = ImGui::GetCursorScreenPos();
  ImGui::InvisibleButton("tile", ImVec2(w, h));
  bool hov = ImGui::IsItemHovered();
  float hv = anim_hover(hov);
  float sv = anim_to(ImGui::GetItemID() + 1, g_selInst == i.id ? 1.f : 0.f);
  if (ImGui::IsItemClicked()) g_selInst = i.id;
  bool running = instance_running(i.id);
  if (hov && ImGui::IsMouseDoubleClicked(0) && !running) launch_instance(i.id);
  if (ImGui::BeginPopupContextItem("ctx")) {
    g_selInst = i.id;
    instance_context_menu(i);
    ImGui::EndPopup();
  }
  bool sel = g_selInst == i.id;
  ImDrawList* dl = ImGui::GetWindowDrawList();
  (void)sel;
  uint32_t bgc = pal::lerp(pal::lerp(pal::bg, pal::panel2, hv), pal::panel3, sv);
  if (hv > 0.f) dl->AddRectFilled(p, p + ImVec2(w, h), col32(pal::panel2, hv), 6.f);
  if (sv > 0.f) {
    dl->AddRectFilled(p, p + ImVec2(w, h), col32(pal::panel3, sv), 6.f);
    dl->AddRect(p, p + ImVec2(w, h), col32(pal::mid, sv), 6.f);
  }
  draw_inst_glyph(icon_of(i), ImVec2(p.x + w * 0.5f, p.y + 36 - 2.5f * hv), 22.f, mix32(pal::soft, pal::accentHi, running ? 1.f : hv * 0.6f), col32(bgc));
  if (running) dl->AddCircleFilled(ImVec2(p.x + w - 14, p.y + 14), 4.f, col32(pal::accentHi));
  std::string nm = ellipsize(i.name, w - 12);
  ImVec2 ts = ImGui::CalcTextSize(nm.c_str());
  dl->AddText(ImVec2(p.x + (w - ts.x) * 0.5f, p.y + 66), col32(pal::text), nm.c_str());
  ImFont* f = ImGui::GetFont();
  float fs = ImGui::GetStyle().FontSizeBase * 0.82f;
  std::string sub = i.mcVersion + (i.loader == Loader::Vanilla ? "" : " " + std::string(loader_label(i.loader)));
  ImVec2 ss = f->CalcTextSizeA(fs, FLT_MAX, 0, sub.c_str());
  if (ss.x > w - 8) { sub = i.mcVersion; ss = f->CalcTextSizeA(fs, FLT_MAX, 0, sub.c_str()); }
  dl->AddText(f, fs, ImVec2(p.x + (w - ss.x) * 0.5f, p.y + 66 + ImGui::GetFontSize() + 1), col32(pal::dim), sub.c_str());
  ImGui::PopID();
}

void draw_group_header(const std::string& name) {
  ImGui::Dummy(ImVec2(0, 2));
  ImVec2 p = ImGui::GetCursorScreenPos();
  float w = ImGui::GetContentRegionAvail().x;
  ImDrawList* dl = ImGui::GetWindowDrawList();
  ImVec2 ts = ImGui::CalcTextSize(name.c_str());
  dl->AddText(p, col32(pal::dim), name.c_str());
  dl->AddLine(ImVec2(p.x + ts.x + 10, p.y + ts.y * 0.5f), ImVec2(p.x + w, p.y + ts.y * 0.5f), col32(pal::border));
  ImGui::Dummy(ImVec2(0, ts.y + 4));
}

void draw_instance_grid() {
  const float tw = 118.f, th = 102.f, gap = 6.f;
  std::map<std::string, std::vector<Instance*>> groups;
  std::string lf = lower(g_instFilter);
  for (auto& i : instances().all()) {
    if (!lf.empty() && lower(i.name).find(lf) == std::string::npos) continue;
    groups[i.group].push_back(&i);
  }
  if (groups.empty()) { ImGui::TextDisabled(tr("Nothing matches \"%s\""), g_instFilter.c_str()); return; }
  float avail = ImGui::GetContentRegionAvail().x;
  int cols = std::max(1, (int)((avail + gap) / (tw + gap)));
  bool header = groups.size() > 1 || !groups.begin()->first.empty();
  for (auto& [g, list] : groups) {
    if (header) draw_group_header(g.empty() ? "Ungrouped" : g);
    int n = 0;
    for (Instance* i : list) {
      if (n % cols != 0) ImGui::SameLine(0, gap);
      draw_instance_tile(*i, tw, th);
      n++;
    }
    ImGui::Dummy(ImVec2(0, 8));
  }
}

void skin_dropped(const std::string& path);   // defined with the skin page

void on_drop_impl(int count, const char** ps) {
  if (g_page == Page::Skin) {
    for (int i = 0; i < count; i++) {
      std::string f = ps[i];
      if (ends_with(lower(f), ".png")) { skin_dropped(f); return; }
    }
  }
  // .jar files dropped while an instance is open go straight into its mods folder
  if (g_page == Page::Instance) {
    if (Instance* inst = instances().find(g_selInst)) {
      int added = 0;
      for (int i = 0; i < count; i++) {
        fs::path src = fs::u8path(ps[i]);
        std::string name = src.filename().u8string();
        if (!ends_with(lower(name), ".jar") || !safe_mod_filename(name)) continue;
        std::error_code ec;
        fs::create_directories(inst->modsDir(), ec);
        fs::copy_file(src, inst->modsDir() / fs::u8path(name), fs::copy_options::overwrite_existing, ec);
        if (!ec) added++;
        else launcher_log().push("[mods] could not copy " + name + ": " + ec.message());
      }
      if (added) { toast(trs("Added %s mod file(s) to %s", std::to_string(added), inst->name)); g_instTab = InstTab::Mods; return; }
    }
  }
  for (int i = 0; i < count; i++) {
    std::string f = ps[i];
    if (ends_with(lower(f), ".mrpack") || ends_with(lower(f), ".zip")) { g_import.path = f; g_import.open = true; g_page = Page::Instances; return; }
  }
  toast(tr("Drop a modpack (.mrpack or CurseForge .zip) to import it, or open an instance and drop .jar mods onto it."));
}

void draw_import_popup() {
  if (g_import.open) { ImGui::OpenPopup(tr("Import modpack")); g_import.open = false; }
  ImGui::SetNextWindowSizeConstraints(ImVec2(560, 0), ImVec2(560, FLT_MAX));
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (!ImGui::BeginPopupModal(tr("Import modpack"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;

  ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x);
  ImGui::TextDisabled("%s", tr("Import a Modrinth (.mrpack) or CurseForge (.zip) modpack as a new instance. You can also drop the file onto this window."));
  ImGui::PopTextWrapPos();

  section(tr("Modpack file"));
  ImGui::SetNextItemWidth(-1);
  ImGui::InputTextWithHint("##mrp", tr("/path/to/pack.mrpack or pack.zip"), &g_import.path);

  std::string path = trim(g_import.path);
  bool hasPath = !path.empty();
  bool exists = false, rightType = false;
  std::string fileName;
  if (hasPath) {
    try {
      fs::path p = fs::u8path(path);
      std::error_code ec;
      exists = fs::exists(p, ec);
      { std::string x = lower(p.extension().u8string()); rightType = x == ".mrpack" || x == ".zip"; }
      fileName = p.filename().u8string();
    } catch (...) {
      exists = false;
      rightType = false;
    }
  }
  bool ok = hasPath && exists && rightType;
  if (hasPath && !exists) ImGui::TextColored(col(pal::soft), "%s", tr("File not found."));
  else if (hasPath && !rightType) ImGui::TextColored(col(pal::soft), "%s", tr("Choose a .mrpack or .zip modpack file."));
  else if (ok) ImGui::TextDisabled("%s", trs("Ready to import %s", fileName).c_str());
  else ImGui::TextDisabled("%s", tr("Drop a modpack file here or paste its path."));

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  if (ghost_button(tr("From another launcher..."))) { g_ext.open = true; g_import = ImportState(); ImGui::CloseCurrentPopup(); }
  ImGui::Spacing();
  const float btnW = 120.f;
  ImGui::TextDisabled("%s", hasPath ? fileName.c_str() : tr("No file selected"));
  float rightX = ImGui::GetContentRegionMax().x - (btnW * 2.f + 8.f);
  if (rightX > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(rightX);
  if (!ok) ImGui::BeginDisabled();
  if (accent_button(tr("Import"), ImVec2(btnW, 0))) {
    fs::path pack = fs::u8path(path);
    auto result = std::make_shared<Instance>();
    std::string cfKey = global_settings().curseforgeKey;
    ui_job("Import modpack", [pack, result, cfKey](Job& j) {
      std::string err;
      if (!import_modpack(pack, cfKey, &j.prog, *result, &err)) throw std::runtime_error(err);
    }, [result](Job&) {
      instances().adopt(*result);
      g_selInst = result->id;
      toast(trs("Imported \"%s\".", result->name));
    });
    g_import = ImportState();
    ImGui::CloseCurrentPopup();
  }
  if (!ok) ImGui::EndDisabled();
  ImGui::SameLine();
  if (ghost_button(tr("Cancel"), ImVec2(btnW, 0))) { g_import = ImportState(); ImGui::CloseCurrentPopup(); }
  ImGui::EndPopup();
}

void draw_instance_popups() {
  draw_import_popup();
  draw_pack_browser();
  if (g_wantDelete) { ImGui::OpenPopup(tr("Delete instance?")); g_wantDelete = false; }
  if (ImGui::BeginPopupModal(tr("Delete instance?"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    Instance* d = instances().find(g_deleteId);
    ImGui::Text(tr("Delete \"%s\" including all worlds and mods?"), d ? d->name.c_str() : "?");
    ImGui::TextDisabled("%s", tr("This cannot be undone."));
    ImGui::Spacing();
    if (danger_button(tr("Delete"), ImVec2(120, 0))) {
      if (d && instance_running(d->id)) toast(tr("Stop the game first."));
      else if (d) { instances().remove(g_deleteId); g_selInst.clear(); }
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ghost_button(tr("Cancel"), ImVec2(120, 0))) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
  }
  if (g_wantGroup) { ImGui::OpenPopup(tr("Change group")); g_wantGroup = false; }
  if (ImGui::BeginPopupModal(tr("Change group"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    Instance* e = instances().find(g_editId);
    ImGui::TextDisabled("%s", tr("Instances with the same group name are shown together. Empty = no group."));
    ImGui::SetNextItemWidth(320);
    bool enter = ImGui::InputText("##grp", &g_groupBuf, ImGuiInputTextFlags_EnterReturnsTrue);
    std::set<std::string> known;
    for (auto& i : instances().all()) if (!i.group.empty()) known.insert(i.group);
    for (auto& k : known) if (ImGui::SmallButton(k.c_str())) g_groupBuf = k;
    ImGui::Spacing();
    if (accent_button(tr("OK"), ImVec2(120, 0)) || enter) {
      if (e) { e->group = trim(g_groupBuf); e->save(); }
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ghost_button(tr("Cancel"), ImVec2(120, 0))) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
  }
  if (g_wantIcon) { ImGui::OpenPopup(tr("Change icon")); g_wantIcon = false; }
  if (ImGui::BeginPopupModal(tr("Change icon"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    Instance* e = instances().find(g_editId);
    for (int k = -1; k < kInstIcons; k++) {
      if (k >= 0) ImGui::SameLine();
      ImGui::PushID(k);
      ImVec2 p = ImGui::GetCursorScreenPos();
      ImGui::InvisibleButton("ic", ImVec2(54, 54));
      bool hov = ImGui::IsItemHovered();
      bool cur = e && e->icon == k;
      if (ImGui::IsItemClicked() && e) { e->icon = k; e->save(); ImGui::CloseCurrentPopup(); }
      ImDrawList* dl = ImGui::GetWindowDrawList();
      uint32_t bgc = hov ? pal::panel3 : pal::panel;
      dl->AddRectFilled(p, p + ImVec2(54, 54), col32(bgc), 6.f);
      if (cur) dl->AddRect(p, p + ImVec2(54, 54), col32(pal::strong), 6.f, 0, 1.5f);
      if (k < 0 && e) {
        draw_inst_glyph(auto_icon(*e), ImVec2(p.x + 27, p.y + 24), 15.f, col32(pal::glyph90), col32(bgc));
        ImVec2 ts = ImGui::CalcTextSize("auto");
        dl->AddText(ImVec2(p.x + (54 - ts.x) * 0.5f, p.y + 38), col32(pal::dim), "auto");
      } else if (k >= 0) draw_inst_glyph(k, ImVec2(p.x + 27, p.y + 27), 18.f, col32(pal::glyphBright), col32(bgc));
      ImGui::PopID();
    }
    ImGui::Spacing();
    if (ghost_button(tr("Close"), ImVec2(120, 0))) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
  }
}

void draw_instances_page() {
  draw_instance_popups();
  const float actW = 206.f;
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14, 12));
  ImGui::BeginChild("ilist", ImVec2(-actW, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
  ImGui::PopStyleVar();
  if (instances().all().empty()) {
    float w = ImGui::GetContentRegionAvail().x;
    ImGui::Dummy(ImVec2(0, 90));
    ImVec2 p = ImGui::GetCursorScreenPos();
    draw_inst_glyph(0, ImVec2(p.x + w * 0.5f, p.y + 30), 30.f, col32(pal::faint), col32(pal::bg));
    ImGui::Dummy(ImVec2(0, 78));
    const char* t1 = tr("No instances yet");
    ImGui::SetCursorPosX((ImGui::GetWindowWidth() - ImGui::CalcTextSize(t1).x) * 0.5f);
    ImGui::TextUnformatted(t1);
    const char* t2 = tr("An instance is a separate Minecraft setup with its own version, loader, mods and worlds.");
    ImGui::SetCursorPosX(std::max(8.f, (ImGui::GetWindowWidth() - ImGui::CalcTextSize(t2).x) * 0.5f));
    ImGui::TextDisabled(tr("%s"), t2);
    ImGui::Dummy(ImVec2(0, 8));
    ImGui::SetCursorPosX((ImGui::GetWindowWidth() - 170) * 0.5f);
    if (accent_button(tr("Add your first instance"), ImVec2(170, 34))) g_new.open = true;
  } else {
    ImGui::SetNextItemWidth(230);
    ImGui::InputTextWithHint("##search", tr("Search instances"), &g_instFilter);
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled(tr("%zu instances"), instances().all().size());
    ImGui::Dummy(ImVec2(0, 4));
    ImGui::BeginChild("grid", ImVec2(0, 0), 0, ImGuiWindowFlags_NoBackground);
    draw_instance_grid();
    ImGui::EndChild();
  }
  ImGui::EndChild();
  ImGui::SameLine(0, 0);

  ImGui::PushStyleColor(ImGuiCol_ChildBg, col(pal::side));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10, 12));
  ImGui::BeginChild("iact", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_Borders);
  ImGui::PopStyleVar();
  ImGui::PopStyleColor();
  Instance* sel = instances().find(g_selInst);
  if (sel) {
    bool running = instance_running(sel->id);
    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.12f);
    ImGui::TextUnformatted(ellipsize(sel->name, actW - 28).c_str());
    ImGui::PopFont();
    std::string sub = sel->mcVersion + (sel->loader == Loader::Vanilla ? "" : "  " + std::string(loader_label(sel->loader)) + " " + sel->loaderVersion);
    ImGui::TextDisabled(tr("%s"), ellipsize(sub, actW - 28).c_str());
    ImGui::TextDisabled(tr("%s"), sel->playTimeSec ? ("Played " + fmt_time(sel->playTimeSec)).c_str() : "Never played");
    ImGui::Dummy(ImVec2(0, 8));
  } else {
    ImGui::TextDisabled("%s", tr("Select an instance"));
    ImGui::Dummy(ImVec2(0, 8));
  }
  bool has = sel != nullptr;
  bool running = has && instance_running(sel->id);
  ImGui::Dummy(ImVec2(0, 2));
  if (action_button(tr("Launch"), 6, has && !running)) launch_instance(sel->id);
  if (action_button(tr("Kill"), 7, has && running)) kill_instance(sel->id);
  ImGui::Dummy(ImVec2(0, 6));
  if (action_button(tr("Edit instance"), 8, has)) { g_page = Page::Instance; g_instTab = InstTab::Mods; }
  if (action_button(tr("Change group"), 9, has)) { g_editId = sel->id; g_groupBuf = sel->group; g_wantGroup = true; }
  if (action_button(tr("Change icon"), 0, has)) { g_editId = sel->id; g_wantIcon = true; }
  if (action_button(tr("Instance folder"), 1, has)) open_folder(sel->dir());
  ImGui::Dummy(ImVec2(0, 6));
  if (action_button(tr("Export (.mrpack)"), 13, has)) {
    Instance copy = *sel;
    fs::path out = paths().root / "exports" / (copy.id + ".mrpack");
    ui_job("Export " + copy.name, [copy, out](Job& j) {
      std::string err;
      if (!export_mrpack(copy, out, &j.prog, &err)) throw std::runtime_error(err);
    }, [out](Job&) { toast(trs("Exported to %s", out.string())); open_folder(out.parent_path()); });
  }
  if (action_button(tr("Copy instance"), 10, has)) { std::string id = instances().duplicate(sel->id); if (!id.empty()) g_selInst = id; }
  if (action_button(tr("Delete"), 11, has)) { g_deleteId = sel->id; g_wantDelete = true; }
  ImGui::EndChild();
}

// ---------- instance view: mods ----------
std::vector<ModUpdate> g_updates;   // UI thread only
std::string g_updatesFor;
bool g_updatesChecked = false, g_rescanMods = false;

void draw_installed_mods(Instance& inst) {
  static std::vector<InstalledMod> cache;
  static std::string cacheFor;
  static double lastScan = -10;
  if (cacheFor != inst.id || ImGui::GetTime() - lastScan > 2.0) {
    cache = list_installed_mods(inst);
    cacheFor = inst.id;
    lastScan = ImGui::GetTime();
  }
  if (g_rescanMods) { lastScan = -10; g_rescanMods = false; }
  if (g_updatesFor != inst.id) { g_updates.clear(); g_updatesFor = inst.id; g_updatesChecked = false; }
  if (fit_button(tr("Open mods folder"))) open_folder(inst.modsDir());
  ImGui::SameLine();
  if (fit_button(tr("Check for updates"))) {
    Instance copy = inst;
    auto res = std::make_shared<std::vector<ModUpdate>>();
    std::string forId = inst.id;
    std::string cfKey = global_settings().curseforgeKey;
    ui_job("Check mod updates", [copy, res, cfKey](Job&) {
      *res = check_mod_updates(copy);
      auto cf = check_curseforge_updates(copy, cfKey);
      res->insert(res->end(), cf.begin(), cf.end());
    }, [res, forId](Job&) {
      if (g_updatesFor == forId) { g_updates = *res; g_updatesChecked = true; }
      toast(res->empty() ? std::string(tr("All mods are up to date.")) : std::to_string(res->size()) + " " + tr("update(s) available."));
    });
  }
  if (!g_updates.empty()) {
    ImGui::SameLine();
    if (accent_button(("Update all (" + std::to_string(g_updates.size()) + ")").c_str())) {
      Instance copy = inst;
      auto list = g_updates;
      ui_job("Update mods", [copy, list](Job& j) {
        std::string firstErr;
        int n = 0;
        for (auto& u : list) {
          std::string err;
          if (apply_mod_update(copy, u, &j.prog, &err)) n++;
          else if (firstErr.empty()) firstErr = u.file + ": " + err;
          j.prog.frac = (float)(n) / (float)list.size();
        }
        launcher_log().push("[mods] updated " + std::to_string(n) + " of " + std::to_string(list.size()) + " mods");
        if (!firstErr.empty()) throw std::runtime_error(firstErr);
      }, [](Job&) { g_updates.clear(); g_rescanMods = true; toast(tr("Mods updated.")); });
    }
  }
  ImGui::SameLine();
  ImGui::TextDisabled(tr("%zu mods%s"), cache.size(), g_updatesChecked && g_updates.empty() ? "  -  up to date" : "");
  if (inst.loader == Loader::Vanilla) {
    ImGui::TextColored(col(pal::soft), "%s", tr("This is a vanilla instance: mods only load with Fabric, Quilt, Forge or NeoForge."));
  }
  static std::string modFilter;
  std::vector<int> shown;
  {
    if (!cache.empty()) {
      ImGui::SetNextItemWidth(260);
      ImGui::InputTextWithHint("##modfilter", tr("Search installed mods"), &modFilter);
    }
    std::string q = lower(trim(modFilter));
    for (int i = 0; i < (int)cache.size(); i++)
      if (installed_mod_matches(cache[i], q)) shown.push_back(i);
    if (!q.empty() && shown.empty()) ImGui::TextDisabled(tr("Nothing matches \"%s\""), modFilter.c_str());
  }
  if (!shown.empty() && ImGui::BeginTable("mods", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY)) {
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(tr("On"), ImGuiTableColumnFlags_WidthFixed, 34);
    ImGui::TableSetupColumn(tr("Name"), ImGuiTableColumnFlags_WidthStretch, 3);
    ImGui::TableSetupColumn(tr("Version"), ImGuiTableColumnFlags_WidthStretch, 1.5f);
    ImGui::TableSetupColumn(tr("Source"), ImGuiTableColumnFlags_WidthFixed, 90);
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 210);
    ImGui::TableHeadersRow();
    ImGuiListClipper clip;
    clip.Begin((int)shown.size(), 44.f);
    while (clip.Step()) {
      for (int ri = clip.DisplayStart; ri < clip.DisplayEnd; ri++) {
        auto& m = cache[shown[ri]];
        ImGui::PushID(m.file.c_str());
        ImGui::TableNextRow(0, 44.f);
        ImGui::TableNextColumn();
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 5);
        bool en = m.enabled;
        if (ImGui::Checkbox("##en", &en)) { set_mod_enabled(inst, m.file, en); lastScan = -10; }
        ImGui::TableNextColumn();
        {
          std::string key = IconCache::get().request_jar(inst.modsDir() / m.file);
          ImVec2 ip = ImGui::GetCursorScreenPos();
          draw_icon_tile(key, ip, 30.f, m.name);
          ImGui::SetCursorScreenPos(ImVec2(ip.x + 40, ip.y + 6));
          ImGui::TextUnformatted(m.name.c_str());
          if (ImGui::IsItemHovered()) ImGui::SetTooltip(tr("%s"), m.file.c_str());
        }
        ImGui::TableNextColumn(); ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 5); ImGui::TextUnformatted(m.version.c_str());
        ImGui::TableNextColumn(); ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 5); ImGui::TextUnformatted(m.source.c_str());
        ImGui::TableNextColumn();
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4);
        for (auto& up : g_updates) {
          if (up.file != m.file) continue;
          if (ImGui::SmallButton(("Update " + up.versionName).c_str())) {
            Instance copy = inst;
            ModUpdate one = up;
            ui_job("Update " + m.name, [copy, one](Job& j) {
              std::string err;
              if (!apply_mod_update(copy, one, &j.prog, &err)) throw std::runtime_error(err);
            }, [one](Job&) {
              g_updates.erase(std::remove_if(g_updates.begin(), g_updates.end(), [&](const ModUpdate& x) { return x.file == one.file; }), g_updates.end());
              g_rescanMods = true;
              toast(trs("Updated to %s", one.versionName));
            });
          }
          ImGui::SameLine();
          break;
        }
        ImGui::PushStyleColor(ImGuiCol_Text, col(pal::soft));
        if (ImGui::SmallButton(tr("Delete"))) { delete_mod(inst, m.file); lastScan = -10; }
        ImGui::PopStyleColor();
        ImGui::PopID();
      }
    }
    ImGui::EndTable();
  }
  if (cache.empty()) {
    ImGui::Dummy(ImVec2(0, 16));
    ImGui::TextDisabled("%s", tr("No mods installed. Open the \"Browse mods\" tab to find some, or drop .jar files into the mods folder."));
  }
}

// ---------- instance view: mod browser ----------
// ---------- "choose a version" dialog ----------
// Project ids installed through the launcher, cached briefly so the "Installed" badge can be shown per row.
std::set<std::string> g_installedIds;
std::string g_installedIdsFor;
int g_installedIdsType = -1;
double g_installedIdsAt = -10;
bool g_installedIdsDirty = true;

struct VerShared {
  std::mutex m;
  std::vector<ModVersion> versions;
  std::map<std::string, std::string> titles;   // dependency project id -> name
  std::set<std::string> asked;                 // dependency ids already requested
  bool loading = true;
  std::string err;
};
struct VerDialog {
  bool open = false, wantOpen = false;
  std::shared_ptr<VerShared> sh;
  Instance inst;
  ModSource src = ModSource::Modrinth;
  ContentType ct = ContentType::Mod;
  std::string id, title, key;
  std::set<std::string> have;
  int sel = 0;
  bool deps = true, showAll = false;
} g_ver;

void open_versions(const Instance& inst, ModSource src, ContentType ct, const std::string& id, const std::string& title) {
  g_ver = VerDialog();
  g_ver.wantOpen = true;
  g_ver.inst = inst; g_ver.src = src; g_ver.ct = ct; g_ver.id = id; g_ver.title = title;
  g_ver.key = global_settings().curseforgeKey;
  g_ver.deps = true;
  g_ver.have = installed_project_ids(inst);
  g_ver.sh = std::make_shared<VerShared>();
  auto sh = g_ver.sh; Instance copy = inst; std::string key = g_ver.key;
  std::thread([=] {
    std::vector<ModVersion> v; std::string err;
    try { v = list_mod_versions(copy, src, id, key, ct); } catch (const std::exception& e) { err = e.what(); }
    std::lock_guard<std::mutex> l(sh->m);
    sh->versions = v; sh->err = err; sh->loading = false;
  }).detach();
}

void draw_versions_dialog() {
  if (g_ver.wantOpen) { ImGui::OpenPopup(tr("Choose version")); g_ver.wantOpen = false; g_ver.open = true; }
  if (!g_ver.open) return;
  // Fixed size and position: the dialog must not jump or grow when the version list arrives.
  ImVec2 vp = ImGui::GetMainViewport()->Size;
  ImGui::SetNextWindowSize(ImVec2(std::min(700.f, vp.x - 40.f), std::min(580.f, vp.y - 40.f)), ImGuiCond_Always);
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18, 16));
  bool open = true;
  bool shown = ImGui::BeginPopupModal(tr("Choose version"), &open, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse);
  ImGui::PopStyleVar();
  if (!shown) { if (!open) g_ver.open = false; return; }
  std::vector<ModVersion> vs; std::string err; bool loading;
  {
    std::lock_guard<std::mutex> l(g_ver.sh->m);
    vs = g_ver.sh->versions; err = g_ver.sh->err; loading = g_ver.sh->loading;
  }
  ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.2f);
  ImGui::TextUnformatted(ellipsize(g_ver.title, ImGui::GetContentRegionAvail().x).c_str());
  ImGui::PopFont();
  ImGui::TextDisabled(tr("for %s %s"), g_ver.inst.mcVersion.c_str(), loader_label(g_ver.inst.loader));
  ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::CalcTextSize(tr("Show beta / alpha")).x - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemInnerSpacing.x);
  ImGui::Checkbox(tr("Show beta / alpha"), &g_ver.showAll);
  ImGui::Spacing();
  std::vector<int> idx;
  for (int i = 0; i < (int)vs.size(); i++) if (g_ver.showAll || vs[i].type == "release") idx.push_back(i);
  if (idx.empty() && !vs.empty()) for (int i = 0; i < (int)vs.size(); i++) idx.push_back(i);   // only pre-releases exist
  if (g_ver.sel >= (int)idx.size()) g_ver.sel = 0;
  const float footerH = 112.f + 34.f + ImGui::GetStyle().ItemSpacing.y * 4.f + ImGui::GetStyle().WindowPadding.y + 6.f;   // dependencies panel + buttons
  const float listH = std::max(120.f, ImGui::GetContentRegionAvail().y - footerH);
  if (idx.empty()) {
    ImGui::BeginChild("verempty", ImVec2(0, listH), ImGuiChildFlags_Borders);
    ImGui::Spacing();
    if (loading) ImGui::TextDisabled("%s", tr("Loading versions..."));
    else if (!err.empty()) draw_error_text(err);
    else ImGui::TextDisabled("%s", tr("No compatible versions for this instance."));
    ImGui::EndChild();
  }
  if (!idx.empty() && ImGui::BeginTable("vers", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersOuter, ImVec2(0, listH))) {
    ImGui::TableSetupColumn(tr("Version"), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn(tr("Type"), ImGuiTableColumnFlags_WidthFixed, 70);
    ImGui::TableSetupColumn(tr("Date"), ImGuiTableColumnFlags_WidthFixed, 90);
    ImGui::TableSetupColumn(tr("File"), ImGuiTableColumnFlags_WidthFixed, 200);
    ImGui::TableHeadersRow();
    for (int k = 0; k < (int)idx.size(); k++) {
      auto& v = vs[idx[k]];
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      ImGui::PushID(k);
      std::string label = (v.name.empty() ? v.number : v.name) + "##row";
      if (ImGui::Selectable(label.c_str(), g_ver.sel == k, ImGuiSelectableFlags_SpanAllColumns)) g_ver.sel = k;
      ImGui::PopID();
      ImGui::TableNextColumn(); ImGui::TextUnformatted(v.type.c_str());
      ImGui::TableNextColumn(); ImGui::TextUnformatted(v.date.c_str());
      ImGui::TableNextColumn(); ImGui::TextUnformatted(ellipsize(v.file.filename, 190.f).c_str());
    }
    ImGui::EndTable();
  }
  const ModVersion* cur = idx.empty() ? nullptr : &vs[idx[g_ver.sel]];
  std::vector<std::string> missing;
  if (cur) for (auto& d : cur->file.requiredDeps) if (!g_ver.have.count(d) && d != g_ver.id) missing.push_back(d);
  ImGui::Spacing();
  ImGui::BeginChild("verdeps", ImVec2(0, 112.f), ImGuiChildFlags_Borders);
  if (cur && !missing.empty()) {
    std::vector<std::string> ask;
    {
      std::lock_guard<std::mutex> l(g_ver.sh->m);
      for (auto& d : missing) if (g_ver.sh->asked.insert(d).second) ask.push_back(d);
    }
    if (!ask.empty()) {
      auto sh = g_ver.sh; ModSource src = g_ver.src; std::string key = g_ver.key;
      std::thread([=] {
        auto r = project_titles(src, ask, key);
        std::lock_guard<std::mutex> l(sh->m);
        for (auto& [k, v] : r) sh->titles[k] = v;
      }).detach();
    }
    ImGui::Checkbox(tr("Also install required dependencies"), &g_ver.deps);
    std::lock_guard<std::mutex> l(g_ver.sh->m);
    for (auto& d : missing) {
      auto it = g_ver.sh->titles.find(d);
      ImGui::BulletText(tr("%s"), it != g_ver.sh->titles.end() && !it->second.empty() ? it->second.c_str() : d.c_str());
    }
  } else if (cur) {
    ImGui::TextDisabled("%s", cur->file.requiredDeps.empty() ? tr("No required dependencies.") : tr("Required dependencies are already installed."));
  }
  ImGui::EndChild();
  ImGui::Spacing();
  bool bad = !cur;
  {
    float bw = 120.f + 100.f + ImGui::GetStyle().ItemSpacing.x;
    float x = ImGui::GetContentRegionMax().x - bw;
    if (x > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(x);
  }
  if (bad) ImGui::BeginDisabled();
  if (accent_button(tr("Install"), ImVec2(120, 34))) {
    Instance copy = g_ver.inst; ModSource src = g_ver.src; ContentType ct = g_ver.ct;
    std::string id = g_ver.id, key = g_ver.key, title = g_ver.title + " " + cur->number;
    ModFile file = cur->file; bool deps = g_ver.deps && !missing.empty();
    ui_job("Install " + title, [=](Job& j) {
      auto files = install_mod(copy, src, id, key, &j.prog, ct, &file, deps);
      launcher_log().push("[mods] installed " + std::to_string(files.size()) + " file(s) for " + title);
    }, [title](Job&) { g_installedIdsDirty = true; toast(trs("Installed %s", title)); });
    g_ver.open = false;
    ImGui::CloseCurrentPopup();
  }
  if (bad) ImGui::EndDisabled();
  ImGui::SameLine();
  if (fit_button(tr("Cancel"), ImVec2(100, 34))) { g_ver.open = false; ImGui::CloseCurrentPopup(); }
  if (!open) g_ver.open = false;
  ImGui::EndPopup();
}

struct BrowseState {
  int source = 0;  // 0 Modrinth, 1 CurseForge
  int type = 0;    // 0 mods, 1 resource packs, 2 shaders
  std::string query;
  int sort = 1;
  int offset = 0;
  bool tiles = false;  // false = list, true = tile grid
  Async<SearchResult> res;
  std::string forInstance;
  bool searched = false;
} g_browse;
constexpr int kPageSize = 20;

bool browse_install_blocked(const Instance& inst) {
  return g_browse.type == 0 && inst.loader == Loader::Vanilla;
}

void browse_install(Instance& inst, const ModHit& h) {
  if (!global_settings().autoInstallDeps) {   // dependencies need a say: go through the dialog
    open_versions(inst, h.source, (ContentType)g_browse.type, h.id, h.title);
    return;
  }
  Instance copy = inst;
  ModSource src = h.source;
  ContentType ct = (ContentType)g_browse.type;
  std::string id = h.id, key = global_settings().curseforgeKey, title = h.title;
  ui_job("Install " + title, [=](Job& j) {
    auto files = install_mod(copy, src, id, key, &j.prog, ct);
    launcher_log().push("[mods] installed " + std::to_string(files.size()) + " file(s) for " + title);
  }, [title](Job&) { g_installedIdsDirty = true; toast(trs("Installed %s", title)); });
}

// One card of the tile view: icon, name/author, summary, downloads, actions.
void draw_browse_tile(Instance& inst, const ModHit& h, float w, float hgt) {
  ImGui::PushID(h.id.c_str());
  ImGui::PushStyleColor(ImGuiCol_ChildBg, col(pal::panel));
  ImGui::PushStyleColor(ImGuiCol_Border, col(pal::border));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12, 12));
  ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 6.f);
  ImGui::BeginChild("tile", ImVec2(w, hgt), ImGuiChildFlags_Borders);
  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor(2);

  const float innerW = w - 26.f;   // border (1 px) + window padding (12 px) on both sides
  std::string key = h.iconUrl.empty() ? "none:" + h.id : IconCache::get().request_url(h.iconUrl);
  ImVec2 ip = ImGui::GetCursorScreenPos();
  draw_icon_tile(key, ip, 44.f, h.title);
  ImGui::Indent(54.f);
  ImGui::TextUnformatted(ellipsize(h.title, innerW - 54.f).c_str());
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", h.title.c_str());
  ImGui::TextDisabled("%s", ellipsize(h.author, innerW - 54.f).c_str());
  ImGui::Unindent(54.f);
  float used = ImGui::GetCursorScreenPos().y - ip.y;
  if (used < 46.f) ImGui::Dummy(ImVec2(0, 46.f - used));

  ImGui::TextDisabled("%s", ellipsize(h.summary, innerW).c_str());
  ImGui::TextDisabled("%s", fmt_count(h.downloads).c_str());
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Downloads"));
  if (g_installedIds.count(h.id)) { ImGui::SameLine(0, 8); chip(tr("Installed"), pal::accentHi, 0.14f); }

  bool bad = browse_install_blocked(inst);
  if (bad) ImGui::BeginDisabled();
  float bw[3]; card_button_widths(bw);
  if (accent_button(tr("Install"), ImVec2(bw[0], 34))) browse_install(inst, h);
  ImGui::SameLine(0, 8);
  if (fit_button(tr("Versions..."), ImVec2(bw[1], 34))) open_versions(inst, h.source, (ContentType)g_browse.type, h.id, h.title);
  ImGui::SameLine(0, 8);
  if (fit_button(tr("Page"), ImVec2(bw[2], 34)) && !h.pageUrl.empty()) open_url(h.pageUrl);
  if (bad) ImGui::EndDisabled();

  ImGui::EndChild();
  ImGui::PopID();
}

void run_search(const Instance& inst) {
  {
    std::lock_guard<std::mutex> l(g_browse.res.m);
    g_browse.res.loading = true;
    g_browse.res.err.clear();
  }
  g_browse.searched = true;
  g_browse.forInstance = inst.id;
  int source = g_browse.source, sort = g_browse.sort, offset = g_browse.offset;
  ContentType ct = (ContentType)g_browse.type;
  std::string q = g_browse.query, mc = inst.mcVersion, key = global_settings().curseforgeKey;
  Loader L = inst.loader;
  start_job("Search mods", [=](Job&) {
    SearchResult r;
    std::string err;
    try {
      ModSort ms = sort == 0 ? ModSort::Relevance : sort == 1 ? ModSort::Downloads : sort == 2 ? ModSort::Updated : ModSort::Newest;
      r = source == 0 ? search_modrinth(q, mc, L, offset, kPageSize, ms, ct) : search_curseforge(q, mc, L, offset, kPageSize, ms, key, ct);
    } catch (const std::exception& e) { err = e.what(); }
    std::lock_guard<std::mutex> l(g_browse.res.m);
    g_browse.res.value = r;
    g_browse.res.err = err;
    g_browse.res.loading = false;
  });
}

void draw_browse(Instance& inst) {
  draw_versions_dialog();
  if (g_browse.forInstance != inst.id && g_browse.searched) { g_browse.searched = false; g_browse.offset = 0; }
  if (g_installedIdsFor != inst.id || g_installedIdsType != g_browse.type || g_installedIdsDirty || ImGui::GetTime() - g_installedIdsAt > 2.0) {
    g_installedIds = installed_project_ids(inst, (ContentType)g_browse.type);
    g_installedIdsFor = inst.id;
    g_installedIdsType = g_browse.type;
    g_installedIdsAt = ImGui::GetTime();
    g_installedIdsDirty = false;
  }
  const char* types[] = {tr("Mods"), tr("Resource packs"), tr("Shaders")};
  ImGui::SetNextItemWidth(150);
  if (ImGui::Combo("##type", &g_browse.type, types, 3)) { g_browse.offset = 0; run_search(inst); }
  ImGui::SameLine();
  ImGui::TextDisabled(tr("for Minecraft %s%s"), inst.mcVersion.c_str(), g_browse.type == 0 ? (std::string(" / ") + loader_label(inst.loader)).c_str() : "");
  {
    const char* listLabel = tr("List");
    const char* tilesLabel = tr("Tiles");
    float toggleW = ImGui::CalcTextSize(listLabel).x + ImGui::CalcTextSize(tilesLabel).x + ImGui::GetStyle().FramePadding.x * 4.f + 4.f;
    ImGui::SameLine();
    float shift = ImGui::GetContentRegionAvail().x - toggleW;
    if (shift > 0.f) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + shift);
    if (g_browse.tiles ? ghost_button(listLabel) : accent_button(listLabel)) g_browse.tiles = false;
    ImGui::SameLine(0, 4);
    if (g_browse.tiles ? accent_button(tilesLabel) : ghost_button(tilesLabel)) g_browse.tiles = true;
  }
  ImGui::SetNextItemWidth(130);
  const char* sources[] = {"Modrinth", "CurseForge"};
  if (ImGui::Combo("##src", &g_browse.source, sources, 2)) { g_browse.offset = 0; run_search(inst); }
  ImGui::SameLine();
  ImGui::SetNextItemWidth(300);
  bool enter = ImGui::InputTextWithHint("##q", tr("Search mods..."), &g_browse.query, ImGuiInputTextFlags_EnterReturnsTrue);
  ImGui::SameLine();
  ImGui::SetNextItemWidth(130);
  const char* sorts[] = {"Relevance", "Downloads", "Updated", "Newest"};
  bool sortChanged = ImGui::Combo("##sort", &g_browse.sort, sorts, 4);
  ImGui::SameLine();
  if (fit_button(tr("Search")) || enter || sortChanged) { g_browse.offset = 0; run_search(inst); }
  if (!g_browse.searched) { run_search(inst); }
  if (g_browse.source == 1 && global_settings().curseforgeKey.empty()) {
    ImGui::TextColored(col(pal::soft), "%s", tr("CurseForge is not configured in this build."));
  }

  SearchResult r;
  bool loadingNow;
  std::string errNow;
  {
    std::lock_guard<std::mutex> l(g_browse.res.m);  // copy out so the lock is not held while drawing
    r = g_browse.res.value;
    loadingNow = g_browse.res.loading;
    errNow = g_browse.res.err;
  }
  if (loadingNow) ImGui::TextDisabled("%s", tr("Searching..."));
  if (!errNow.empty()) draw_error_text(errNow);
  if (g_browse.tiles) {
    const float gap = 10.f, minW = 285.f, cardH = 176.f;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild("browse_tiles", ImVec2(0, -ImGui::GetFrameHeightWithSpacing()));
    ImGui::PopStyleVar();
    float avail = ImGui::GetContentRegionAvail().x;
    int cols = std::max(1, (int)((avail + gap) / (minW + gap)));
    float cardW = (avail - gap * (cols - 1)) / cols;
    int n = 0;
    for (auto& h : r.hits) {
      if (n % cols) ImGui::SameLine(0, gap);
      draw_browse_tile(inst, h, cardW, cardH);
      n++;
    }
    if (r.hits.empty() && !loadingNow) ImGui::TextDisabled("%s", tr("No results."));
    ImGui::EndChild();
  } else if (ImGui::BeginTable("results", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY, ImVec2(0, -ImGui::GetFrameHeightWithSpacing()))) {
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(tr("Mod"), ImGuiTableColumnFlags_WidthStretch, 4);
    ImGui::TableSetupColumn(tr("Author"), ImGuiTableColumnFlags_WidthFixed, 130);
    ImGui::TableSetupColumn(tr("Downloads"), ImGuiTableColumnFlags_WidthFixed, 90);
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 190);
    ImGui::TableHeadersRow();
    for (auto& h : r.hits) {
      ImGui::PushID(h.id.c_str());
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      {
        std::string key = h.iconUrl.empty() ? "none:" + h.id : IconCache::get().request_url(h.iconUrl);
        ImVec2 ip = ImGui::GetCursorScreenPos();
        draw_icon_tile(key, ip, 44.f, h.title);
        ImGui::Indent(54);
        ImGui::TextUnformatted(h.title.c_str());
        if (g_installedIds.count(h.id)) { ImGui::SameLine(0, 8); chip(tr("Installed"), pal::accentHi, 0.14f); }
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped(tr("%s"), h.summary.c_str());
        ImGui::PopStyleColor();
        ImGui::Unindent(54);
        float used = ImGui::GetCursorScreenPos().y - ip.y;
        if (used < 46) ImGui::Dummy(ImVec2(0, 46 - used));
      }
      ImGui::TableNextColumn(); ImGui::TextUnformatted(h.author.c_str());
      ImGui::TableNextColumn(); ImGui::TextUnformatted(fmt_count(h.downloads).c_str());
      ImGui::TableNextColumn();
      bool bad = browse_install_blocked(inst);
      if (bad) ImGui::BeginDisabled();
      if (accent_button(tr("Install"))) browse_install(inst, h);
      ImGui::SameLine();
      if (ImGui::Button(tr("Versions..."), ImVec2(0, 24))) open_versions(inst, h.source, (ContentType)g_browse.type, h.id, h.title);
      if (bad) ImGui::EndDisabled();
      ImGui::SameLine();
      if (ImGui::Button(tr("Page"), ImVec2(0, 24)) && !h.pageUrl.empty()) open_url(h.pageUrl);
      ImGui::PopID();
    }
    ImGui::EndTable();
  }
  int pages = std::max(1, (r.total + kPageSize - 1) / kPageSize), page = g_browse.offset / kPageSize + 1;
  if (page <= 1) ImGui::BeginDisabled();
  bool prev = fit_button(tr("< Prev"));
  if (page <= 1) ImGui::EndDisabled();
  if (prev && page > 1) { g_browse.offset -= kPageSize; run_search(inst); }
  ImGui::SameLine();
  ImGui::Text(tr("Page %d / %d  (%d results)"), page, pages, r.total);
  ImGui::SameLine();
  if (page >= pages) ImGui::BeginDisabled();
  bool next = fit_button(tr("Next >"));
  if (page >= pages) ImGui::EndDisabled();
  if (next && page < pages) { g_browse.offset += kPageSize; run_search(inst); }
}


// ---------- modpack discovery ----------
constexpr int kPackPage = 12;

void run_pack_search() {
  {
    std::lock_guard<std::mutex> l(g_packs.res.m);
    g_packs.res.loading = true;
    g_packs.res.err.clear();
  }
  g_packs.searched = true;
  int source = g_packs.source, sort = g_packs.sort, offset = g_packs.offset;
  std::string q = g_packs.query, mc = trim(g_packs.mc), key = global_settings().curseforgeKey;
  start_job("Search modpacks", [=](Job&) {
    SearchResult r;
    std::string err;
    try {
      ModSort ms = sort == 0 ? ModSort::Relevance : sort == 1 ? ModSort::Downloads : sort == 2 ? ModSort::Updated : ModSort::Newest;
      r = search_modpacks(source == 0 ? ModSource::Modrinth : ModSource::CurseForge, q, mc, offset, kPackPage, ms, key);
    } catch (const std::exception& e) { err = e.what(); }
    std::lock_guard<std::mutex> l(g_packs.res.m);
    g_packs.res.value = r;
    g_packs.res.err = err;
    g_packs.res.loading = false;
  });
}

void start_pack_install(const PackVersion& v, const std::string& title) {
  auto result = std::make_shared<Instance>();
  std::string key = global_settings().curseforgeKey;
  PackVersion pv = v;
  ui_job("Install modpack " + title, [pv, key, result](Job& j) {
    std::string err;
    if (!install_pack(pv, key, &j.prog, *result, &err)) throw std::runtime_error(err);
  }, [result](Job&) {
    instances().adopt(*result);
    g_selInst = result->id;
    toast(trs("Installed modpack \"%s\".", result->name));
  });
}

// "Install" without choosing: newest release that matches the optional Minecraft filter.
void quick_install_pack(const ModHit& h) {
  ModSource src = h.source;
  std::string id = h.id, title = h.title, key = global_settings().curseforgeKey, mc = trim(g_packs.mc);
  auto result = std::make_shared<Instance>();
  ui_job("Install modpack " + title, [=](Job& j) {
    j.prog.set_msg("Looking up versions");
    auto vs = list_pack_versions(src, id, mc, key);
    int k = pick_default_pack_version(vs);
    if (k < 0) throw std::runtime_error("No downloadable version found" + std::string(mc.empty() ? "." : " for Minecraft " + mc + "."));
    std::string err;
    if (!install_pack(vs[k], key, &j.prog, *result, &err)) throw std::runtime_error(err);
  }, [result](Job&) {
    instances().adopt(*result);
    g_selInst = result->id;
    toast(trs("Installed modpack \"%s\".", result->name));
  });
}

void open_pack_versions(const ModHit& h) {
  g_packs.pick = h;
  g_packs.pickWant = true;
  g_packs.sel = 0;
  g_packs.showAll = false;
  g_packs.sh = std::make_shared<PackVersionsShared>();
  auto sh = g_packs.sh;
  ModSource src = h.source;
  std::string id = h.id, key = global_settings().curseforgeKey, mc = trim(g_packs.mc);
  std::thread([=] {
    std::vector<PackVersion> v; std::string err;
    try { v = list_pack_versions(src, id, mc, key); } catch (const std::exception& e) { err = e.what(); }
    std::lock_guard<std::mutex> l(sh->m);
    sh->versions = v; sh->err = err; sh->loading = false;
  }).detach();
}

void draw_pack_versions_dialog() {
  if (g_packs.pickWant) { ImGui::OpenPopup(tr("Choose modpack version")); g_packs.pickWant = false; g_packs.pickOpen = true; }
  if (!g_packs.pickOpen || !g_packs.sh) return;
  ImVec2 vp = ImGui::GetMainViewport()->Size;
  ImGui::SetNextWindowSize(ImVec2(std::min(680.f, vp.x - 40.f), std::min(480.f, vp.y - 40.f)), ImGuiCond_Always);
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18, 16));
  bool open = true;
  bool shown = ImGui::BeginPopupModal(tr("Choose modpack version"), &open, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse);
  ImGui::PopStyleVar();
  if (!shown) { if (!open) g_packs.pickOpen = false; return; }
  std::vector<PackVersion> vs; std::string err; bool loading;
  {
    std::lock_guard<std::mutex> l(g_packs.sh->m);
    vs = g_packs.sh->versions; err = g_packs.sh->err; loading = g_packs.sh->loading;
  }
  ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.2f);
  ImGui::TextUnformatted(ellipsize(g_packs.pick.title, ImGui::GetContentRegionAvail().x).c_str());
  ImGui::PopFont();
  ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::CalcTextSize(tr("Show beta / alpha")).x - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemInnerSpacing.x);
  ImGui::Checkbox(tr("Show beta / alpha"), &g_packs.showAll);
  ImGui::Spacing();
  std::vector<int> idx;
  for (int i = 0; i < (int)vs.size(); i++) if (g_packs.showAll || vs[i].type == "release") idx.push_back(i);
  if (idx.empty() && !vs.empty()) for (int i = 0; i < (int)vs.size(); i++) idx.push_back(i);
  if (g_packs.sel >= (int)idx.size()) g_packs.sel = 0;
  const float footerH = 34.f + ImGui::GetStyle().ItemSpacing.y * 2.f + ImGui::GetStyle().WindowPadding.y + 4.f;
  const float listH = std::max(120.f, ImGui::GetContentRegionAvail().y - footerH);
  if (idx.empty()) {
    ImGui::BeginChild("pverempty", ImVec2(0, listH), ImGuiChildFlags_Borders);
    ImGui::Spacing();
    if (loading) ImGui::TextDisabled("%s", tr("Loading versions..."));
    else if (!err.empty()) draw_error_text(err);
    else ImGui::TextDisabled("%s", tr("No downloadable versions."));
    ImGui::EndChild();
  } else if (ImGui::BeginTable("pvers", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersOuter, ImVec2(0, listH))) {
    ImGui::TableSetupColumn(tr("Version"), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn(tr("Minecraft"), ImGuiTableColumnFlags_WidthFixed, 90);
    ImGui::TableSetupColumn(tr("Loader"), ImGuiTableColumnFlags_WidthFixed, 80);
    ImGui::TableSetupColumn(tr("Type"), ImGuiTableColumnFlags_WidthFixed, 66);
    ImGui::TableSetupColumn(tr("Date"), ImGuiTableColumnFlags_WidthFixed, 86);
    ImGui::TableHeadersRow();
    for (int k = 0; k < (int)idx.size(); k++) {
      auto& v = vs[idx[k]];
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      ImGui::PushID(k);
      std::string label = (v.name.empty() ? v.number : v.name) + "##row";
      if (ImGui::Selectable(label.c_str(), g_packs.sel == k, ImGuiSelectableFlags_SpanAllColumns)) g_packs.sel = k;
      ImGui::PopID();
      ImGui::TableNextColumn(); ImGui::TextUnformatted(pack_versions_label(v).c_str());
      ImGui::TableNextColumn(); ImGui::TextUnformatted(v.loaders.empty() ? "" : v.loaders[0].c_str());
      ImGui::TableNextColumn(); ImGui::TextUnformatted(v.type.c_str());
      ImGui::TableNextColumn(); ImGui::TextUnformatted(v.date.c_str());
    }
    ImGui::EndTable();
  }
  ImGui::Spacing();
  const PackVersion* cur = idx.empty() ? nullptr : &vs[idx[g_packs.sel]];
  {
    float bw = 190.f + 100.f + ImGui::GetStyle().ItemSpacing.x;
    float x = ImGui::GetContentRegionMax().x - bw;
    if (x > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(x);
  }
  if (!cur) ImGui::BeginDisabled();
  if (accent_button(tr("Install as new instance"), ImVec2(190, 34))) {
    start_pack_install(*cur, g_packs.pick.title);
    g_packs.pickOpen = false;
    ImGui::CloseCurrentPopup();
  }
  if (!cur) ImGui::EndDisabled();
  ImGui::SameLine();
  if (fit_button(tr("Cancel"), ImVec2(100, 34))) { g_packs.pickOpen = false; ImGui::CloseCurrentPopup(); }
  if (!open) g_packs.pickOpen = false;
  ImGui::EndPopup();
}

void draw_pack_card(const ModHit& h, float w, float hgt) {
  ImGui::PushID(h.id.c_str());
  ImGui::PushStyleColor(ImGuiCol_ChildBg, col(pal::panel));
  ImGui::PushStyleColor(ImGuiCol_Border, col(pal::border));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12, 12));
  ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 6.f);
  ImGui::BeginChild("pcard", ImVec2(w, hgt), ImGuiChildFlags_Borders);
  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor(2);
  const float innerW = w - 26.f;
  std::string key = h.iconUrl.empty() ? "none:" + h.id : IconCache::get().request_url(h.iconUrl);
  ImVec2 ip = ImGui::GetCursorScreenPos();
  draw_icon_tile(key, ip, 44.f, h.title);
  ImGui::Indent(54.f);
  ImGui::TextUnformatted(ellipsize(h.title, innerW - 54.f).c_str());
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", h.title.c_str());
  ImGui::TextDisabled("%s", ellipsize(h.author, innerW - 54.f).c_str());
  ImGui::Unindent(54.f);
  float used = ImGui::GetCursorScreenPos().y - ip.y;
  if (used < 46.f) ImGui::Dummy(ImVec2(0, 46.f - used));
  ImGui::TextDisabled("%s", ellipsize(h.summary, innerW).c_str());
  if (ImGui::IsItemHovered() && !h.summary.empty()) { ImGui::SetNextWindowSize(ImVec2(360, 0)); ImGui::BeginTooltip(); ImGui::PushTextWrapPos(350.f); ImGui::TextUnformatted(h.summary.c_str()); ImGui::PopTextWrapPos(); ImGui::EndTooltip(); }
  ImGui::TextDisabled("%s", (fmt_count(h.downloads) + " " + tr("downloads")).c_str());
  float bw[3]; card_button_widths(bw);
  if (accent_button(tr("Install"), ImVec2(bw[0], 34))) quick_install_pack(h);
  ImGui::SameLine(0, 8);
  if (fit_button(tr("Versions..."), ImVec2(bw[1], 34))) open_pack_versions(h);
  ImGui::SameLine(0, 8);
  if (fit_button(tr("Page"), ImVec2(bw[2], 34)) && !h.pageUrl.empty()) open_url(h.pageUrl);
  ImGui::EndChild();
  ImGui::PopID();
}

void draw_pack_browser() {
  if (g_packs.open) { ImGui::OpenPopup(tr("Find modpacks")); g_packs.open = false; g_packs.wantOpen = true; }
  if (!g_packs.wantOpen) return;
  ImVec2 vp = ImGui::GetMainViewport()->Size;
  ImGui::SetNextWindowSize(ImVec2(std::min(940.f, vp.x - 40.f), std::min(620.f, vp.y - 40.f)), ImGuiCond_Always);
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18, 16));
  bool open = true;
  bool shown = ImGui::BeginPopupModal(tr("Find modpacks"), &open, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse);
  ImGui::PopStyleVar();
  if (!shown) { if (!open) g_packs.wantOpen = false; return; }

  draw_pack_versions_dialog();

  ImGui::SetNextItemWidth(130);
  const char* sources[] = {"Modrinth", "CurseForge"};
  if (ImGui::Combo("##psrc", &g_packs.source, sources, 2)) { g_packs.offset = 0; run_pack_search(); }
  ImGui::SameLine();
  ImGui::SetNextItemWidth(260);
  bool enter = ImGui::InputTextWithHint("##pq", tr("Search modpacks..."), &g_packs.query, ImGuiInputTextFlags_EnterReturnsTrue);
  ImGui::SameLine();
  ImGui::SetNextItemWidth(110);
  ImGui::InputTextWithHint("##pmc", tr("MC version"), &g_packs.mc);
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Optional: only packs for this Minecraft version, for example 1.20.1"));
  ImGui::SameLine();
  ImGui::SetNextItemWidth(120);
  const char* sorts[] = {"Relevance", "Downloads", "Updated", "Newest"};
  bool sortChanged = ImGui::Combo("##psort", &g_packs.sort, sorts, 4);
  ImGui::SameLine();
  if (fit_button(tr("Search")) || enter || sortChanged) { g_packs.offset = 0; run_pack_search(); }
  if (!g_packs.searched) run_pack_search();
  if (g_packs.source == 1 && global_settings().curseforgeKey.empty())
    ImGui::TextColored(col(pal::soft), "%s", tr("CurseForge is not configured in this build."));

  SearchResult r; bool loadingNow; std::string errNow;
  {
    std::lock_guard<std::mutex> l(g_packs.res.m);
    r = g_packs.res.value; loadingNow = g_packs.res.loading; errNow = g_packs.res.err;
  }
  if (loadingNow) ImGui::TextDisabled("%s", tr("Searching..."));
  if (!errNow.empty()) draw_error_text(errNow);

  const float gap = 10.f, minW = 270.f, cardH = 160.f;
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGui::BeginChild("pack_tiles", ImVec2(0, -(ImGui::GetFrameHeightWithSpacing() + 6.f)));
  ImGui::PopStyleVar();
  float avail = ImGui::GetContentRegionAvail().x;
  int cols = std::max(1, (int)((avail + gap) / (minW + gap)));
  float cardW = (avail - gap * (cols - 1) - ImGui::GetStyle().ScrollbarSize) / cols;
  int n = 0;
  for (auto& h : r.hits) {
    if (n % cols) ImGui::SameLine(0, gap);
    draw_pack_card(h, cardW, cardH);
    n++;
  }
  if (r.hits.empty() && !loadingNow && errNow.empty()) ImGui::TextDisabled("%s", tr("No results."));
  ImGui::EndChild();

  int pages = std::max(1, (r.total + kPackPage - 1) / kPackPage), page = g_packs.offset / kPackPage + 1;
  if (page <= 1) ImGui::BeginDisabled();
  bool prev = fit_button(tr("< Prev"));
  if (page <= 1) ImGui::EndDisabled();
  if (prev && page > 1) { g_packs.offset -= kPackPage; run_pack_search(); }
  ImGui::SameLine();
  ImGui::Text(tr("Page %d / %d  (%d results)"), page, pages, r.total);
  ImGui::SameLine();
  if (page >= pages) ImGui::BeginDisabled();
  bool next = fit_button(tr("Next >"));
  if (page >= pages) ImGui::EndDisabled();
  if (next && page < pages) { g_packs.offset += kPackPage; run_pack_search(); }
  {
    const char* closeLabel = tr("Close");
    ImGui::SameLine(ImGui::GetContentRegionMax().x - 100.f);
    if (fit_button(closeLabel, ImVec2(100, 0))) { g_packs.wantOpen = false; ImGui::CloseCurrentPopup(); }
  }
  if (!open) g_packs.wantOpen = false;
  ImGui::EndPopup();
}

// ---------- worlds & screenshots ----------
struct WorldsState {
  std::string forId;
  std::vector<WorldInfo> worlds;
  std::vector<BackupInfo> backups;
  bool loaded = false;
} g_worlds;
std::string g_delWorld, g_delBackup;
bool g_wantDelWorld = false;
bool g_rescanWorlds = true;

std::string fmt_size(int64_t b) {
  char s[32];
  if (b >= (int64_t)1 << 30) snprintf(s, sizeof s, "%.1f GB", b / 1073741824.0);
  else if (b >= (int64_t)1 << 20) snprintf(s, sizeof s, "%.1f MB", b / 1048576.0);
  else snprintf(s, sizeof s, "%.0f KB", std::max<double>(1, b / 1024.0));
  return s;
}

void scan_worlds_async(const Instance& inst) {
  Instance copy = inst;
  auto w = std::make_shared<std::vector<WorldInfo>>();
  auto b = std::make_shared<std::vector<BackupInfo>>();
  std::string forId = inst.id;
  start_job("Scan worlds", [copy, w, b](Job&) { *w = list_worlds(copy); *b = list_backups(copy); }, [forId, w, b](Job&) {
    if (g_worlds.forId != forId) return;
    g_worlds.worlds = *w;
    g_worlds.backups = *b;
    g_worlds.loaded = true;
  });
}

void draw_worlds(Instance& inst) {
  if (g_worlds.forId != inst.id) { g_worlds = WorldsState(); g_worlds.forId = inst.id; g_rescanWorlds = true; }
  if (g_rescanWorlds) { g_rescanWorlds = false; scan_worlds_async(inst); }
  bool running = instance_running(inst.id);
  if (fit_button(tr("Refresh"))) g_rescanWorlds = true;
  ImGui::SameLine();
  if (fit_button(tr("Open saves folder"))) open_folder(inst.gameDir() / "saves");
  ImGui::SameLine();
  if (fit_button(tr("Open backups folder"))) open_folder(backups_dir(inst));
  if (running) ImGui::TextDisabled("%s", tr("The game is running: a backup of a world in use may be inconsistent."));

  section(tr("Worlds"));
  if (g_worlds.loaded && g_worlds.worlds.empty()) ImGui::TextDisabled("%s", tr("No worlds yet. They appear here after you play this instance."));
  if (!g_worlds.worlds.empty() && ImGui::BeginTable("worlds", 4, ImGuiTableFlags_RowBg)) {
    ImGui::TableSetupColumn(tr("World"), ImGuiTableColumnFlags_WidthStretch, 3);
    ImGui::TableSetupColumn(tr("Size"), ImGuiTableColumnFlags_WidthFixed, 90);
    ImGui::TableSetupColumn(tr("Modified"), ImGuiTableColumnFlags_WidthFixed, 150);
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 150);
    ImGui::TableHeadersRow();
    for (auto& w : g_worlds.worlds) {
      ImGui::PushID(w.name.c_str());
      ImGui::TableNextRow();
      ImGui::TableNextColumn(); ImGui::TextUnformatted(w.name.c_str());
      ImGui::TableNextColumn(); ImGui::TextUnformatted(fmt_size(w.sizeBytes).c_str());
      ImGui::TableNextColumn(); ImGui::TextUnformatted(fmt_date(w.mtime).c_str());
      ImGui::TableNextColumn();
      if (ImGui::SmallButton(tr("Backup"))) {
        Instance copy = inst;
        std::string name = w.name;
        ui_job("Backup " + name, [copy, name](Job& j) {
          std::string err;
          if (!backup_world(copy, name, &j.prog, &err)) throw std::runtime_error(err);
        }, [name](Job&) { g_rescanWorlds = true; toast(trs("Backed up \"%s\".", name)); });
      }
      ImGui::SameLine();
      if (ImGui::SmallButton(tr("Delete"))) { g_delWorld = w.name; g_wantDelWorld = true; }
      ImGui::PopID();
    }
    ImGui::EndTable();
  }

  section(tr("Backups"));
  if (g_worlds.loaded && g_worlds.backups.empty()) ImGui::TextDisabled("%s", tr("No backups yet."));
  if (!g_worlds.backups.empty() && ImGui::BeginTable("backups", 4, ImGuiTableFlags_RowBg)) {
    ImGui::TableSetupColumn(tr("Backup"), ImGuiTableColumnFlags_WidthStretch, 3);
    ImGui::TableSetupColumn(tr("Size"), ImGuiTableColumnFlags_WidthFixed, 90);
    ImGui::TableSetupColumn(tr("Created"), ImGuiTableColumnFlags_WidthFixed, 150);
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 150);
    ImGui::TableHeadersRow();
    for (auto& b : g_worlds.backups) {
      ImGui::PushID(b.file.c_str());
      ImGui::TableNextRow();
      ImGui::TableNextColumn(); ImGui::TextUnformatted(b.file.c_str());
      ImGui::TableNextColumn(); ImGui::TextUnformatted(fmt_size(b.sizeBytes).c_str());
      ImGui::TableNextColumn(); ImGui::TextUnformatted(fmt_date(b.mtime).c_str());
      ImGui::TableNextColumn();
      if (ImGui::SmallButton(tr("Restore"))) {
        Instance copy = inst;
        std::string file = b.file;
        auto as = std::make_shared<std::string>();
        ui_job("Restore " + file, [copy, file, as](Job&) {
          std::string err;
          if (!restore_backup(copy, file, as.get(), &err)) throw std::runtime_error(err);
        }, [as](Job&) { g_rescanWorlds = true; toast(trs("Restored as \"%s\".", *as)); });
      }
      ImGui::SameLine();
      if (ImGui::SmallButton(tr("Delete"))) { delete_backup(inst, b.file); g_rescanWorlds = true; }
      ImGui::PopID();
    }
    ImGui::EndTable();
  }

  if (g_wantDelWorld) { ImGui::OpenPopup(tr("Delete world?")); g_wantDelWorld = false; }
  if (ImGui::BeginPopupModal(tr("Delete world?"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    ImGui::Text(tr("Delete world \"%s\"?"), g_delWorld.c_str());
    ImGui::TextDisabled("%s", tr("Make a backup first if you may want it back. This cannot be undone."));
    ImGui::Spacing();
    if (danger_button(tr("Delete"), ImVec2(120, 0))) {
      if (running) toast(tr("Stop the game first."));
      else { delete_world(inst, g_delWorld); g_rescanWorlds = true; }
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ghost_button(tr("Cancel"), ImVec2(120, 0))) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
  }
}

// Draws a screenshot thumbnail letterboxed inside (w x h).
void draw_thumb(const std::string& key, ImVec2 p, float w, float h) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), col32(pal::panel2), 4.f);
  auto it = g_iconTex.find(key);
  if (it == g_iconTex.end()) return;
  float a = 1.f;
  if (auto ai = g_iconAspect.find(key); ai != g_iconAspect.end()) a = ai->second;
  float dw = w, dh = w / a;
  if (dh > h) { dh = h; dw = h * a; }
  ImVec2 q0(p.x + (w - dw) * 0.5f, p.y + (h - dh) * 0.5f);
  float u0 = 0, u1 = 1, v0 = 0, v1 = 1;                    // texture is a padded square
  if (a >= 1) { v0 = 0.5f - 0.5f / a; v1 = 0.5f + 0.5f / a; }
  else { u0 = 0.5f - 0.5f * a; u1 = 0.5f + 0.5f * a; }
  dl->AddImageRounded((ImTextureID)(intptr_t)it->second, q0, ImVec2(q0.x + dw, q0.y + dh), ImVec2(u0, v0), ImVec2(u1, v1), IM_COL32_WHITE, 4.f);
}

void draw_screenshots(Instance& inst) {
  static std::vector<ScreenshotInfo> shots;
  static std::string shotsFor;
  static double lastScan = -10;
  if (shotsFor != inst.id || ImGui::GetTime() - lastScan > 3.0) { shots = list_screenshots(inst); shotsFor = inst.id; lastScan = ImGui::GetTime(); }
  if (fit_button(tr("Open screenshots folder"))) open_folder(inst.gameDir() / "screenshots");
  ImGui::SameLine();
  ImGui::TextDisabled(tr("%zu screenshots  -  click to open, right-click for more"), shots.size());
  if (shots.empty()) { ImGui::Dummy(ImVec2(0, 12)); ImGui::TextDisabled("%s", tr("No screenshots yet. Press F2 in the game to take one.")); return; }
  const float tw = 210, th = 118, gap = 10;
  float avail = ImGui::GetContentRegionAvail().x;
  int cols = std::max(1, (int)((avail + gap) / (tw + gap)));
  ImGui::BeginChild("shots", ImVec2(0, 0), 0, ImGuiWindowFlags_NoBackground);
  int n = 0;
  int del = -1;
  for (int i = 0; i < (int)shots.size(); i++) {
    if (n % cols != 0) ImGui::SameLine(0, gap);
    ImGui::PushID(i);
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("s", ImVec2(tw, th + 20));
    bool vis = ImGui::IsRectVisible(p, ImVec2(p.x + tw, p.y + th));
    std::string key = vis ? IconCache::get().request_file(shots[i].path) : "f:" + shots[i].path.string();
    draw_thumb(key, p, tw, th);
    float shv = anim_hover(ImGui::IsItemHovered());
    if (shv > 0.f) ImGui::GetWindowDrawList()->AddRect(p, ImVec2(p.x + tw, p.y + th), col32(pal::strong, shv), 4.f, 0, 1.5f);
    if (ImGui::IsItemClicked()) open_path(shots[i].path);
    if (ImGui::BeginPopupContextItem("sctx")) {
      if (ImGui::MenuItem(tr("Open"))) open_path(shots[i].path);
      if (ImGui::MenuItem(tr("Show folder"))) open_folder(shots[i].path.parent_path());
      if (ImGui::MenuItem(tr("Delete"))) del = i;
      ImGui::EndPopup();
    }
    std::string nm = ellipsize(shots[i].path.filename().string(), tw);
    ImGui::GetWindowDrawList()->AddText(ImVec2(p.x, p.y + th + 3), col32(pal::dim), nm.c_str());
    ImGui::PopID();
    n++;
  }
  if (del >= 0) { std::error_code ec; fs::remove(shots[del].path, ec); lastScan = -10; }
  ImGui::EndChild();
}

// ---------- instance view: settings ----------
void draw_instance_settings(Instance& inst) {
  auto& g = global_settings();
  auto& s = inst.settings;
  bool ch = false;
  ImGui::TextDisabled("%s", tr("Tick a box to override the global value for this instance only."));
  section(tr("Name"));
  ImGui::SetNextItemWidth(320);
  ch |= ImGui::InputText(tr("Display name"), &inst.name);
  section(tr("Server"));
  ImGui::SetNextItemWidth(320);
  if (ImGui::InputTextWithHint(tr("Join server on launch"), "mc.example.com:25565", &inst.settings.joinServer)) ch = true;
  if (!trim(inst.settings.joinServer).empty() && !parse_server_address(inst.settings.joinServer).valid())
    ImGui::TextColored(col(pal::warn), "%s", tr("This address is not valid, it will be ignored."));
  else ImGui::TextDisabled("%s", tr("Leave empty to open the main menu. Works with Minecraft 1.6 and newer."));
  section(tr("Account"));
  {
    auto& as = accounts().all();
    std::string cur = "(use global selection)";
    if (Account* a = accounts().find(s.accountId)) cur = a->name + " (" + a->type + ")";
    ImGui::SetNextItemWidth(320);
    if (ImGui::BeginCombo(tr("Account"), cur.c_str())) {
      if (ImGui::Selectable("(use global selection)", s.accountId.empty())) { s.accountId.clear(); ch = true; }
      for (auto& a : as) if (ImGui::Selectable((a.name + " (" + a.type + ")##" + a.id).c_str(), s.accountId == a.id)) { s.accountId = a.id; ch = true; }
      ImGui::EndCombo();
    }
  }
  section(tr("Java"));
  ch |= override_row<bool>(tr("Manage Java automatically"), s.autoJava, g.autoJava, edit_bool, tr("Downloads the Java version this Minecraft needs."));
  ch |= override_row<std::string>(tr("Java executable"), s.javaPath, g.javaPath, edit_str, tr("Used when automatic Java is off."));
  if (s.javaPath.has_value()) {
    ImGui::SetCursorPosX(override_col() + 18.f);
    if (ImGui::SmallButton(tr("Detect installed Java..."))) {
      std::string id = inst.id;
      open_java_picker([id](const std::string& p) { if (Instance* i = instances().find(id)) { i->settings.javaPath = p; i->save(); } });
    }
  }
  section(tr("Memory"));
  ch |= override_row<int>(tr("Minimum memory"), s.minMemMB, g.minMemMB, edit_mem);
  ch |= override_row<int>(tr("Maximum memory"), s.maxMemMB, g.maxMemMB, edit_mem);
  section(tr("Window"));
  ch |= override_row<int>(tr("Width"), s.width, g.width, edit_int);
  ch |= override_row<int>(tr("Height"), s.height, g.height, edit_int);
  ch |= override_row<bool>(tr("Fullscreen"), s.fullscreen, g.fullscreen, edit_bool);
  section(tr("Arguments"));
  ch |= override_row<std::string>(tr("JVM arguments"), s.jvmArgs, g.jvmArgs, edit_str, tr("Example: -XX:+UseG1GC -Dfoo=bar"));
  ch |= override_row<std::string>(tr("Game arguments"), s.gameArgs, g.gameArgs, edit_str);
  section(tr("Hooks & environment"));
  ch |= override_row<std::string>(tr("Wrapper command"), s.wrapper, g.wrapper, edit_str, tr("Prefix for the java command, e.g. gamemoderun or mangohud."));
  ch |= override_row<std::string>(tr("Pre-launch command"), s.preLaunch, g.preLaunch, edit_str, tr("Shell command run in the game folder before start."));
  ch |= override_row<std::string>(tr("Post-exit command"), s.postExit, g.postExit, edit_str);
  ch |= override_row<std::string>(tr("Environment variables"), s.envVars, g.envVars, edit_multiline, tr("One KEY=VALUE per line."));
  section(tr("Launcher"));
  ch |= override_row<bool>(tr("Show console on launch"), s.showConsoleOnLaunch, g.showConsoleOnLaunch, edit_bool);
  if (ch) inst.save();
}

// ---------- resource packs, shaders, data packs ----------
struct PacksTab {
  int kind = 0;   // 0 resource packs, 1 shaders, 2 data packs
  std::string forId, world;
  std::vector<PackEntry> entries;
  std::vector<WorldInfo> worlds;
  double at = -10;
  bool dirty = true;
  std::string delName;
  bool wantDelete = false;
} g_pt;

void draw_packs_tab(Instance& inst) {
  if (g_pt.forId != inst.id) { g_pt = PacksTab(); g_pt.forId = inst.id; }
  const char* kinds[] = {tr("Resource packs"), tr("Shaders"), tr("Data packs")};
  for (int k = 0; k < 3; k++) {
    if (k) ImGui::SameLine(0, 4);
    if (g_pt.kind == k ? accent_button(kinds[k]) : ghost_button(kinds[k])) { g_pt.kind = k; g_pt.dirty = true; }
  }
  PackKind kind = g_pt.kind == 0 ? PackKind::Resource : g_pt.kind == 1 ? PackKind::Shader : PackKind::Data;
  if (g_pt.kind == 2) {
    if (g_pt.dirty || ImGui::GetTime() - g_pt.at > 5.0) g_pt.worlds = list_worlds(inst);
    bool have = false;
    for (auto& w : g_pt.worlds) if (w.name == g_pt.world) have = true;
    if (!have) { g_pt.world = g_pt.worlds.empty() ? "" : g_pt.worlds[0].name; g_pt.dirty = true; }
    ImGui::SameLine(0, 14);
    ImGui::TextDisabled("%s", tr("World:"));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(220);
    if (ImGui::BeginCombo("##dpworld", g_pt.world.empty() ? tr("(no worlds)") : g_pt.world.c_str())) {
      for (auto& w : g_pt.worlds) if (ImGui::Selectable(w.name.c_str(), w.name == g_pt.world)) { g_pt.world = w.name; g_pt.dirty = true; }
      ImGui::EndCombo();
    }
  }
  if (g_pt.dirty || ImGui::GetTime() - g_pt.at > 3.0) {
    g_pt.entries = list_pack_entries(inst, kind, g_pt.world);
    g_pt.at = ImGui::GetTime();
    g_pt.dirty = false;
  }
  fs::path folder = pack_folder(inst, kind, g_pt.world);
  if (!folder.empty() && fit_button(tr("Open folder"))) { std::error_code ec; fs::create_directories(folder, ec); open_folder(folder); }
  if (g_pt.kind != 2) {
    ImGui::SameLine();
    if (accent_button(tr("Find online..."))) { g_browse.type = g_pt.kind + 1; g_browse.offset = 0; g_browse.searched = false; g_instTab = InstTab::Browse; }
  }
  ImGui::SameLine();
  ImGui::TextDisabled(tr("%zu entries"), g_pt.entries.size());
  if (g_pt.kind == 1) ImGui::TextDisabled("%s", tr("Shaders need Iris (Fabric/Quilt) or OptiFine; install one from the \"Download mods\" tab."));
  if (g_pt.kind == 2 && g_pt.world.empty()) ImGui::TextDisabled("%s", tr("This instance has no worlds yet. Data packs are installed per world."));
  if (g_pt.entries.empty() && !(g_pt.kind == 2 && g_pt.world.empty()))
    ImGui::TextDisabled("%s", tr("Nothing here yet. Use \"Open folder\" and drop pack files in, or find some online."));
  if (!g_pt.entries.empty() && ImGui::BeginTable("packfiles", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY)) {
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(tr("Name"), ImGuiTableColumnFlags_WidthStretch, 4);
    ImGui::TableSetupColumn(tr("Size"), ImGuiTableColumnFlags_WidthFixed, 90);
    ImGui::TableSetupColumn(tr("Added"), ImGuiTableColumnFlags_WidthFixed, 100);
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 90);
    ImGui::TableHeadersRow();
    for (auto& e : g_pt.entries) {
      ImGui::PushID(e.name.c_str());
      ImGui::TableNextRow(0, 32.f);
      ImGui::TableNextColumn(); ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted(e.name.c_str());
      if (e.isDir) { ImGui::SameLine(0, 8); chip(tr("folder"), pal::accentHi, 0.12f); }
      ImGui::TableNextColumn(); ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted(fmt_size(e.sizeBytes).c_str());
      ImGui::TableNextColumn(); ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted(fmt_date(e.mtime).c_str());
      ImGui::TableNextColumn();
      if (danger_button(tr("Delete"), ImVec2(80, 0))) { g_pt.delName = e.name; g_pt.wantDelete = true; }
      ImGui::PopID();
    }
    ImGui::EndTable();
  }
  if (g_pt.wantDelete) { ImGui::OpenPopup(tr("Delete pack?")); g_pt.wantDelete = false; }
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (ImGui::BeginPopupModal(tr("Delete pack?"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    ImGui::Text(tr("Delete \"%s\"?"), g_pt.delName.c_str());
    ImGui::TextDisabled("%s", tr("This cannot be undone."));
    ImGui::Spacing();
    if (danger_button(tr("Delete"), ImVec2(120, 0))) {
      if (!delete_pack_entry(inst, kind, g_pt.delName, g_pt.world)) toast(tr("Could not delete it."));
      g_pt.dirty = true;
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ghost_button(tr("Cancel"), ImVec2(120, 0))) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
  }
}

// ---------- servers ----------
struct ServerStatusShared {
  std::mutex m;
  std::map<std::string, ServerStatus> status;   // by address
  std::set<std::string> pending;
};
struct ServersTab {
  std::string forId;
  std::vector<ServerEntry> list;
  bool dirty = true;
  double lastPing = -1000;
  std::string addName, addIp, delIp;
  bool wantDelete = false;
  std::shared_ptr<ServerStatusShared> sh = std::make_shared<ServerStatusShared>();
} g_srv;

void ping_all_servers() {
  g_srv.lastPing = ImGui::GetTime();
  for (auto& s : g_srv.list) {
    ServerAddress a = parse_server_address(s.ip);
    if (!a.valid()) continue;
    auto sh = g_srv.sh;
    {
      std::lock_guard<std::mutex> l(sh->m);
      if (sh->pending.count(s.ip)) continue;
      sh->pending.insert(s.ip);
    }
    std::string ip = s.ip;
    std::thread([sh, ip, a] {
      ServerStatus st = ping_server(a.host, a.port);
      std::lock_guard<std::mutex> l(sh->m);
      sh->status[ip] = st;
      sh->pending.erase(ip);
    }).detach();
  }
}

void draw_servers_tab(Instance& inst) {
  if (g_srv.forId != inst.id) { g_srv.forId = inst.id; g_srv.dirty = true; g_srv.sh = std::make_shared<ServerStatusShared>(); }
  if (g_srv.dirty) { g_srv.list = read_servers(inst); g_srv.dirty = false; ping_all_servers(); }
  if (fit_button(tr("Refresh"))) ping_all_servers();
  ImGui::SameLine();
  ImGui::TextDisabled(tr("%zu servers"), g_srv.list.size());
  ImGui::SameLine();
  ImGui::TextDisabled("%s", tr("Play joins the server right after the game starts."));
  ImGui::Spacing();
  ImGui::SetNextItemWidth(180);
  ImGui::InputTextWithHint("##srvname", tr("Name"), &g_srv.addName);
  ImGui::SameLine();
  ImGui::SetNextItemWidth(260);
  ImGui::InputTextWithHint("##srvip", "mc.example.com:25565", &g_srv.addIp);
  ImGui::SameLine();
  bool okAdd = parse_server_address(trim(g_srv.addIp)).valid();
  if (!okAdd) ImGui::BeginDisabled();
  if (accent_button(tr("Add server"))) {
    ServerEntry e;
    e.ip = trim(g_srv.addIp);
    e.name = trim(g_srv.addName).empty() ? e.ip : trim(g_srv.addName);
    auto list = g_srv.list;
    list.push_back(e);
    if (instance_running(inst.id)) toast(tr("Close the game first: it rewrites the server list when it exits."));
    else if (write_servers(inst, list)) { g_srv.addName.clear(); g_srv.addIp.clear(); g_srv.dirty = true; }
    else toast(tr("Could not save the server list."));
  }
  if (!okAdd) ImGui::EndDisabled();
  ImGui::Spacing();
  if (g_srv.list.empty()) ImGui::TextDisabled("%s", tr("No servers yet. Add one above; the game will show it in Multiplayer too."));
  if (!g_srv.list.empty() && ImGui::BeginTable("servers", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY)) {
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(tr("Server"), ImGuiTableColumnFlags_WidthStretch, 4);
    ImGui::TableSetupColumn(tr("Players"), ImGuiTableColumnFlags_WidthFixed, 80);
    ImGui::TableSetupColumn(tr("Ping"), ImGuiTableColumnFlags_WidthFixed, 70);
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 186);
    ImGui::TableHeadersRow();
    for (size_t i = 0; i < g_srv.list.size(); i++) {
      auto& s = g_srv.list[i];
      ServerStatus st; bool pend = false, have = false;
      {
        std::lock_guard<std::mutex> l(g_srv.sh->m);
        auto it = g_srv.sh->status.find(s.ip);
        if (it != g_srv.sh->status.end()) { st = it->second; have = true; }
        pend = g_srv.sh->pending.count(s.ip) > 0;
      }
      ImGui::PushID((int)i);
      ImGui::TableNextRow(0, 48.f);
      ImGui::TableNextColumn();
      ImGui::TextUnformatted(ellipsize(s.name, ImGui::GetContentRegionAvail().x).c_str());
      std::string sub = have && st.ok ? (st.motd.empty() ? s.ip : st.motd) : s.ip;
      ImGui::TextDisabled("%s", ellipsize(sub, ImGui::GetContentRegionAvail().x).c_str());
      ImGui::TableNextColumn(); ImGui::AlignTextToFramePadding();
      if (have && st.ok) ImGui::Text("%d / %d", st.online, st.max);
      else if (pend) ImGui::TextDisabled("...");
      ImGui::TableNextColumn(); ImGui::AlignTextToFramePadding();
      if (have && st.ok) { if (st.latencyMs >= 0) ImGui::Text("%d ms", st.latencyMs); }
      else if (have) ImGui::TextDisabled("%s", tr("offline"));
      ImGui::TableNextColumn();
      bool invalid = !parse_server_address(s.ip).valid();
      if (invalid) ImGui::BeginDisabled();
      if (accent_button(tr("Play"), ImVec2(80, 0))) launch_instance(inst.id, s.ip);
      if (invalid) ImGui::EndDisabled();
      ImGui::SameLine();
      if (danger_button(tr("Remove"), ImVec2(80, 0))) { g_srv.delIp = s.ip; g_srv.wantDelete = true; }
      ImGui::PopID();
    }
    ImGui::EndTable();
  }
  if (g_srv.wantDelete) {
    g_srv.wantDelete = false;
    if (instance_running(inst.id)) toast(tr("Close the game first: it rewrites the server list when it exits."));
    else {
      auto list = g_srv.list;
      for (size_t i = 0; i < list.size(); i++) if (list[i].ip == g_srv.delIp) { list.erase(list.begin() + (long)i); break; }
      if (write_servers(inst, list)) g_srv.dirty = true; else toast(tr("Could not save the server list."));
    }
  }
}

// ---------- updating an installed modpack ----------
struct PackUpdState {
  std::string forId;
  PackState st;
  bool loaded = false;
  bool want = false, open = false, showAll = false;
  int sel = 0;
  std::shared_ptr<PackVersionsShared> sh;
} g_pu;
bool g_packStateDirty = true;

void open_pack_update(const Instance& inst) {
  g_pu.want = true;
  g_pu.sel = 0;
  g_pu.showAll = false;
  g_pu.sh = std::make_shared<PackVersionsShared>();
  auto sh = g_pu.sh;
  PackState st = g_pu.st;
  std::string key = global_settings().curseforgeKey;
  std::thread([=] {
    std::vector<PackVersion> v; std::string err;
    try { v = list_pack_versions(st.source == "curseforge" ? ModSource::CurseForge : ModSource::Modrinth, st.projectId, "", key); }
    catch (const std::exception& e) { err = e.what(); }
    std::lock_guard<std::mutex> l(sh->m);
    sh->versions = v; sh->err = err; sh->loading = false;
  }).detach();
}

void draw_pack_update_dialog(Instance& inst) {
  if (g_pu.want) { ImGui::OpenPopup(tr("Update modpack")); g_pu.want = false; g_pu.open = true; }
  if (!g_pu.open || !g_pu.sh) return;
  ImVec2 vp = ImGui::GetMainViewport()->Size;
  ImGui::SetNextWindowSize(ImVec2(std::min(700.f, vp.x - 40.f), std::min(540.f, vp.y - 40.f)), ImGuiCond_Always);
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18, 16));
  bool open = true;
  bool shown = ImGui::BeginPopupModal(tr("Update modpack"), &open, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse);
  ImGui::PopStyleVar();
  if (!shown) { if (!open) g_pu.open = false; return; }
  std::vector<PackVersion> vs; std::string err; bool loading;
  {
    std::lock_guard<std::mutex> l(g_pu.sh->m);
    vs = g_pu.sh->versions; err = g_pu.sh->err; loading = g_pu.sh->loading;
  }
  int curIdx = find_installed_pack_version(vs, g_pu.st);
  ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.2f);
  ImGui::TextUnformatted(ellipsize(inst.name, ImGui::GetContentRegionAvail().x).c_str());
  ImGui::PopFont();
  ImGui::TextDisabled("%s", trs("Installed: %s", g_pu.st.versionName.empty() ? g_pu.st.versionNumber : g_pu.st.versionName).c_str());
  ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::CalcTextSize(tr("Show beta / alpha")).x - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemInnerSpacing.x);
  ImGui::Checkbox(tr("Show beta / alpha"), &g_pu.showAll);
  ImGui::Spacing();
  std::vector<int> idx;
  for (int i = 0; i < (int)vs.size(); i++) if (g_pu.showAll || vs[i].type == "release" || i == curIdx) idx.push_back(i);
  if (idx.empty() && !vs.empty()) for (int i = 0; i < (int)vs.size(); i++) idx.push_back(i);
  static int lastCount = -1;
  if ((int)idx.size() != lastCount) {   // list arrived or filter changed: preselect the suggested update
    lastCount = (int)idx.size();
    int want = pick_pack_update(vs, g_pu.st);
    g_pu.sel = 0;
    for (int k = 0; k < (int)idx.size(); k++) if (idx[k] == want) g_pu.sel = k;
  }
  if (g_pu.sel >= (int)idx.size()) g_pu.sel = 0;
  const float footerH = 70.f + 34.f + ImGui::GetStyle().ItemSpacing.y * 3.f + ImGui::GetStyle().WindowPadding.y + 4.f;
  const float listH = std::max(100.f, ImGui::GetContentRegionAvail().y - footerH);
  if (idx.empty()) {
    ImGui::BeginChild("puempty", ImVec2(0, listH), ImGuiChildFlags_Borders);
    ImGui::Spacing();
    if (loading) ImGui::TextDisabled("%s", tr("Loading versions..."));
    else if (!err.empty()) draw_error_text(err);
    else ImGui::TextDisabled("%s", tr("No downloadable versions."));
    ImGui::EndChild();
  } else if (ImGui::BeginTable("puvers", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersOuter, ImVec2(0, listH))) {
    ImGui::TableSetupColumn(tr("Version"), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn(tr("Minecraft"), ImGuiTableColumnFlags_WidthFixed, 90);
    ImGui::TableSetupColumn(tr("Type"), ImGuiTableColumnFlags_WidthFixed, 66);
    ImGui::TableSetupColumn(tr("Date"), ImGuiTableColumnFlags_WidthFixed, 86);
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 80);
    ImGui::TableHeadersRow();
    for (int k = 0; k < (int)idx.size(); k++) {
      auto& v = vs[idx[k]];
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      ImGui::PushID(k);
      std::string label = (v.name.empty() ? v.number : v.name) + "##row";
      if (ImGui::Selectable(label.c_str(), g_pu.sel == k, ImGuiSelectableFlags_SpanAllColumns)) g_pu.sel = k;
      ImGui::PopID();
      ImGui::TableNextColumn(); ImGui::TextUnformatted(pack_versions_label(v).c_str());
      ImGui::TableNextColumn(); ImGui::TextUnformatted(v.type.c_str());
      ImGui::TableNextColumn(); ImGui::TextUnformatted(v.date.c_str());
      ImGui::TableNextColumn();
      if (idx[k] == curIdx) chip(tr("Installed"), pal::accentHi, 0.14f);
      else if (pack_version_newer(v, g_pu.st)) chip(tr("Newer"), pal::accentHi, 0.14f);
    }
    ImGui::EndTable();
  }
  const PackVersion* cur = idx.empty() ? nullptr : &vs[idx[g_pu.sel]];
  ImGui::Spacing();
  ImGui::BeginChild("puwarn", ImVec2(0, 70.f));
  ImGui::PushTextWrapPos(0.f);
  ImGui::TextDisabled("%s", tr("Only files from the modpack are changed: your own mods, worlds and settings stay. Pack files you edited are kept. Back up your worlds first if you are unsure."));
  if (cur && !cur->gameVersions.empty() && std::find(cur->gameVersions.begin(), cur->gameVersions.end(), inst.mcVersion) == cur->gameVersions.end())
    ImGui::TextColored(col(pal::soft), "%s", tr("This version is for a different Minecraft version. Worlds may not open in it."));
  ImGui::PopTextWrapPos();
  ImGui::EndChild();
  bool bad = !cur || idx[g_pu.sel] == curIdx || instance_running(inst.id);
  {
    float bw = 150.f + 100.f + ImGui::GetStyle().ItemSpacing.x;
    float x = ImGui::GetContentRegionMax().x - bw;
    if (x > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(x);
  }
  if (bad) ImGui::BeginDisabled();
  if (accent_button(tr("Update"), ImVec2(150, 34))) {
    Instance copy = inst;
    PackVersion pv = *cur;
    std::string key = global_settings().curseforgeKey, id = inst.id;
    auto out = std::make_shared<Instance>();
    auto rep = std::make_shared<PackUpdateReport>();
    ui_job("Update modpack " + inst.name, [=](Job& j) {
      std::string e;
      if (!update_pack(copy, pv, key, &j.prog, *out, rep.get(), &e)) throw std::runtime_error(e);
    }, [=](Job&) {
      if (Instance* i = instances().find(id)) *i = *out;
      g_packStateDirty = true; g_rescanMods = true;
      std::string msg = trs("Modpack updated: %s files changed, %s removed", std::to_string(rep->written), std::to_string(rep->removed));
      if (rep->kept) msg += trs(", %s of your edited files kept", std::to_string(rep->kept));
      toast(msg + ".");
    });
    g_pu.open = false;
    ImGui::CloseCurrentPopup();
  }
  if (bad) ImGui::EndDisabled();
  ImGui::SameLine();
  if (fit_button(tr("Cancel"), ImVec2(100, 34))) { g_pu.open = false; ImGui::CloseCurrentPopup(); }
  if (!open) g_pu.open = false;
  ImGui::EndPopup();
}

void draw_pack_section(Instance& inst) {
  if (g_pu.forId != inst.id || g_packStateDirty) {
    g_pu.forId = inst.id;
    g_pu.loaded = load_pack_state(inst, g_pu.st) && g_pu.st.updatable();
    g_packStateDirty = false;
  }
  draw_pack_update_dialog(inst);
  if (!g_pu.loaded) return;
  section(tr("Modpack"));
  ImGui::TextUnformatted(trs("Installed from %s: %s", g_pu.st.source == "curseforge" ? "CurseForge" : "Modrinth",
                             g_pu.st.versionName.empty() ? g_pu.st.versionNumber : g_pu.st.versionName).c_str());
  if (!g_pu.st.date.empty()) { ImGui::SameLine(); ImGui::TextDisabled("(%s)", g_pu.st.date.c_str()); }
  if (fit_button(tr("Check for modpack update..."))) open_pack_update(inst);
}

void draw_instance_info(Instance& inst) {
  ImGui::Text(tr("Folder: %s"), inst.dir().string().c_str());
  ImGui::Text(tr("Minecraft: %s"), inst.mcVersion.c_str());
  ImGui::Text(tr("Loader: %s %s"), loader_label(inst.loader), inst.loaderVersion.c_str());
  ImGui::Text(tr("Launcher version id: %s"), inst.versionId.empty() ? "(not installed yet)" : inst.versionId.c_str());
  ImGui::Text(tr("Played: %s   Last played: %s"), fmt_time(inst.playTimeSec).c_str(), fmt_date(inst.lastPlayed).c_str());
  ImGui::Spacing();
  if (inst.loader != Loader::Vanilla) {
    if (fit_button(tr("Change loader version..."))) ImGui::OpenPopup(tr("Change loader version"));
    ImGui::SameLine();
    if (fit_button(tr("Force reinstall loader"))) { inst.versionId.clear(); inst.save(); toast(tr("The loader will be reinstalled on next launch.")); }
  }
  if (ImGui::BeginPopup(tr("Change loader version"))) {
    request_loader_versions(inst.loader, inst.mcVersion);
    std::lock_guard<std::mutex> l(g_loaderVers.m);
    if (g_loaderVers.loading) ImGui::TextDisabled("%s", tr("Loading..."));
    for (auto& v : g_loaderVers.value)
      if (ImGui::Selectable(v.c_str(), v == inst.loaderVersion)) {
        inst.loaderVersion = v; inst.versionId.clear(); inst.save();
        toast(tr("Loader changes on next launch."));
      }
    ImGui::EndPopup();
  }
  draw_pack_section(inst);
  section(tr("Notes"));
  if (ImGui::InputTextMultiline("##notes", &inst.notes, ImVec2(-1, 120))) inst.save();
}

bool nav_item(const char* label, bool active) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  ImVec2 p = ImGui::GetCursorScreenPos();
  float w = ImGui::GetContentRegionAvail().x, h = 32;
  ImGui::PushID(label);
  ImGui::InvisibleButton("nav", ImVec2(w, h));
  bool hov = ImGui::IsItemHovered(), clicked = ImGui::IsItemClicked();
  ImGuiID aid = ImGui::GetItemID();
  float hv = anim_to(aid, hov ? 1.f : 0.f), av = anim_to(aid + 1, active ? 1.f : 0.f);
  ImGui::PopID();
  if (hv > 0.f) dl->AddRectFilled(p, p + ImVec2(w, h), col32(pal::panel2, hv), 4.f);
  if (av > 0.f) {
    dl->AddRectFilled(p, p + ImVec2(w, h), col32(pal::panel3, av), 4.f);
    dl->AddRectFilled(ImVec2(p.x, p.y + 7), ImVec2(p.x + 3, p.y + h - 7), col32(pal::accentHi, av), 2.f);
  }
  dl->AddText(ImVec2(p.x + 14 + 3 * hv, p.y + (h - ImGui::GetFontSize()) * 0.5f), mix32(pal::text, pal::accentHi, std::max(hv, av)), label);
  return clicked;
}

void draw_instance_page() {
  Instance* inst = instances().find(g_selInst);
  if (!inst) { g_page = Page::Instances; return; }
  ImDrawList* dl = ImGui::GetWindowDrawList();
  bool running = instance_running(inst->id);

  // header strip
  ImGui::PushStyleColor(ImGuiCol_ChildBg, col(pal::panel));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14, 10));
  ImGui::BeginChild("ihead", ImVec2(0, 56), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
  ImGui::PopStyleVar();
  ImGui::PopStyleColor();
  if (ghost_button(tr("<  Instances"), ImVec2(0, 34))) { g_page = Page::Instances; ImGui::EndChild(); return; }
  ImGui::SameLine(0, 14);
  ImVec2 gp = ImGui::GetCursorScreenPos();
  draw_inst_glyph(icon_of(*inst), ImVec2(gp.x + 14, gp.y + 17), 12.f, col32(pal::glyphMid), col32(pal::panel));
  ImGui::SetCursorScreenPos(ImVec2(gp.x + 36, gp.y - 2));
  title(inst->name.c_str());
  ImGui::SameLine(0, 14);
  ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 5);
  float chipY = ImGui::GetCursorPosY();
  chip(inst->mcVersion.c_str(), pal::dim, 0.18f);
  ImGui::SameLine(0, 6);
  ImGui::SetCursorPosY(chipY);
  std::string ll = std::string(loader_label(inst->loader)) + (inst->loaderVersion.empty() ? "" : " " + inst->loaderVersion);
  ImGui::SetCursorPosY(ImGui::GetCursorPosY() - ImGui::GetTextLineHeightWithSpacing() * 0 );
  chip(ll.c_str(), pal::text, 0.14f);
  ImGui::SameLine(ImGui::GetWindowWidth() - 14 - 120);
  ImGui::SetCursorPosY(11);
  if (running) { if (danger_button(tr("Kill"), ImVec2(120, 34))) kill_instance(inst->id); }
  else if (accent_button(tr("Launch"), ImVec2(120, 34))) launch_instance(inst->id);
  ImGui::EndChild();
  {
    ImVec2 wp = ImGui::GetWindowPos();
    float y = ImGui::GetCursorScreenPos().y;
    dl->AddLine(ImVec2(wp.x, y), ImVec2(wp.x + ImGui::GetWindowWidth(), y), col32(pal::border));
  }

  // left navigation + content
  ImGui::PushStyleColor(ImGuiCol_ChildBg, col(pal::side));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8, 10));
  ImGui::BeginChild("inav", ImVec2(176, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
  ImGui::PopStyleVar();
  ImGui::PopStyleColor();
  if (nav_item(tr("Mods"), g_instTab == InstTab::Mods)) g_instTab = InstTab::Mods;
  if (nav_item(tr("Download mods"), g_instTab == InstTab::Browse)) g_instTab = InstTab::Browse;
  if (nav_item(tr("Packs & shaders"), g_instTab == InstTab::Packs)) g_instTab = InstTab::Packs;
  if (nav_item(tr("Servers"), g_instTab == InstTab::Servers)) g_instTab = InstTab::Servers;
  if (nav_item(tr("Worlds"), g_instTab == InstTab::Worlds)) g_instTab = InstTab::Worlds;
  if (nav_item(tr("Screenshots"), g_instTab == InstTab::Screenshots)) g_instTab = InstTab::Screenshots;
  if (nav_item(tr("Settings"), g_instTab == InstTab::Settings)) g_instTab = InstTab::Settings;
  if (nav_item(tr("Version & notes"), g_instTab == InstTab::Info)) g_instTab = InstTab::Info;
  ImGui::Dummy(ImVec2(0, 10));
  if (nav_item(tr("Open folder"), false)) open_folder(inst->dir());
  ImGui::EndChild();
  ImGui::SameLine(0, 0);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18, 14));
  ImGui::BeginChild("icontent", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_Borders);
  ImGui::PopStyleVar();
  switch (g_instTab) {
    case InstTab::Mods: draw_installed_mods(*inst); break;
    case InstTab::Browse: draw_browse(*inst); break;
    case InstTab::Packs: draw_packs_tab(*inst); break;
    case InstTab::Servers: draw_servers_tab(*inst); break;
    case InstTab::Worlds: draw_worlds(*inst); break;
    case InstTab::Screenshots: draw_screenshots(*inst); break;
    case InstTab::Settings: draw_instance_settings(*inst); break;
    case InstTab::Info: draw_instance_info(*inst); break;
  }
  ImGui::EndChild();
}

// ---------- accounts ----------
struct MsLoginState {
  std::mutex m;
  DeviceCode dc;
  bool haveCode = false;
  std::atomic<bool> cancel{false};
  JobPtr job;
  Account acc;
} g_ms;

void start_ms_login() {
  if (g_ms.job && !g_ms.job->done) return;
  g_ms.cancel = false;
  g_ms.haveCode = false;
  std::string cid = global_settings().msClientId;
  g_ms.job = ui_job("Microsoft sign-in", [cid](Job& j) {
    DeviceCode dc = ms_request_device_code(cid);
    {
      std::lock_guard<std::mutex> l(g_ms.m);
      g_ms.dc = dc;
      g_ms.haveCode = true;
    }
    Account a;
    ms_complete_login(cid, dc, a, g_ms.cancel);
    std::lock_guard<std::mutex> l(g_ms.m);
    g_ms.acc = a;
  }, [](Job&) {
    Account a;
    { std::lock_guard<std::mutex> l(g_ms.m); a = g_ms.acc; g_ms.haveCode = false; }
    a.id = random_hex(8);
    accounts().add_or_replace(a);
    if (Account* st = accounts().find(a.id)) global_settings().selectedAccount = st->id;
    else for (auto& x : accounts().all()) if (x.uuid == a.uuid) global_settings().selectedAccount = x.id;
    g_settingsDirty = true;
    toast(trs("Signed in as %s", a.name));
  });
}

std::string g_newOffline;

struct ElyLogin {
  std::string user, pass, totp;
  bool need2fa = false, busy = false;
  std::shared_ptr<Account> res = std::make_shared<Account>();
} g_ely;

void start_ely_login() {
  if (g_ely.busy) return;
  g_ely.busy = true;
  std::string user = g_ely.user, pass = g_ely.pass, totp = g_ely.totp;
  auto res = g_ely.res;
  start_job("Ely.by sign-in", [=](Job&) { ely_login(user, pass, totp, *res); }, [res](Job& j) {
    g_ely.busy = false;
    std::string e = j.get_error();
    if (!e.empty()) {
      if (lower(e).find("two factor") != std::string::npos || lower(e).find("two-factor") != std::string::npos) {
        g_ely.need2fa = true;
        toast(tr("This account uses two-factor authentication: enter the code and sign in again."));
      } else {
        launcher_log().push("[error] Ely.by sign-in failed: " + e);
        toast(trs("Ely.by sign-in failed: %s", e.substr(0, 160)));
      }
      return;
    }
    Account a = *res;
    a.id = random_hex(8);
    accounts().add_or_replace(a);
    for (auto& x : accounts().all()) if (x.type == "elyby" && x.uuid == a.uuid) global_settings().selectedAccount = x.id;
    g_settingsDirty = true;
    g_ely.pass.clear(); g_ely.totp.clear(); g_ely.need2fa = false;
    toast(trs("Signed in as %s", a.name));
  });
}

void draw_accounts_page() {
  auto& gs = global_settings();
  auto& as = accounts().all();
  title(tr("Accounts"));
  ImGui::Dummy(ImVec2(0, 8));

  if (as.empty()) {
    begin_panel("noacc");
    ImGui::TextDisabled("%s", tr("No accounts yet. Add an offline name or sign in with Microsoft below."));
    end_panel();
  }
  std::string removeId;
  for (auto& a : as) {
    ImGui::PushID(a.id.c_str());
    begin_panel(("acc" + a.id).c_str());
    bool sel = gs.selectedAccount == a.id;
    ImVec2 p = ImGui::GetCursorScreenPos();
    draw_avatar(ImVec2(p.x + 22, p.y + 22), 22, a.name, a.is_ms() ? pal::blue : a.is_ely() ? pal::accent : avatar_color(a.name));
    ImGui::SetCursorScreenPos(ImVec2(p.x + 58, p.y));
    ImGui::BeginGroup();
    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.15f);
    ImGui::TextUnformatted(a.name.c_str());
    ImGui::PopFont();
    chip(a.is_ms() || a.is_ely() ? a.type_label() : tr("Offline"), a.is_ms() ? pal::blue : a.is_ely() ? pal::accent : pal::dim);
    if (sel) { ImGui::SameLine(0, 6); chip(tr("In use"), pal::accent); }
    ImGui::EndGroup();
    ImGui::SameLine(ImGui::GetContentRegionMax().x - (sel ? 100 : 180));
    if (!sel && accent_button(tr("Use"), ImVec2(70, 30))) { gs.selectedAccount = a.id; g_settingsDirty = true; }
    if (!sel) ImGui::SameLine();
    if (danger_button(tr("Remove"), ImVec2(90, 30))) removeId = a.id;
    ImGui::SetCursorScreenPos(ImVec2(p.x + 58, p.y + 58));
    ImGui::TextDisabled(tr("%s"), dash_uuid(a.uuid).c_str());
    end_panel();
    ImGui::PopID();
  }
  if (!removeId.empty()) {
    accounts().remove(removeId);
    if (gs.selectedAccount == removeId) { gs.selectedAccount.clear(); g_settingsDirty = true; }
  }

  section(tr("Add offline account"));
  begin_panel("addoff");
  ImGui::SetNextItemWidth(260);
  ImGui::InputTextWithHint("##off", tr("Nickname (3-16: letters, digits, _)"), &g_newOffline);
  ImGui::SameLine();
  bool valid = AccountStore::valid_offline_name(g_newOffline);
  if (!valid) ImGui::BeginDisabled();
  if (accent_button(tr("Add"), ImVec2(70, 0))) {
    std::string id = accounts().add_offline(g_newOffline);
    if (!id.empty()) { if (gs.selectedAccount.empty()) { gs.selectedAccount = id; g_settingsDirty = true; } g_newOffline.clear(); }
  }
  if (!valid) ImGui::EndDisabled();
  if (!g_newOffline.empty() && !valid) ImGui::TextColored(col(pal::warn), "%s", tr("Name must be 3-16 characters: letters, digits or underscore."));
  ImGui::TextDisabled("%s", tr("Offline accounts work in singleplayer and on offline-mode servers."));
  end_panel();

  section(tr("Microsoft account"));
  begin_panel("addms");
  bool busy = g_ms.job && !g_ms.job->done;
  if (gs.msClientId.empty()) {
    ImGui::TextColored(col(pal::warn), "%s", tr("Microsoft sign-in is not configured in this build."));
    ImGui::Spacing();
  }
  if (!busy) {
    if (gs.msClientId.empty()) ImGui::BeginDisabled();
    if (accent_button(tr("Sign in with Microsoft"), ImVec2(200, 34))) start_ms_login();
    if (gs.msClientId.empty()) ImGui::EndDisabled();
  } else {
    std::lock_guard<std::mutex> l(g_ms.m);
    if (g_ms.haveCode) {
      ImGui::Text("%s", tr("1.  Open"));
      ImGui::SameLine();
      ImGui::TextColored(col(pal::blue), "%s", g_ms.dc.verificationUri.c_str());
      ImGui::SameLine();
      if (ghost_button(tr("Open in browser"))) open_url(g_ms.dc.verificationUri);
      ImGui::Text("%s", tr("2.  Enter this code:"));
      ImGui::SameLine();
      ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.5f);
      ImGui::TextColored(col(pal::accent), "%s", g_ms.dc.userCode.c_str());
      ImGui::PopFont();
      ImGui::SameLine();
      if (ghost_button(tr("Copy"))) ImGui::SetClipboardText(g_ms.dc.userCode.c_str());
      ImGui::TextDisabled("%s", tr("Waiting for you to finish signing in..."));
    } else ImGui::TextDisabled("%s", tr("Contacting Microsoft..."));
    if (ghost_button(tr("Cancel"))) g_ms.cancel = true;
  }
  end_panel();

  section(tr("Ely.by account"));
  begin_panel("addely");
  ImGui::TextDisabled("%s", tr("A real Ely.by login: your Ely.by skin shows up in the game itself, also on servers that use Ely.by."));
  ImGui::SetNextItemWidth(260);
  ImGui::InputTextWithHint("##elyuser", tr("E-mail or username"), &g_ely.user);
  ImGui::SetNextItemWidth(260);
  bool enter = ImGui::InputTextWithHint("##elypass", tr("Password"), &g_ely.pass, ImGuiInputTextFlags_Password | ImGuiInputTextFlags_EnterReturnsTrue);
  if (g_ely.need2fa) {
    ImGui::SetNextItemWidth(160);
    enter |= ImGui::InputTextWithHint("##elytotp", tr("Two-factor code"), &g_ely.totp, ImGuiInputTextFlags_EnterReturnsTrue);
  }
  bool canLogin = !trim(g_ely.user).empty() && !g_ely.pass.empty() && !g_ely.busy;
  if (!canLogin) ImGui::BeginDisabled();
  if (accent_button(tr("Sign in with Ely.by"), ImVec2(200, 34)) || (enter && canLogin)) start_ely_login();
  if (!canLogin) ImGui::EndDisabled();
  if (g_ely.busy) { ImGui::SameLine(); ImGui::TextDisabled("%s", tr("Contacting Ely.by...")); }
  ImGui::TextDisabled("%s", tr("Your password is only sent to Ely.by and is not saved; the launcher keeps a session token."));
  end_panel();
}

// ---------- skin viewer ----------
struct SkinPage {
  std::string accountId;
  Async<SkinLookup> lookup;
  std::string lookupKey;
  SkinView view;
  bool autoRotate = true, walk = true;
  std::string elyNick;
  std::vector<uint8_t> pixels;
  bool dirty = true;
  double lastTime = 0;
  float prevYaw = 0, prevPitch = 0, prevZoom = 0, prevPhase = -1, prevSwing = 0;
  bool prevOv = true;
  // upload
  std::string filePath;
  int model = 0;               // 0 classic, 1 slim
  std::string modelKey;        // lookup key the model was last synced from
  SkinImage local;             // preview of the chosen file
  bool useLocal = false;
  std::string fileErr;
} g_skin;

std::string read_file_bin(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

// Loads + validates the chosen file and shows it in the viewer. Returns the bytes on success.
bool skin_pick_file(const std::string& path, std::string* bytes) {
  g_skin.fileErr.clear();
  std::string data = read_file_bin(fs::u8path(trim(path)));
  std::string err;
  SkinImage img;
  if (data.empty()) err = "cannot read the file";
  else if (validate_skin_png(data, &err) && !decode_skin_png(data, img, &err)) {}
  if (!err.empty()) { g_skin.fileErr = err; g_skin.useLocal = false; g_skin.dirty = true; return false; }
  g_skin.model = img.slim ? 1 : 0;
  g_skin.local = img; g_skin.useLocal = true; g_skin.dirty = true;
  if (bytes) *bytes = data;
  return true;
}

void skin_dropped(const std::string& path) { g_skin.filePath = path; skin_pick_file(path, nullptr); }

void fetch_skin_async(const Account& acc, const std::string& key, const std::string& elyOverride) {
  {
    std::lock_guard<std::mutex> l(g_skin.lookup.m);
    g_skin.lookup.loading = true;
    g_skin.lookup.key = key;
  }
  Account a = acc;
  if (!elyOverride.empty()) { a = Account(); a.type = "elyby"; a.name = elyOverride; a.uuid = offline_uuid(elyOverride); }
  start_job("Load skin", [a, key](Job&) {
    SkinLookup r = load_skin_for_account(a);
    std::lock_guard<std::mutex> l(g_skin.lookup.m);
    if (g_skin.lookup.key != key) return;
    g_skin.lookup.value = r;
    g_skin.lookup.loading = false;
    g_skin.dirty = true;
  });
}

void draw_skin_page() {
  auto& as = accounts().all();
  if (!as.empty() && !accounts().find(g_skin.accountId)) {
    std::string want = global_settings().selectedAccount;
    g_skin.accountId = accounts().find(want) ? want : as[0].id;
  }
  Account* cur = accounts().find(g_skin.accountId);

  std::string key = g_skin.accountId + "|" + g_skin.elyNick;
  {
    bool need;
    { std::lock_guard<std::mutex> l(g_skin.lookup.m); need = g_skin.lookup.key != key; }
    if (need) {
      Account tmp;
      if (cur) tmp = *cur;
      fetch_skin_async(tmp, key, g_skin.elyNick);
    }
  }

  SkinLookup lk;
  bool loading;
  {
    std::lock_guard<std::mutex> l(g_skin.lookup.m);
    lk = g_skin.lookup.value;
    loading = g_skin.lookup.loading;
  }
  if (!lk.image.valid()) lk.image = default_skin(false);
  if (g_skin.useLocal && g_skin.local.valid()) {
    lk.image = g_skin.local;
    lk.source = "Local file";
  } else if (!loading && g_skin.modelKey != key) {
    // Adopt the model of the skin we just loaded, then let the buttons override it.
    g_skin.model = lk.image.slim ? 1 : 0;
    g_skin.modelKey = key;
    g_skin.dirty = true;
  }
  lk.image.slim = g_skin.model == 1;
  auto skin_has_overlay = [](const SkinImage& s) {
    if (!s.valid()) return false;
    struct R { int x0, y0, x1, y1; };
    const R rects[] = {{32, 0, 64, 16}, {16, 32, 40, 48}, {40, 32, 56, 48},
                       {48, 48, 64, 64}, {0, 32, 16, 48}, {0, 48, 16, 64}};
    for (const R& r : rects)
      for (int y = r.y0; y < r.y1; y++)
        for (int x = r.x0; x < r.x1; x++)
          if (s.rgba[((size_t)y * 64 + x) * 4 + 3] >= 16) return true;
    return false;
  };
  const bool hasOverlay = skin_has_overlay(lk.image);

  double t = ImGui::GetTime();
  float dt = (float)std::min(0.1, t - g_skin.lastTime);
  g_skin.lastTime = t;
  if (g_skin.autoRotate) g_skin.view.yaw += dt * 0.6f;
  if (g_skin.walk) g_skin.view.walkPhase += dt * 4.0f;
  g_skin.view.swing = g_skin.walk ? 1.f : std::max(0.f, g_skin.view.swing - dt * 3);

  title(tr("Skins"));
  ImGui::Dummy(ImVec2(0, 2));
  ImGui::TextDisabled("%s", tr("Preview your skin in 3D and change it."));
  ImGui::Dummy(ImVec2(0, 10));

  const float stageW = 340.f, stageH = 420.f, gap = 18.f;
  float availW = ImGui::GetContentRegionAvail().x;
  bool wide = availW >= 800.f;
  float rightW = wide ? std::max(380.f, availW - stageW - gap) : availW;

  auto draw_stage = [&]() {
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("skinview", ImVec2(stageW, stageH));
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
      ImVec2 d = ImGui::GetIO().MouseDelta;
      g_skin.view.yaw += d.x * 0.012f;
      g_skin.view.pitch = std::clamp(g_skin.view.pitch + d.y * 0.01f, -1.2f, 1.2f);
      g_skin.autoRotate = false;
    }
    if (ImGui::IsItemHovered()) {
      float wheel = ImGui::GetIO().MouseWheel;
      if (wheel != 0) g_skin.view.zoom = std::clamp(g_skin.view.zoom * (1.f + wheel * 0.1f), 0.5f, 2.5f);
    }
    bool changed = g_skin.dirty || g_skin.prevYaw != g_skin.view.yaw || g_skin.prevPitch != g_skin.view.pitch ||
                   g_skin.prevZoom != g_skin.view.zoom || g_skin.prevPhase != g_skin.view.walkPhase ||
                   g_skin.prevSwing != g_skin.view.swing || g_skin.prevOv != g_skin.view.overlays;
    if (changed) {
      render_skin(lk.image, g_skin.view, kSkinW, kSkinH, g_skin.pixels);
      upload_skin_texture(g_skin.pixels);
      g_skin.dirty = false;
      g_skin.prevYaw = g_skin.view.yaw; g_skin.prevPitch = g_skin.view.pitch; g_skin.prevZoom = g_skin.view.zoom;
      g_skin.prevPhase = g_skin.view.walkPhase; g_skin.prevSwing = g_skin.view.swing; g_skin.prevOv = g_skin.view.overlays;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p1(p0.x + stageW, p0.y + stageH);
    dl->AddRectFilled(p0, p1, col32(pal::panel), 14.f);
    dl->AddRect(p0, p1, col32(pal::border), 14.f);
    ImVec2 c(p0.x + stageW * 0.5f, p0.y + stageH * 0.52f);
    dl->AddCircleFilled(c, stageW * 0.42f, col32(pal::accent, 0.045f), 64);
    dl->AddCircleFilled(c, stageW * 0.28f, col32(pal::accent, 0.05f), 64);
    dl->AddEllipseFilled(ImVec2(c.x, p0.y + stageH * 0.915f), ImVec2(stageW * 0.22f, 9.f), col32(0x000000, 0.35f), 0.f, 32);
    if (g_skinTex) dl->AddImage((ImTextureID)(intptr_t)g_skinTex, p0, p1);
    auto tag = [&](ImVec2 p, const std::string& s, bool solid) {
      ImVec2 ts = ImGui::CalcTextSize(s.c_str());
      ImVec2 sz(ts.x + 20.f, ts.y + 9.f);
      dl->AddRectFilled(p, p + sz, solid ? col32(pal::accent) : col32(pal::bg, 0.55f), sz.y * 0.5f);
      dl->AddText(ImVec2(p.x + 10.f, p.y + 4.5f), solid ? col32(pal::ink) : col32(pal::text), s.c_str());
      return sz;
    };
    std::string model = lk.image.slim ? tr("Slim (Alex)") : tr("Classic (Steve)");
    float mw = ImGui::CalcTextSize(model.c_str()).x + 20.f;
    std::string src = loading ? tr("Loading...") : lk.source;
    src = ellipsize(src, std::max(60.f, stageW - 24.f - mw - 8.f));
    tag(ImVec2(p0.x + 12, p0.y + 12), src, true);
    tag(ImVec2(p0.x + stageW - 12 - mw, p0.y + 12), model, false);
  };

  auto draw_controls = [&]() {
    begin_panel("skin_acct", 0, rightW);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", tr("Account"));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(240);
    if (ImGui::BeginCombo("##acct", cur ? (cur->name + " (" + cur->type_label() + ")").c_str() : tr("(none)"))) {
      for (auto& a : as)
        if (ImGui::Selectable((a.name + " (" + a.type_label() + ")##" + a.id).c_str(), a.id == g_skin.accountId)) { g_skin.accountId = a.id; g_skin.elyNick.clear(); }
      ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (fit_button(tr("Reload"))) {
      { std::lock_guard<std::mutex> l(g_skin.lookup.m); g_skin.lookup.key.clear(); }
      g_skin.modelKey.clear();
    }
    if (as.empty()) {
      ImGui::Spacing();
      ImGui::TextDisabled("%s", tr("No accounts yet. Add one on the Accounts page to preview its skin."));
      if (ghost_button(tr("Open Accounts"))) g_page = Page::Accounts;
    }
    ImGui::Spacing();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", "Ely.by");
    ImGui::SameLine();
    static std::string nickBuf;
    ImGui::SetNextItemWidth(220);
    ImGui::InputTextWithHint("##ely", tr("Nickname"), &nickBuf);
    ImGui::SameLine();
    if (fit_button(tr("Fetch")) && AccountStore::valid_offline_name(nickBuf)) g_skin.elyNick = nickBuf;
    if (!g_skin.elyNick.empty()) {
      ImGui::TextDisabled(tr("Ely.by preview: %s"), g_skin.elyNick.c_str());
      ImGui::SameLine();
      if (ghost_button(tr("Back to account"))) g_skin.elyNick.clear();
    }
    if (!lk.note.empty()) {
      ImGui::PushStyleColor(ImGuiCol_Text, col(pal::soft));
      ImGui::TextWrapped("%s", lk.note.c_str());
      ImGui::PopStyleColor();
    }
    end_panel();

    begin_panel("skin_view", 0, rightW);
    ImGui::Checkbox(tr("Auto rotate"), &g_skin.autoRotate);
    ImGui::SameLine();
    ImGui::Checkbox(tr("Walk"), &g_skin.walk);
    ImGui::Checkbox(tr("Hat / jacket / sleeves"), &g_skin.view.overlays);
    ImGui::SameLine();
    if (fit_button(tr("Reset view"))) { g_skin.view.yaw = 0.5f; g_skin.view.pitch = 0.15f; g_skin.view.zoom = 1; }
    if (!hasOverlay) ImGui::TextDisabled("%s", tr("This skin has no hat/jacket overlay."));
    end_panel();

    begin_panel("skin_change", 0, rightW);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", tr("Model"));
    ImGui::SameLine();
    auto model_button = [&](const char* label, int m) {
      bool active = g_skin.model == m;
      bool clicked = active ? accent_button(label, ImVec2(0, 30)) : fit_button(label, ImVec2(0, 30));
      if (clicked) { g_skin.model = m; g_skin.dirty = true; }
    };
    model_button(tr("Classic (Steve)"), 0);
    ImGui::SameLine();
    model_button(tr("Slim (Alex)"), 1);
    ImGui::Spacing();
    ImGui::TextDisabled("%s", tr("Skin file"));
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##skinfile", tr("/path/to/skin.png (or drop a PNG here)"), &g_skin.filePath)) g_skin.useLocal = false;
    if (fit_button(tr("Preview file")) && !trim(g_skin.filePath).empty()) skin_pick_file(g_skin.filePath, nullptr);
    ImGui::SameLine();
    ImGui::TextDisabled("%s", tr("PNG, 64x64 or 64x32"));
    if (!g_skin.fileErr.empty()) {
      ImGui::PushStyleColor(ImGuiCol_Text, col(pal::soft));
      ImGui::TextWrapped("%s", g_skin.fileErr.c_str());
      ImGui::PopStyleColor();
    }
    if (g_skin.useLocal && g_skin.local.valid()) ImGui::TextDisabled("%s", tr("Local preview - not uploaded yet."));
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    if (cur && cur->is_ms()) {
      bool can = !trim(g_skin.filePath).empty();
      if (!can) ImGui::BeginDisabled();
      if (accent_button(tr("Upload to Minecraft"), ImVec2(190, 34))) {
        std::string bytes;
        if (skin_pick_file(g_skin.filePath, &bytes)) {
          Account copy = *cur; bool slim = g_skin.model == 1; std::string cid = global_settings().msClientId, id = cur->id;
          auto res = std::make_shared<Account>(copy);
          ui_job("Upload skin", [=](Job&) {
            std::string err;
            if (!upload_skin_ms(*res, cid, bytes, slim, &err)) throw std::runtime_error(err);
          }, [res, id](Job&) {
            if (Account* a = accounts().find(id)) { *a = *res; accounts().save(); }
            g_skin.useLocal = false;
            { std::lock_guard<std::mutex> l(g_skin.lookup.m); g_skin.lookup.key.clear(); }
            g_skin.modelKey.clear();
            toast(tr("Skin uploaded. The in-game skin can take a minute to refresh."));
          });
        }
      }
      if (!can) ImGui::EndDisabled();
      ImGui::SameLine();
      if (ghost_button(tr("Reset to default skin"), ImVec2(0, 34))) {
        Account copy = *cur; std::string cid = global_settings().msClientId, id = cur->id;
        auto res = std::make_shared<Account>(copy);
        ui_job("Reset skin", [=](Job&) {
          std::string err;
          if (!reset_skin_ms(*res, cid, &err)) throw std::runtime_error(err);
        }, [res, id](Job&) {
          if (Account* a = accounts().find(id)) { *a = *res; accounts().save(); }
          g_skin.useLocal = false;
          { std::lock_guard<std::mutex> l(g_skin.lookup.m); g_skin.lookup.key.clear(); }
          g_skin.modelKey.clear();
          toast(tr("Skin reset"));
        });
      }
    } else if (cur && cur->is_ely()) {
      ImGui::TextDisabled("%s", tr("This is your Ely.by skin. Change it on ely.by; the game loads it from there."));
    } else {
      ImGui::PushTextWrapPos();
      ImGui::TextDisabled("%s", tr("Offline accounts have no skin of their own in the game. Sign in with Microsoft or Ely.by on the Accounts page to get one."));
      ImGui::PopTextWrapPos();
      if (ghost_button(tr("Open Accounts"))) g_page = Page::Accounts;
    }
    end_panel();
  };

  if (wide) {
    ImGui::BeginGroup();
    draw_stage();
    ImGui::Dummy(ImVec2(0, 4));
    ImGui::TextDisabled("%s", tr("Drag to rotate, scroll to zoom."));
    ImGui::EndGroup();
    ImGui::SameLine(0, gap);
    ImGui::BeginGroup();
    draw_controls();
    ImGui::EndGroup();
  } else {
    float cx = ImGui::GetCursorPosX();
    ImGui::SetCursorPosX(cx + std::max(0.f, (availW - stageW) * 0.5f));
    draw_stage();
    ImGui::SetCursorPosX(cx);
    ImGui::Dummy(ImVec2(0, 4));
    const char* hint = tr("Drag to rotate, scroll to zoom.");
    ImGui::SetCursorPosX(cx + std::max(0.f, (availW - ImGui::CalcTextSize(hint).x) * 0.5f));
    ImGui::TextDisabled("%s", hint);
    ImGui::Dummy(ImVec2(0, 10));
    draw_controls();
  }
}

// ---------- console ----------
void draw_console_page() {
  title(tr("Console"));
  ImGui::Dummy(ImVec2(0, 4));
  int closeIdx = -1;
  if (ImGui::BeginTabBar("ctabs")) {
    ImGuiTabItemFlags logFl = (g_consoleSel < 0) ? ImGuiTabItemFlags_SetSelected : 0;
    if (ImGui::BeginTabItem(tr("Launcher log"), nullptr, logFl)) {
      if (ImGui::IsItemClicked()) g_consoleSel = -1;
      ImGui::EndTabItem();
    }
    for (int i = 0; i < (int)g_sessions.size(); i++) {
      auto& s = g_sessions[i];
      if (s->hidden) continue;
      std::string label = s->title + (s->st->exited ? " (exited)" : "") + "###s" + std::to_string(s->uid);
      ImGuiTabItemFlags fl = (g_consoleSel == i) ? ImGuiTabItemFlags_SetSelected : 0;
      bool open = true;
      bool visible = ImGui::BeginTabItem(label.c_str(), &open, fl);
      if (visible) {
        if (ImGui::IsItemClicked()) g_consoleSel = i;
        ImGui::EndTabItem();
      }
      if (!open) closeIdx = i;
    }
    ImGui::EndTabBar();
  }
  if (closeIdx >= 0) {
    auto& s = g_sessions[closeIdx];
    s->hidden = true;
    if (g_consoleSel == closeIdx) g_consoleSel = -1;
    if (!s->st->exited) toast(tr("Console hidden. The game keeps running; stop it from the Instances page."));
  }
  // Drop consoles whose game has already exited, so closed tabs do not pile up.
  for (int i = (int)g_sessions.size() - 1; i >= 0; i--) {
    if (g_sessions[i]->hidden && g_sessions[i]->st->exited) {
      g_sessions.erase(g_sessions.begin() + i);
      if (g_consoleSel == i) g_consoleSel = -1;
      else if (g_consoleSel > i) g_consoleSel--;
    }
  }
  bool anyHidden = false;
  for (auto& s : g_sessions) if (s->hidden) { anyHidden = true; break; }

  LogBuffer* buf = &launcher_log();
  Session* sess = nullptr;
  if (g_consoleSel >= 0 && g_consoleSel < (int)g_sessions.size() && !g_sessions[g_consoleSel]->hidden) {
    sess = g_sessions[g_consoleSel].get();
    buf = sess->log.get();
  } else {
    g_consoleSel = -1;
  }

  static std::string filter;
  static bool autoscroll = true;
  static std::vector<std::string> lines;
  static const LogBuffer* cachedBuf = nullptr;
  static uint64_t cachedVer = ~0ull;
  ImGui::SetNextItemWidth(220);
  ImGui::InputTextWithHint("##f", tr("Filter"), &filter);
  ImGui::SameLine(); ImGui::Checkbox(tr("Auto-scroll"), &autoscroll);
  ImGui::SameLine();
  if (fit_button(tr("Copy all"))) ImGui::SetClipboardText(buf->all().c_str());
  if (sess) {
    ImGui::SameLine();
    if (fit_button(tr("Analyze"))) open_crash_dialog(sess->instId, sess->started, buf->all());
  }
  ImGui::SameLine();
  if (fit_button(tr("Clear"))) buf->clear();
  if (anyHidden) {
    ImGui::SameLine();
    if (fit_button(tr("Show closed consoles"))) for (auto& s : g_sessions) s->hidden = false;
  }
  if (sess && !sess->st->exited) {
    ImGui::SameLine();
    if (fit_button(tr("Stop game"))) sess->proc->kill();
    ImGui::SameLine();
    if (fit_button(tr("Kill"))) sess->proc->kill(true);
  }
  if (buf != cachedBuf || buf->version() != cachedVer) {
    lines = buf->snapshot();
    cachedBuf = buf;
    cachedVer = buf->version();
  }
  ImGui::BeginChild("log", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
  if (g_mono) ImGui::PushFont(g_mono, ImGui::GetStyle().FontSizeBase * 0.94f);
  ImGuiListClipper clip;
  std::vector<const std::string*> shown;
  std::string lf = lower(filter);
  shown.reserve(lines.size());
  for (auto& l : lines) if (lf.empty() || lower(l).find(lf) != std::string::npos) shown.push_back(&l);
  clip.Begin((int)shown.size());
  while (clip.Step()) {
    for (int i = clip.DisplayStart; i < clip.DisplayEnd; i++) {
      const std::string& l = *shown[i];
      ImVec4 lc = col(pal::text, 0.92f);
      if (l.find("ERROR") != std::string::npos || l.find("Exception") != std::string::npos || l.find("FATAL") != std::string::npos) lc = col(pal::accentHi);
      else if (l.find("WARN") != std::string::npos) lc = col(pal::soft);
      else if (l.rfind("[launcher]", 0) == 0 || l.rfind("$", 0) == 0) lc = col(pal::dim);
      ImGui::PushStyleColor(ImGuiCol_Text, lc);
      ImGui::TextUnformatted(l.c_str(), l.c_str() + l.size());
      ImGui::PopStyleColor();
    }
  }
  if (g_mono) ImGui::PopFont();
  if (autoscroll && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 20) ImGui::SetScrollHereY(1.0f);
  ImGui::EndChild();
}

// ---------- global settings ----------
// ---------- settings ----------
bool color_edit(const char* label, uint32_t& c) {
  float f[3] = {((c >> 16) & 255) / 255.f, ((c >> 8) & 255) / 255.f, (c & 255) / 255.f};
  if (!ImGui::ColorEdit3(label, f, ImGuiColorEditFlags_DisplayHex | ImGuiColorEditFlags_NoAlpha | ImGuiColorEditFlags_InputRGB)) return false;
  auto q = [](float v) { return (uint32_t)std::clamp((int)std::lround(v * 255.f), 0, 255); };
  c = (q(f[0]) << 16) | (q(f[1]) << 8) | q(f[2]);
  return true;
}

void start_theme_edit(const Theme& from, bool isNew) {
  g_tedit = ThemeEdit();
  g_tedit.active = true;
  g_tedit.t = from;
  g_tedit.t.builtin = false; g_tedit.t.raw = false;
  if (isNew) { g_tedit.t.id.clear(); g_tedit.t.name = from.name + " " + tr("copy"); }
  if (from.raw) g_tedit.t.over.clear();
  g_tedit.rev = 1;
}

void select_theme(const std::string& id) { global_settings().theme = id; g_settingsDirty = true; }

// A card per theme: its own background, text and accent colours, so the choice is visible before it is made.
bool theme_card(const Theme& t, const std::vector<uint32_t>& p, bool selected, float w) {
  const float h = 62.f;
  ImGui::PushID(t.id.c_str());
  ImVec2 pos = ImGui::GetCursorScreenPos();
  bool clicked = ImGui::InvisibleButton("card", ImVec2(w, h));
  bool hov = ImGui::IsItemHovered();
  float hv = anim_hover(hov);
  ImDrawList* dl = ImGui::GetWindowDrawList();
  ImVec2 b = pos + ImVec2(w, h);
  dl->AddRectFilled(pos, b, col32(p[0]), 7.f);
  dl->AddRect(pos, b, selected ? col32(pal::accentHi) : mix32(pal::border, pal::mute, hv), 7.f, 0, selected ? 2.f : 1.f);
  dl->AddRectFilled(pos + ImVec2(8, 8), pos + ImVec2(w - 8, 24), col32(p[2]), 4.f);
  dl->AddText(pos + ImVec2(13, 8), col32(p[6]), ellipsize(t.name, w - 26).c_str());
  const float cy = pos.y + h - 17.f;
  for (int k = 0; k < 3; k++) dl->AddCircleFilled(ImVec2(pos.x + 18 + k * 20, cy), 7.f, col32(k == 0 ? p[6] : k == 1 ? p[8] : p[4]));
  dl->AddCircle(ImVec2(pos.x + 18 + 2 * 20, cy), 7.f, col32(p[5]), 0, 1.f);
  if (selected) dl->AddText(ImVec2(b.x - 22, cy - 8), col32(p[8]), "*");
  ImGui::PopID();
  return clicked;
}

void draw_theme_editor(bool& ch) {
  auto& e = g_tedit;
  bool changed = false;
  begin_panel("tedit");
  ImGui::TextDisabled("%s", tr("The page is showing your theme live. Save it to keep it, or Cancel to go back."));
  ImGui::Spacing();
  bool nameOk = !trim(e.t.name).empty();
  if (!nameOk) ImGui::BeginDisabled();
  if (accent_button(tr("Save theme"), ImVec2(130, 32))) {
    Theme t = e.t; t.name = trim(t.name);
    std::string err, id = save_user_theme(paths().root / "themes", t, &err);
    if (id.empty()) e.err = err;
    else {
      reload_themes();
      select_theme(id);
      e = ThemeEdit();
      ch = true;
      toast(tr("Theme saved."));
    }
  }
  if (!nameOk) ImGui::EndDisabled();
  ImGui::SameLine();
  if (fit_button(tr("Cancel"), ImVec2(100, 32))) e = ThemeEdit();
  ImGui::SameLine();
  if (ghost_button(tr("Copy theme code"))) { ImGui::SetClipboardText(theme_to_json(e.t).dump(2).c_str()); toast(tr("Theme code copied. Send it to a friend: they can import it from the clipboard.")); }
  if (!e.err.empty()) { ImGui::TextColored(col(pal::warn), "%s", e.err.c_str()); ImGui::Spacing(); }
  ImGui::Spacing();
  ImGui::SetNextItemWidth(260);
  if (ImGui::InputText(tr("Name"), &e.t.name)) changed = true;
  int base = e.t.light ? 1 : 0;
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(tr("Based on"));
  ImGui::SameLine(); if (ImGui::RadioButton(tr("Dark"), base == 0)) { e.t.light = false; changed = true; }
  ImGui::SameLine(); if (ImGui::RadioButton(tr("Light"), base == 1)) { e.t.light = true; changed = true; }
  help(tr("Decides how the shades between background and text are laid out (panels brighter or darker than the page)."));
  ImGui::Spacing();
  ImGui::SetNextItemWidth(220); changed |= color_edit(tr("Background"), e.t.bg);
  ImGui::SetNextItemWidth(220); changed |= color_edit(tr("Text"), e.t.text);
  ImGui::SetNextItemWidth(220); changed |= color_edit(tr("Accent"), e.t.accent);
  help(tr("Buttons, selection and highlights. All other colours are derived from these three."));
  ImGui::Spacing();
  ImGui::Checkbox(tr("Fine-tune every colour"), &e.advanced);
  if (e.advanced) {
    auto pal_now = compute_palette(e.t);
    ImGui::BeginChild("tadv", ImVec2(0, 230), ImGuiChildFlags_Borders);
    for (size_t i = 0; i < theme_slot_count(); i++) {
      if (i == 0 || i == 6 || i == 8) continue;   // background, text, accent: edited above
      std::string name = theme_slot_name(i);
      ImGui::PushID((int)i);
      uint32_t c = pal_now[i];
      ImGui::SetNextItemWidth(180);
      if (color_edit(("##c" + name).c_str(), c)) { e.t.over[name] = c; changed = true; }
      ImGui::SameLine();
      bool ov = e.t.over.count(name) > 0;
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted(name.c_str());
      if (ov) { ImGui::SameLine(); if (ghost_button(tr("Reset"))) { e.t.over.erase(name); changed = true; } }
      ImGui::PopID();
    }
    ImGui::EndChild();
  }
  if (changed) { e.rev++; e.err.clear(); }
  ImGui::Spacing();
  end_panel();
}

void draw_theme_section(bool& ch) {
  auto& g = global_settings();
  static int cachedRev = -1;
  static std::vector<std::vector<uint32_t>> pals;
  if (cachedRev != g_themesRev) { pals.clear(); for (auto& t : g_themes) pals.push_back(compute_palette(t)); cachedRev = g_themesRev; }
  const bool editing = g_tedit.active;
  if (editing) ImGui::BeginDisabled();
  const float gap = 10.f, cardW = 150.f;
  float avail = ImGui::GetContentRegionAvail().x;
  int perRow = std::max(1, (int)((avail + gap) / (cardW + gap)));
  int n = 0;
  for (size_t i = 0; i < g_themes.size() && i < pals.size(); i++) {
    if (n % perRow) ImGui::SameLine(0, gap);
    if (theme_card(g_themes[i], pals[i], g.theme == g_themes[i].id, cardW)) { select_theme(g_themes[i].id); ch = true; }
    n++;
  }
  ImGui::Spacing();
  const Theme& cur = find_theme(g.theme);
  const bool user = !cur.builtin;
  if (fit_button(tr("New theme from this one"))) start_theme_edit(cur, true);
  if (user) { ImGui::SameLine(); if (fit_button(tr("Edit"))) start_theme_edit(cur, false); }
  if (user) {
    ImGui::SameLine();
    if (danger_button(tr("Delete"))) { delete_user_theme(paths().root / "themes", cur.id); select_theme("dark"); reload_themes(); ch = true; }
  }
  ImGui::SameLine();
  if (ghost_button(tr("Import from clipboard"))) {
    const char* clip = ImGui::GetClipboardText();
    json j = json::parse(clip ? clip : "", nullptr, false);
    Theme t; std::string err;
    if (j.is_discarded()) err = "the clipboard does not contain a theme";
    else if (theme_from_json(j, t, &err)) {
      std::string id = save_user_theme(paths().root / "themes", t, &err);
      if (!id.empty()) { reload_themes(); select_theme(id); ch = true; toast(trs("Imported theme \"%s\".", t.name)); err.clear(); }
    }
    if (!err.empty()) toast(trs("Cannot import the theme: %s", err));
  }
  ImGui::SameLine();
  if (ghost_button(tr("Open themes folder"))) { std::error_code ec; fs::create_directories(paths().root / "themes", ec); open_folder(paths().root / "themes"); }
  if (editing) ImGui::EndDisabled();
  if (editing) { ImGui::Spacing(); draw_theme_editor(ch); }
  else help(tr("Your own themes are small .json files in the themes folder; share them as files or with the clipboard buttons."));
}

enum class SetTab { General, Java, Game, Mods, Appearance, Online };
SetTab g_setTab = SetTab::General;

void draw_settings_page() {
  auto& g = global_settings();
  bool ch = false;
  title(tr("Settings"));
  ImGui::Dummy(ImVec2(0, 6));

  struct Entry { SetTab tab; const char* label; };
  const Entry entries[] = {{SetTab::General, tr("General")}, {SetTab::Java, tr("Java and memory")}, {SetTab::Game, tr("Game")},
                           {SetTab::Mods, tr("Versions and mods")}, {SetTab::Appearance, tr("Appearance")}, {SetTab::Online, tr("Online and data")}};
  float navW = 190.f;
  for (auto& e : entries) navW = std::max(navW, ImGui::CalcTextSize(e.label).x + 44.f);
  ImGui::PushStyleColor(ImGuiCol_ChildBg, col(pal::side));
  ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 8.f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8, 10));
  ImGui::BeginChild("setnav", ImVec2(navW, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor();
  ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0.f, 0.5f));
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 4));
  for (auto& e : entries) {
    ImGui::PushID((int)e.tab);
    ImVec2 pos = ImGui::GetCursorScreenPos();
    bool sel = g_setTab == e.tab;
    if (ImGui::Selectable(("   " + std::string(e.label) + "##nav").c_str(), sel, 0, ImVec2(0, 36))) g_setTab = e.tab;
    if (sel) ImGui::GetWindowDrawList()->AddRectFilled(pos + ImVec2(0, 8), pos + ImVec2(3, 28), col32(pal::accent), 2.f);
    ImGui::PopID();
  }
  ImGui::PopStyleVar(2);
  ImGui::EndChild();
  ImGui::SameLine(0, 18);
  ImGui::BeginChild("gs", ImVec2(0, 0));
  ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.25f);
  for (auto& e : entries) if (e.tab == g_setTab) ImGui::TextUnformatted(e.label);
  ImGui::PopFont();

  switch (g_setTab) {
    case SetTab::General: {
      section(tr("Launcher"));
      ch |= ImGui::Checkbox(tr("Open console when the game starts"), &g.showConsoleOnLaunch);
      ch |= ImGui::Checkbox(tr("Minimize launcher while the game runs"), &g.minimizeOnLaunch);
      ImGui::SetNextItemWidth(160); ch |= ImGui::SliderInt(tr("Download threads"), &g.downloadThreads, 1, 32);
      section(tr("Language"));
      static std::vector<Language> langs = i18n_available(i18n_dirs());
      std::string curName = g.language.empty() ? std::string(tr("System default")) : g.language;
      for (auto& l : langs) if (l.code == g.language) curName = l.name;
      ImGui::SetNextItemWidth(240);
      if (ImGui::BeginCombo(tr("Language"), curName.c_str())) {
        if (ImGui::Selectable(tr("System default"), g.language.empty())) {
          g.language.clear(); i18n_set(system_language(), i18n_dirs()); ch = true;
        }
        for (auto& l : langs)
          if (ImGui::Selectable((l.name + "##lang" + l.code).c_str(), l.code == g.language)) {
            g.language = l.code; i18n_set(l.code, i18n_dirs()); ch = true;
          }
        ImGui::EndCombo();
      }
      help(tr("Translations are community-made. Missing text stays in English."));
      break;
    }
    case SetTab::Java: {
      section(tr("Java"));
      ch |= ImGui::Checkbox(tr("Manage Java automatically (download the version each Minecraft needs)"), &g.autoJava);
      if (!g.autoJava) {
        ImGui::SetNextItemWidth(420); ch |= ImGui::InputText(tr("Java executable"), &g.javaPath);
        ImGui::SameLine();
        if (fit_button(tr("Detect..."))) open_java_picker([](const std::string& p) { global_settings().javaPath = p; g_settingsDirty = true; });
      }
      section(tr("Memory"));
      ImGui::SetNextItemWidth(320); ch |= ImGui::SliderInt(tr("Minimum"), &g.minMemMB, 256, 32768, "%d MB", ImGuiSliderFlags_Logarithmic);
      ImGui::SetNextItemWidth(320); ch |= ImGui::SliderInt(tr("Maximum"), &g.maxMemMB, 256, 32768, "%d MB", ImGuiSliderFlags_Logarithmic);
      static int ram = system_ram_mb();
      ImGui::TextDisabled("%s", tr("Presets:"));
      for (int gb : {2, 4, 6, 8}) {
        ImGui::SameLine();
        char b[16]; snprintf(b, sizeof b, "%d GB", gb);
        if (ImGui::SmallButton(b)) { g.maxMemMB = gb * 1024; g.minMemMB = std::min(g.minMemMB, g.maxMemMB); ch = true; }
      }
      ImGui::SameLine();
      int sug = suggested_max_mem_mb(ram);
      char b[48]; snprintf(b, sizeof b, "Auto (%d MB)", sug);
      if (ImGui::SmallButton(b)) { g.maxMemMB = sug; g.minMemMB = std::min(g.minMemMB, sug); ch = true; }
      if (ram > 0) ImGui::TextDisabled(tr("This computer has %d MB of RAM. Auto uses a quarter of it (2 to 8 GB)."), ram);
      break;
    }
    case SetTab::Game: {
      section(tr("Window"));
      ImGui::SetNextItemWidth(120); ch |= ImGui::InputInt(tr("Width"), &g.width, 0, 0);
      ImGui::SameLine(); ImGui::SetNextItemWidth(120); ch |= ImGui::InputInt(tr("Height"), &g.height, 0, 0);
      ImGui::SameLine(); ch |= ImGui::Checkbox(tr("Fullscreen"), &g.fullscreen);
      section(tr("Arguments"));
      ImGui::SetNextItemWidth(520); ch |= ImGui::InputText(tr("JVM arguments"), &g.jvmArgs);
      ImGui::SetNextItemWidth(520); ch |= ImGui::InputText(tr("Game arguments"), &g.gameArgs);
      section(tr("Hooks & environment"));
      ImGui::SetNextItemWidth(520); ch |= ImGui::InputText(tr("Wrapper command"), &g.wrapper);
      ImGui::SetNextItemWidth(520); ch |= ImGui::InputText(tr("Pre-launch command"), &g.preLaunch);
      ImGui::SetNextItemWidth(520); ch |= ImGui::InputText(tr("Post-exit command"), &g.postExit);
      ch |= ImGui::InputTextMultiline(tr("Environment (KEY=VALUE per line)"), &g.envVars, ImVec2(520, 90));
      break;
    }
    case SetTab::Mods: {
      section(tr("Game versions"));
      ch |= ImGui::Checkbox(tr("Show snapshots when creating instances"), &g.showSnapshots);
      ch |= ImGui::Checkbox(tr("Show old alpha/beta versions"), &g.showOldVersions);
      section(tr("Mods"));
      ch |= ImGui::Checkbox(tr("Install mod dependencies without asking"), &g.autoInstallDeps);
      help(tr("Off: installing a mod opens a dialog where you pick the version and confirm its required dependencies."));
      break;
    }
    case SetTab::Appearance: {
      section(tr("Theme"));
      draw_theme_section(ch);
      section(tr("Interface"));
      ch |= ImGui::Checkbox(tr("Animations"), &g.animations);
      help(tr("Smooth hover effects, page transitions and theme fade."));
      ImGui::SetNextItemWidth(220);
      if (ImGui::SliderFloat(tr("UI scale"), &g.uiScale, 0.75f, 2.0f, "%.2f")) { ImGui::GetStyle().FontScaleMain = g.uiScale; ch = true; }
      break;
    }
    case SetTab::Online: {
      section(tr("Updates"));
      ch |= ImGui::Checkbox(tr("Check for launcher updates on start"), &g.checkUpdates);
      ImGui::AlignTextToFramePadding();
      ImGui::TextDisabled("%s", trs("Version %s", kAppVersion).c_str());
      ImGui::SameLine();
      if (g_upd.checking) ImGui::BeginDisabled();
      if (fit_button(tr("Check now"))) check_launcher_update(true);
      if (g_upd.checking) ImGui::EndDisabled();
      if (g_upd.info.available) { ImGui::SameLine(); if (fit_button(tr("Update available"))) g_upd.wantOpen = true; }
      section(tr("Discord"));
      if (discord_client_id().empty()) {
        ImGui::PushTextWrapPos();
        ImGui::TextDisabled("%s", tr("Discord status is not available in this build (no Discord application id)."));
        ImGui::PopTextWrapPos();
      } else {
        ch |= ImGui::Checkbox(tr("Show what I am playing in Discord"), &g.discordPresence);
        if (!g.discordPresence) ImGui::BeginDisabled();
        ch |= ImGui::Checkbox(tr("Include the instance name and version"), &g.discordShowInstance);
        if (!g.discordPresence) ImGui::EndDisabled();
        help(tr("Needs the Discord app running on this computer. Off: nothing is sent, not even \"In the launcher\"."));
      }
      section(tr("Data"));
      ImGui::Text(tr("Data folder: %s"), paths().root.string().c_str());
      ImGui::SameLine();
      if (ImGui::SmallButton(tr("Open"))) open_folder(paths().root);
      ImGui::Spacing();
      ImGui::PushTextWrapPos();
      ImGui::TextDisabled("%s", tr("Account tokens are stored encrypted in accounts.json in the data folder."));
      ImGui::PopTextWrapPos();
      break;
    }
  }
  ImGui::EndChild();
  if (ch) g_settingsDirty = true;
}

// ---------- shell: status bar ----------
void draw_status_bar() {
  auto jobs = active_jobs();
  bool toastOn = !g_toast.empty() && ImGui::GetTime() < g_toastUntil;
  if (jobs.empty() && !toastOn) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", tr("Lumex Launcher  -  FourTimeStudio"));
    if (g_upd.info.available) {
      ImGui::SameLine();
      ImGui::TextColored(col(pal::accentHi), "%s", trs("Version %s is available", g_upd.info.version).c_str());
      ImGui::SameLine();
      if (ghost_button(tr("Update"))) g_upd.wantOpen = true;
    }
    return;
  }
  for (auto& j : jobs) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(j->title.c_str());
    ImGui::SameLine(240);
    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, col(pal::accent));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, col(pal::panel3));
    ImVec2 cp = ImGui::GetCursorPos();
    ImGui::SetCursorPosY(cp.y + ImGui::GetFrameHeight() * 0.5f - 4);
    ImGui::ProgressBar(j->prog.frac, ImVec2(240, 8), "");
    ImGui::PopStyleColor(2);
    ImGui::SameLine();
    ImGui::SetCursorPosY(cp.y);
    ImGui::TextDisabled(tr("%s"), j->prog.get_msg().c_str());
  }
  if (toastOn) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(col(pal::accentHi), "%s", g_toast.c_str());
    ImGui::SameLine();
    if (ghost_button(tr("x"))) g_toast.clear();
  }
}

int status_lines() {
  return std::max(1, (int)active_jobs().size() + ((!g_toast.empty() && ImGui::GetTime() < g_toastUntil) ? 1 : 0));
}

void apply_style() {
  auto& g = global_settings();
  ImGuiStyle& st = ImGui::GetStyle();
  st = ImGuiStyle();
  {
    ImVec4* c = st.Colors;
    const ImVec4 clear(0, 0, 0, 0);
    c[ImGuiCol_Text] = col(pal::text);
    c[ImGuiCol_TextDisabled] = col(pal::dim);
    c[ImGuiCol_WindowBg] = col(pal::bg);
    c[ImGuiCol_ChildBg] = clear;
    c[ImGuiCol_PopupBg] = col(pal::panel2);
    c[ImGuiCol_Border] = col(pal::border);
    c[ImGuiCol_BorderShadow] = clear;
    c[ImGuiCol_FrameBg] = col(pal::panel2);
    c[ImGuiCol_FrameBgHovered] = col(pal::panel3);
    c[ImGuiCol_FrameBgActive] = col(pal::frameActive);
    c[ImGuiCol_TitleBg] = col(pal::side);
    c[ImGuiCol_TitleBgActive] = col(pal::side);
    c[ImGuiCol_TitleBgCollapsed] = col(pal::side);
    c[ImGuiCol_ScrollbarBg] = clear;
    c[ImGuiCol_ScrollbarGrab] = col(pal::panel3);
    c[ImGuiCol_ScrollbarGrabHovered] = col(pal::scrollHover);
    c[ImGuiCol_ScrollbarGrabActive] = col(pal::accentLo);
    c[ImGuiCol_CheckMark] = col(pal::accent);
    c[ImGuiCol_CheckboxSelectedBg] = col(pal::panel3);
    c[ImGuiCol_InputTextCursor] = col(pal::text);
    c[ImGuiCol_TextLink] = col(pal::accentHi);
    c[ImGuiCol_PlotLines] = col(pal::plot);
    c[ImGuiCol_PlotLinesHovered] = col(pal::accentHi);
    c[ImGuiCol_PlotHistogramHovered] = col(pal::accentHi);
    c[ImGuiCol_TreeLines] = col(pal::border);
    c[ImGuiCol_DragDropTarget] = col(pal::accentHi);
    c[ImGuiCol_DragDropTargetBg] = col(pal::ov, 0.08f);
    c[ImGuiCol_SliderGrab] = col(pal::accent);
    c[ImGuiCol_SliderGrabActive] = col(pal::accentHi);
    c[ImGuiCol_Button] = col(pal::panel3);
    c[ImGuiCol_ButtonHovered] = col(pal::hoverBtn);
    c[ImGuiCol_ButtonActive] = col(pal::activeBtn);
    c[ImGuiCol_Header] = col(pal::ov, 0.10f);
    c[ImGuiCol_HeaderHovered] = col(pal::ov, 0.16f);
    c[ImGuiCol_HeaderActive] = col(pal::ov, 0.24f);
    c[ImGuiCol_Separator] = col(pal::border);
    c[ImGuiCol_SeparatorHovered] = col(pal::accent, 0.6f);
    c[ImGuiCol_SeparatorActive] = col(pal::accent);
    c[ImGuiCol_ResizeGrip] = clear;
    c[ImGuiCol_ResizeGripHovered] = col(pal::accent, 0.4f);
    c[ImGuiCol_ResizeGripActive] = col(pal::accent, 0.7f);
    c[ImGuiCol_Tab] = clear;
    c[ImGuiCol_TabHovered] = col(pal::ov, 0.14f);
    c[ImGuiCol_TabSelected] = col(pal::ov, 0.10f);
    c[ImGuiCol_TabSelectedOverline] = col(pal::accent);
    c[ImGuiCol_TabDimmed] = clear;
    c[ImGuiCol_TabDimmedSelected] = col(pal::ov, 0.07f);
    c[ImGuiCol_TabDimmedSelectedOverline] = col(pal::accent, 0.6f);
    c[ImGuiCol_TableHeaderBg] = col(pal::panel2);
    c[ImGuiCol_TableBorderStrong] = col(pal::border);
    c[ImGuiCol_TableBorderLight] = col(pal::border, 0.5f);
    c[ImGuiCol_TableRowBg] = clear;
    c[ImGuiCol_TableRowBgAlt] = col(pal::ov, 0.025f);
    c[ImGuiCol_TextSelectedBg] = col(pal::ov, 0.25f);
    c[ImGuiCol_PlotHistogram] = col(pal::plot);
    c[ImGuiCol_NavCursor] = col(pal::accent);
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, 0.6f);
  }
  st.WindowRounding = 0; st.ChildRounding = 4; st.FrameRounding = 4; st.PopupRounding = 5;
  st.GrabRounding = 3; st.TabRounding = 4; st.ScrollbarRounding = 6;
  st.ScrollbarSize = 12; st.FramePadding = ImVec2(10, 6); st.ItemSpacing = ImVec2(8, 7);
  st.WindowPadding = ImVec2(16, 14); st.CellPadding = ImVec2(10, 7); st.PopupBorderSize = 1; st.FrameBorderSize = 0;
  st.FontScaleMain = g.uiScale;
}

}  // namespace

void set_mono_font(void* f) { g_mono = (ImFont*)f; }
void on_drop(int count, const char** paths) { on_drop_impl(count, paths); }

void init(GLFWwindow* w) {
  g_window = w;
  instances().load();
  accounts().load();
  reload_themes();
  pal::sig = global_settings().theme + "#" + std::to_string(g_themesRev);
  pal::set_target(compute_palette(find_theme(global_settings().theme)), false);
  apply_style();
  ensure_manifest();
  {
    fs::path exe = self_exe();
    if (fs::path ai = appimage_path(); !ai.empty()) {
      std::error_code ec; fs::remove(fs::path(ai.string() + ".old"), ec);
      g_upd.canInstall = dir_writable(ai.parent_path());
    } else if (!exe.empty()) { cleanup_old_files(exe.parent_path()); g_upd.canInstall = dir_writable(exe.parent_path()); }
  }
  if (global_settings().checkUpdates) check_launcher_update(false);
  auto& g = global_settings();
  if (!g.lastInstance.empty() && instances().find(g.lastInstance)) g_selInst = g.lastInstance;
}

// 0 = nothing to animate (sleep until an event), otherwise the frame rate to aim for.
int redraw_fps() {
  if (g_animLive) return 60;
  if (g_page == Page::Skin && (g_skin.autoRotate || g_skin.walk)) return 60;
  if (!active_jobs().empty()) return 30;
  if (g_page == Page::Console && g_consoleSel >= 0 && g_consoleSel < (int)g_sessions.size() && !g_sessions[g_consoleSel]->hidden && !g_sessions[g_consoleSel]->st->exited) return 30;
  if (g_toast.size() && ImGui::GetTime() < g_toastUntil) return 30;
  if (IconCache::get().pending() > 0) return 30;
  return 0;
}

bool wants_redraw() { return redraw_fps() > 0; }

// ---------- Discord Rich Presence ----------
void update_discord_presence() {
  static std::string startedId;
  static const int64_t appStart = now_s();
  const auto& g = global_settings();
  std::string id = discord_client_id();
  const bool want = g.discordPresence && !id.empty();
  if (want && startedId != id) { discord().start(id); startedId = id; }
  else if (!want && !startedId.empty()) { discord().set(DiscordActivity()); discord().stop(); startedId.clear(); return; }
  if (startedId.empty()) return;
  DiscordActivity a;
  a.active = true;
  a.largeImage = "logo";
  a.largeText = "Lumex Launcher";
  std::shared_ptr<Session> run;
  for (auto& s : g_sessions) if (!s->st->exited) run = s;   // the newest running game
  if (run) {
    a.startTime = run->started;
    Instance* inst = instances().find(run->instId);
    if (g.discordShowInstance && inst) {
      a.details = "Playing " + inst->name;
      a.state = "Minecraft " + inst->mcVersion + (inst->loader == Loader::Vanilla ? "" : std::string(" - ") + loader_label(inst->loader));
    } else {
      a.details = "Playing Minecraft";
    }
  } else {
    a.details = "In the launcher";
    a.startTime = appStart;
  }
  discord().set(a);
}

// ---------- first-run welcome wizard ----------
struct Welcome { int step = 0; bool open = false, decided = false, hasImport = false, imported = false; } g_welcome;

void finish_welcome(bool createInstance) {
  global_settings().firstRunDone = true;
  g_settingsDirty = true;
  g_welcome = Welcome(); g_welcome.decided = true;
  if (createInstance) g_new.open = true;
  ImGui::CloseCurrentPopup();
}

void draw_welcome() {
  auto& gs = global_settings();
  if (!g_welcome.decided) {
    g_welcome.decided = true;
    if (gs.firstRunDone) return;
    if (!instances().all().empty() || !accounts().all().empty()) { gs.firstRunDone = true; g_settingsDirty = true; return; }   // existing user
    g_welcome.open = true;
    ext_scan();
    g_welcome.hasImport = !g_ext.cands.empty();
  }
  if (g_welcome.open) { ImGui::OpenPopup(tr("Welcome")); g_welcome.open = false; }
  ImGui::SetNextWindowSizeConstraints(ImVec2(540, 0), ImVec2(540, FLT_MAX));
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (!ImGui::BeginPopupModal(tr("Welcome"), nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) return;

  const int kSteps = g_welcome.hasImport ? 4 : 3;
  const int kind = (!g_welcome.hasImport && g_welcome.step >= 2) ? g_welcome.step + 1 : g_welcome.step;   // 0 lang, 1 account, 2 import, 3 done
  // step dots
  {
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (int i = 0; i < kSteps; i++) dl->AddCircleFilled(ImVec2(p.x + 6 + i * 18, p.y + 6), 4.f, i == g_welcome.step ? col32(pal::accent) : col32(pal::border));
    ImGui::Dummy(ImVec2(0, 16));
  }
  const float W = ImGui::GetContentRegionAvail().x;
  bool next = false, back = false;
  switch (kind) {
    case 0: {
      ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.6f);
      ImGui::TextUnformatted(tr("Welcome to Lumex Launcher"));
      ImGui::PopFont();
      ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + W);
      ImGui::TextDisabled("%s", tr("Let's get you playing in three quick steps. You can change everything later in Settings."));
      ImGui::PopTextWrapPos();
      section(tr("Language"));
      static std::vector<Language> langs = i18n_available(i18n_dirs());
      std::string curName = gs.language.empty() ? std::string(tr("System default")) : gs.language;
      for (auto& l : langs) if (l.code == gs.language) curName = l.name;
      ImGui::SetNextItemWidth(260);
      if (ImGui::BeginCombo("##wlang", curName.c_str())) {
        if (ImGui::Selectable(tr("System default"), gs.language.empty())) { gs.language.clear(); i18n_set(system_language(), i18n_dirs()); g_settingsDirty = true; }
        for (auto& l : langs)
          if (ImGui::Selectable((l.name + "##wl" + l.code).c_str(), l.code == gs.language)) { gs.language = l.code; i18n_set(l.code, i18n_dirs()); g_settingsDirty = true; }
        ImGui::EndCombo();
      }
      section(tr("Theme"));
      bool dark = gs.theme != "light";
      if (dark ? accent_button(tr("Dark"), ImVec2(120, 32)) : fit_button(tr("Dark"), ImVec2(120, 32))) { gs.theme = "dark"; g_settingsDirty = true; }
      ImGui::SameLine(0, 8);
      if (!dark ? accent_button(tr("Light"), ImVec2(120, 32)) : fit_button(tr("Light"), ImVec2(120, 32))) { gs.theme = "light"; g_settingsDirty = true; }
      break;
    }
    case 1: {
      ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.6f);
      ImGui::TextUnformatted(tr("Add your account"));
      ImGui::PopFont();
      if (!accounts().all().empty()) {
        const Account* sel = accounts().find(gs.selectedAccount);
        if (!sel) sel = &accounts().all()[0];
        ImGui::Spacing();
        ImGui::TextColored(col(pal::accent), "%s", trs("Signed in as %s", sel->name).c_str());
        break;
      }
      ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + W);
      ImGui::TextDisabled("%s", tr("Sign in with Microsoft to play online, or pick an offline name for singleplayer."));
      ImGui::PopTextWrapPos();
      section(tr("Microsoft account"));
      bool busy = g_ms.job && !g_ms.job->done;
      if (!busy) {
        if (gs.msClientId.empty()) ImGui::BeginDisabled();
        if (accent_button(tr("Sign in with Microsoft"), ImVec2(220, 34))) start_ms_login();
        if (gs.msClientId.empty()) ImGui::EndDisabled();
      } else {
        std::lock_guard<std::mutex> l(g_ms.m);
        if (g_ms.haveCode) {
          ImGui::Text("%s", tr("1.  Open"));
          ImGui::SameLine();
          ImGui::TextColored(col(pal::blue), "%s", g_ms.dc.verificationUri.c_str());
          ImGui::SameLine();
          if (ghost_button(tr("Open in browser"))) open_url(g_ms.dc.verificationUri);
          ImGui::Text("%s", tr("2.  Enter this code:"));
          ImGui::SameLine();
          ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.5f);
          ImGui::TextColored(col(pal::accent), "%s", g_ms.dc.userCode.c_str());
          ImGui::PopFont();
          ImGui::SameLine();
          if (ghost_button(tr("Copy"))) ImGui::SetClipboardText(g_ms.dc.userCode.c_str());
          ImGui::TextDisabled("%s", tr("Waiting for you to finish signing in..."));
        } else ImGui::TextDisabled("%s", tr("Contacting Microsoft..."));
        if (ghost_button(tr("Cancel"))) g_ms.cancel = true;
      }
      section(tr("Offline account"));
      ImGui::SetNextItemWidth(300);
      ImGui::InputTextWithHint("##woff", tr("Nickname (3-16: letters, digits, _)"), &g_newOffline);
      ImGui::SameLine();
      bool valid = AccountStore::valid_offline_name(g_newOffline);
      if (!valid) ImGui::BeginDisabled();
      if (accent_button(tr("Add"), ImVec2(70, 0))) {
        std::string id = accounts().add_offline(g_newOffline);
        if (!id.empty()) { gs.selectedAccount = id; g_settingsDirty = true; g_newOffline.clear(); }
      }
      if (!valid) ImGui::EndDisabled();
      if (!g_newOffline.empty() && !valid) ImGui::TextColored(col(pal::warn), "%s", tr("Name must be 3-16 characters: letters, digits or underscore."));
      break;
    }
    case 2: {
      ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.6f);
      ImGui::TextUnformatted(tr("Bring your instances"));
      ImGui::PopFont();
      ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + W);
      ImGui::TextDisabled("%s", tr("We found instances from other launchers. Pick the ones to copy over; the originals stay untouched."));
      ImGui::PopTextWrapPos();
      ImGui::Spacing();
      draw_ext_list(210);
      break;
    }
    default: {
      ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.6f);
      ImGui::TextUnformatted(tr("You're all set"));
      ImGui::PopFont();
      ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + W);
      ImGui::TextDisabled("%s", instances().all().empty() ? tr("Create your first instance: pick a Minecraft version and, if you like, a mod loader. Mods and modpacks can be added from inside it.")
                                                          : tr("Your instances are in the list. Select one and press Launch; the game files download on the first start."));
      ImGui::PopTextWrapPos();
      ImGui::Spacing();
      if (accounts().all().empty()) ImGui::TextColored(col(pal::warn), "%s", tr("No account yet. You can add one later on the Accounts page."));
      break;
    }
  }

  ImGui::Dummy(ImVec2(0, 14));
  ImGui::Separator();
  ImGui::Dummy(ImVec2(0, 8));
  const float bw = 120.f;
  if (g_welcome.step == 0) { if (ghost_button(tr("Skip"), ImVec2(bw, 0))) finish_welcome(false); }
  else if (ghost_button(tr("Back"), ImVec2(bw, 0))) back = true;
  ImGui::SameLine();
  float rx = ImGui::GetContentRegionMax().x - bw * (g_welcome.step == kSteps - 1 ? 1.6f : 1.f);
  if (rx > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(rx);
  if (g_welcome.step == kSteps - 1) {
    bool have = !instances().all().empty();
    if (accent_button(have ? tr("Finish") : tr("Create instance"), ImVec2(bw * 1.6f, 0))) finish_welcome(!have);
  } else if (kind == 2) {
    bool any = ext_selected_count() > 0;
    if (accent_button(any ? tr("Import") : tr("Skip for now"), ImVec2(bw, 0))) { if (any) ext_import_selected(); next = true; }
  } else if (accent_button(kind == 1 && accounts().all().empty() ? tr("Skip for now") : tr("Next"), ImVec2(bw, 0))) next = true;
  if (next) g_welcome.step++;
  if (back) g_welcome.step--;
  ImGui::EndPopup();
}

void frame() {
  account_time_update();
  update_discord_presence();
  pump_icons();
  g_animLive = false;
  {
    const bool anim = global_settings().animations;
    std::string sig = g_tedit.active ? "edit#" + std::to_string(g_tedit.rev) : global_settings().theme + "#" + std::to_string(g_themesRev);
    if (sig != pal::sig) {
      pal::sig = sig;
      pal::set_target(compute_palette(g_tedit.active ? g_tedit.t : find_theme(global_settings().theme)), anim && !g_tedit.active);
      apply_style(); g_animLive = true;
    } else if (pal::step(ImGui::GetIO().DeltaTime, anim)) { apply_style(); g_animLive = true; }
  }
  ImGuiViewport* vp = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(vp->WorkPos);
  ImGui::SetNextWindowSize(vp->WorkSize);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
  ImGui::Begin("root", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar(2);
  int lines = status_lines();
  float barH = lines * (ImGui::GetFrameHeight() + 4) + 10;

  ImGui::PushStyleColor(ImGuiCol_ChildBg, col(pal::side));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.f);
  ImGui::BeginChild("toolbar", ImVec2(0, 66), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor();
  draw_toolbar();
  ImGui::EndChild();

  bool fullPage = g_page == Page::Instances || g_page == Page::Instance;
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, fullPage ? ImVec2(0, 0) : ImVec2(26, 20));
  ImGui::BeginChild("main", ImVec2(0, -barH), ImGuiChildFlags_AlwaysUseWindowPadding, fullPage ? ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse : 0);
  ImGui::PopStyleVar();
  // page transition: short slide + fade (the fade is a bg-coloured veil drawn on top of the page area)
  static size_t lastKey = (size_t)-1;
  static float pageT = 1.f;
  size_t pageKey = (size_t)g_page * 1000 + (g_page == Page::Instance ? (size_t)g_instTab * 10 + std::hash<std::string>{}(g_selInst) % 9 : 0);
  if (lastKey == (size_t)-1) lastKey = pageKey;
  if (pageKey != lastKey) { lastKey = pageKey; pageT = global_settings().animations ? 0.f : 1.f; }
  if (pageT < 1.f) { pageT = std::min(1.f, pageT + ImGui::GetIO().DeltaTime * 6.f); g_animLive = true; }
  float ease = 1.f - (1.f - pageT) * (1.f - pageT);
  if (pageT < 1.f) ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (1.f - ease) * 10.f);
  switch (g_page) {
    case Page::Instances: draw_instances_page(); break;
    case Page::Instance: draw_instance_page(); break;
    case Page::Accounts: draw_accounts_page(); break;
    case Page::Skin: draw_skin_page(); break;
    case Page::Console: draw_console_page(); break;
    case Page::Settings: draw_settings_page(); break;
  }
  draw_java_picker();
  draw_crash_dialog();
  draw_update_dialog();
  if (pageT < 1.f) {
    ImVec2 a = ImGui::GetWindowPos(), b = a + ImGui::GetWindowSize();
    ImDrawList* fg = ImGui::GetForegroundDrawList();
    fg->PushClipRect(a, b, true);
    fg->AddRectFilled(a, b, col32(pal::bg, (1.f - ease) * 0.9f));
    fg->PopClipRect();
  }
  ImGui::EndChild();

  ImGui::PushStyleColor(ImGuiCol_ChildBg, col(pal::side));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14, 5));
  ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.f);
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8, 4));
  ImGui::BeginChild("status", ImVec2(0, barH), ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
  ImGui::PopStyleVar(3);
  ImGui::PopStyleColor();
  draw_status_bar();
  ImGui::EndChild();
  draw_welcome();
  draw_ext_popup();
  draw_new_instance_popup();
  ImGui::End();

  if (g_settingsDirty && !ImGui::IsAnyItemActive()) {
    global_settings().lastInstance = g_selInst;
    global_settings().save();
    g_settingsDirty = false;
  }
}

void shutdown() {
  global_settings().lastInstance = g_selInst;
  global_settings().save();
  for (auto& s : g_sessions) if (s->proc && !s->st->exited) s->proc->kill();
  for (auto& s : g_sessions) s->proc.reset();  // waits for the process, joins reader threads
  g_ms.cancel = true;
  join_all_jobs();
  IconCache::get().shutdown();
}

}  // namespace ftl::ui
