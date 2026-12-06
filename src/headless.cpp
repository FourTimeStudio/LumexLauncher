// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "headless.hpp"

#include <atomic>
#include <chrono>
#include <thread>
#include <cstdio>
#include <fstream>
#include <mutex>

#include "auth.hpp"
#include "instance.hpp"
#include "launch.hpp"
#include "process.hpp"
#include "settings.hpp"

#ifdef _WIN32
#include <windows.h>
#endif

namespace ftl {

static int64_t now_s() { return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }

HeadlessArgs parse_headless_args(const std::vector<std::string>& args) {
  HeadlessArgs a;
  for (size_t i = 0; i < args.size(); i++) {
    if (args[i] == "--launch" && i + 1 < args.size()) { a.launch = true; a.instance = args[++i]; }
    else if (args[i].rfind("--launch=", 0) == 0) { a.launch = true; a.instance = args[i].substr(9); }
    else if (args[i] == "--account" && i + 1 < args.size()) a.account = args[++i];
    else if (args[i].rfind("--account=", 0) == 0) a.account = args[i].substr(10);
  }
  if (a.instance.empty()) a.launch = false;
  return a;
}

std::string find_instance_id(const std::string& idOrName) {
  if (idOrName.empty()) return "";
  if (instances().find(idOrName)) return idOrName;
  std::string want = lower(idOrName), found;
  for (auto& i : instances().all()) {
    if (lower(i.name) != want) continue;
    if (!found.empty()) return "";   // two instances share the name: refuse to guess
    found = i.id;
  }
  return found;
}

static void show_error(const std::string& msg) {
  fprintf(stderr, "%s\n", msg.c_str());
#ifdef _WIN32
  int n = MultiByteToWideChar(CP_UTF8, 0, msg.c_str(), -1, nullptr, 0);
  std::wstring w((size_t)std::max(n, 1), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, msg.c_str(), -1, w.data(), n);
  MessageBoxW(nullptr, w.c_str(), L"Lumex Launcher", MB_OK | MB_ICONERROR);
#endif
}

int run_headless_launch(const HeadlessArgs& a) {
  { std::error_code ec; fs::create_directories(paths().root, ec); }
  std::ofstream log(paths().root / "last-launch.log", std::ios::trunc | std::ios::binary);
  std::mutex lm;
  auto put = [&](const std::string& s) { std::lock_guard<std::mutex> l(lm); log << s << "\n"; log.flush(); };
  try {
    instances().load();
    accounts().load();
    std::string id = find_instance_id(a.instance);
    if (id.empty()) { show_error("Instance not found (or the name is ambiguous): " + a.instance); return 1; }
    Instance copy = *instances().find(id);

    Account acc;
    bool have = false;
    if (!a.account.empty()) {
      for (auto& x : accounts().all()) if (x.name == a.account || x.id == a.account) { acc = x; have = true; break; }
      if (!have) { show_error("Account not found: " + a.account); return 1; }
    } else {
      const Account* p = nullptr;
      if (!copy.settings.accountId.empty()) p = accounts().find(copy.settings.accountId);
      if (!p) p = accounts().find(global_settings().selectedAccount);
      if (!p && !accounts().all().empty()) p = &accounts().all()[0];
      if (!p) { show_error("No account yet. Open Lumex Launcher once and add one."); return 1; }
      acc = *p;
    }

    std::string err;
    if (!account_refresh_if_needed(acc, global_settings().msClientId, &err)) { show_error("Sign-in failed: " + err); return 1; }

    Progress prog;
    std::atomic<bool> stop{false};
    std::thread watcher([&] {
      std::string last;
      while (!stop) {
        std::string m = prog.get_msg();
        if (m != last) { put("[" + std::to_string(int(prog.frac * 100)) + "%] " + m); last = m; }
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
      }
    });
    LaunchPlan plan;
    try { plan = prepare_launch(copy, acc, global_settings(), &prog); }
    catch (...) { stop = true; watcher.join(); throw; }
    stop = true;
    watcher.join();

    // Same bookkeeping the window does: remember the resolved version and refreshed tokens.
    if (Instance* i = instances().find(id)) { i->versionId = copy.versionId; i->lastPlayed = now_s(); i->save(); }
    if (Account* a2 = accounts().find(acc.id)) { *a2 = acc; accounts().save(); }

    if (!plan.preLaunch.empty()) {
      int rc = run_shell(plan.preLaunch, plan.cwd, [&](const std::string& l) { put("[pre-launch] " + l); });
      if (rc != 0) { show_error("Pre-launch command failed (exit " + std::to_string(rc) + ")"); return 1; }
    }
    ProcSpec spec{plan.argv, plan.cwd, plan.env};
    Process proc;
    std::atomic<int> code{-1};
    int64_t started = now_s();
    if (!proc.start(spec, [&](const std::string& l) { put(l); }, [&](int c) { code = c; }, &err)) { show_error("Could not start the game: " + err); return 1; }
    proc.wait();
    if (Instance* i = instances().find(id)) { i->playTimeSec += std::max<int64_t>(0, now_s() - started); i->save(); }
    if (!plan.postExit.empty()) run_shell(plan.postExit, plan.cwd, [&](const std::string& l) { put("[post-exit] " + l); });
    put("game exited with code " + std::to_string(code.load()));
    if (code != 0) show_error("The game closed with an error (code " + std::to_string(code.load()) + ").\nLog: " + (paths().root / "last-launch.log").u8string());
    return code == 0 ? 0 : 1;
  } catch (const std::exception& e) {
    put(std::string("error: ") + e.what());
    show_error(e.what());
    return 1;
  }
}

}  // namespace ftl
