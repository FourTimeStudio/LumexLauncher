// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "headless.hpp"

#include <atomic>
#include <chrono>
#include <thread>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>

#include "auth.hpp"
#include "instance.hpp"
#include "launch.hpp"
#include "process.hpp"
#include "settings.hpp"
#include "updater.hpp"

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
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


#ifdef _WIN32
// Small always-on-top status window so a shortcut launch gives visible feedback while the game is prepared.
namespace {
struct Splash {
  std::thread th;
  std::mutex m;
  std::wstring text = L"Starting...";
  HWND hwnd = nullptr;
  std::atomic<bool> quit{false};
  static LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    Splash* s = (Splash*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (msg == WM_PAINT && s) {
      PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
      RECT r; GetClientRect(h, &r);
      HBRUSH bg = CreateSolidBrush(RGB(24, 24, 27)); FillRect(dc, &r, bg); DeleteObject(bg);
      SetBkMode(dc, TRANSPARENT); SetTextColor(dc, RGB(235, 235, 240));
      HFONT f = CreateFontW(-16, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
      HGDIOBJ old = SelectObject(dc, f);
      std::wstring t; { std::lock_guard<std::mutex> l(s->m); t = s->text; }
      RECT tr = r; tr.left += 16; tr.right -= 16;
      DrawTextW(dc, L"Lumex Launcher", -1, &tr, DT_LEFT | DT_TOP | DT_SINGLELINE);
      SetTextColor(dc, RGB(160, 160, 170)); tr.top += 30;
      DrawTextW(dc, t.c_str(), -1, &tr, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_END_ELLIPSIS);
      SelectObject(dc, old); DeleteObject(f);
      EndPaint(h, &ps); return 0;
    }
    if (msg == WM_CLOSE) return 0;   // closing the splash must not look like cancelling the launch
    return DefWindowProcW(h, msg, w, l);
  }
  void start() {
    th = std::thread([this] {
      WNDCLASSW wc{}; wc.lpfnWndProc = proc; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"LumexSplash";
      wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1));
      RegisterClassW(&wc);
      int w = 360, h = 96;
      int x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2, y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;
      hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, wc.lpszClassName, L"Lumex Launcher", WS_POPUP | WS_BORDER | WS_VISIBLE, x, y, w, h, nullptr, nullptr, wc.hInstance, nullptr);
      if (!hwnd) return;
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)this);
      MSG msg;
      while (!quit) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        Sleep(30);
      }
      DestroyWindow(hwnd);
    });
  }
  void set(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w((size_t)std::max(n, 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    { std::lock_guard<std::mutex> l(m); text = w.c_str(); }
    if (hwnd) InvalidateRect(hwnd, nullptr, TRUE);
  }
  void stop() { quit = true; if (th.joinable()) th.join(); }
  ~Splash() { stop(); }
};
}  // namespace
#else
namespace { struct Splash { void start() {} void set(const std::string&) {} void stop() {} }; }
#endif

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
  Splash splash; splash.start();
  auto put = [&](const std::string& s) { std::lock_guard<std::mutex> l(lm); log << s << "\n"; log.flush(); };
  try {
    instances().load();
    accounts().load();
    std::string id = find_instance_id(a.instance);
    if (id.empty()) { splash.stop(); show_error("Instance not found (or the name is ambiguous): " + a.instance); return 1; }
    Instance copy = *instances().find(id);

    Account acc;
    bool have = false;
    if (!a.account.empty()) {
      for (auto& x : accounts().all()) if (x.name == a.account || x.id == a.account) { acc = x; have = true; break; }
      if (!have) { splash.stop(); show_error("Account not found: " + a.account); return 1; }
    } else {
      const Account* p = nullptr;
      if (!copy.settings.accountId.empty()) p = accounts().find(copy.settings.accountId);
      if (!p) p = accounts().find(global_settings().selectedAccount);
      if (!p && !accounts().all().empty()) p = &accounts().all()[0];
      if (!p) { splash.stop(); show_error("No account yet. Open Lumex Launcher once and add one."); return 1; }
      acc = *p;
    }

    std::string err;
    splash.set("Signing in...");
    if (!account_refresh_if_needed(acc, global_settings().msClientId, &err)) { splash.stop(); show_error("Sign-in failed: " + err); return 1; }

    Progress prog;
    std::atomic<bool> stop{false};
    std::thread watcher([&] {
      std::string last;
      while (!stop) {
        std::string m = prog.get_msg();
        if (m != last) { splash.set(m + " (" + std::to_string(int(prog.frac * 100)) + "%)"); put("[" + std::to_string(int(prog.frac * 100)) + "%] " + m); last = m; }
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
      if (rc != 0) { splash.stop(); show_error("Pre-launch command failed (exit " + std::to_string(rc) + ")"); return 1; }
    }
    splash.set("Starting the game...");
    ProcSpec spec{plan.argv, plan.cwd, plan.env};
    Process proc;
    std::atomic<int> code{-1};
    int64_t started = now_s();
    if (!proc.start(spec, [&](const std::string& l) { put(l); }, [&](int c) { code = c; }, &err)) { splash.stop(); show_error("Could not start the game: " + err); return 1; }
    std::this_thread::sleep_for(std::chrono::seconds(4));   // let the game window appear before the splash goes away
    splash.stop();
    proc.wait();
    if (Instance* i = instances().find(id)) { i->playTimeSec += std::max<int64_t>(0, now_s() - started); i->save(); }
    if (!plan.postExit.empty()) run_shell(plan.postExit, plan.cwd, [&](const std::string& l) { put("[post-exit] " + l); });
    put("game exited with code " + std::to_string(code.load()));
    if (code != 0) show_error("The game closed with an error (code " + std::to_string(code.load()) + ").\nLog: " + (paths().root / "last-launch.log").u8string());
    return code == 0 ? 0 : 1;
  } catch (const std::exception& e) {
    put(std::string("error: ") + e.what());
    splash.stop();
    show_error(std::string(e.what()) + "\nLog: " + (paths().root / "last-launch.log").u8string());
    return 1;
  }
}

std::string create_desktop_shortcut(const std::string& id, const std::string& name, std::string* err) {
  fs::path exePath = appimage_path().empty() ? self_exe() : appimage_path();   // an AppImage must be started via its own file, not the temp mount
  std::string exe = exePath.u8string();
  std::string safe;
  for (char ch : name) safe += (strchr("\\/:*?\"<>|", ch) || (unsigned char)ch < 32) ? '_' : ch;
  if (safe.empty()) safe = id;
#ifdef _WIN32
  PWSTR desk = nullptr;
  if (FAILED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &desk))) { if (err) *err = "cannot find the Desktop folder"; return ""; }
  fs::path dir = desk; CoTaskMemFree(desk);
  fs::path lnk = dir / fs::u8path(safe + " - Lumex.lnk");
  HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  IShellLinkW* sl = nullptr;
  std::string res;
  if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void**)&sl))) {
    sl->SetPath(exePath.wstring().c_str());
    std::wstring args = L"--launch \"" + fs::u8path(id).wstring() + L"\"";
    sl->SetArguments(args.c_str());
    sl->SetWorkingDirectory(exePath.parent_path().wstring().c_str());
    sl->SetIconLocation(exePath.wstring().c_str(), 0);
    sl->SetDescription(L"Launch this instance with Lumex Launcher");
    IPersistFile* pf = nullptr;
    if (SUCCEEDED(sl->QueryInterface(IID_IPersistFile, (void**)&pf))) {
      if (SUCCEEDED(pf->Save(lnk.wstring().c_str(), TRUE))) res = lnk.u8string();
      else if (err) *err = "cannot write " + lnk.u8string();
      pf->Release();
    }
    sl->Release();
  } else if (err) *err = "cannot create the shortcut object";
  if (SUCCEEDED(co)) CoUninitialize();
  return res;
#else
  const char* home = getenv("HOME");
  if (!home) { if (err) *err = "HOME is not set"; return ""; }
  fs::path dir = fs::path(home) / "Desktop";
  std::error_code ec;
  if (!fs::is_directory(dir, ec)) dir = fs::path(home) / ".local/share/applications";
  fs::create_directories(dir, ec);
  fs::path f = dir / (safe + ".desktop");
  std::ofstream o(f, std::ios::binary);
  if (!o) { if (err) *err = "cannot write " + f.string(); return ""; }
  o << "[Desktop Entry]\nType=Application\nName=" << name << "\nComment=Launch with Lumex Launcher\nExec=\"" << exe << "\" --launch \"" << id << "\"\nTerminal=false\nCategories=Game;\n";
  o.close();
  fs::permissions(f, fs::perms::owner_exec | fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::add, ec);
  return f.string();
#endif
}

}  // namespace ftl
