// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "discord.hpp"

#include <chrono>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace ftl {

std::string discord_frame(uint32_t op, const std::string& json) {
  std::string o(8, '\0');
  uint32_t len = (uint32_t)json.size();
  for (int i = 0; i < 4; i++) { o[i] = (char)((op >> (8 * i)) & 0xFF); o[4 + i] = (char)((len >> (8 * i)) & 0xFF); }
  return o + json;
}

bool discord_take_frame(std::string& buf, uint32_t& op, std::string& json, bool* bad) {
  if (bad) *bad = false;
  if (buf.size() < 8) return false;
  uint32_t len = 0;
  op = 0;
  for (int i = 0; i < 4; i++) { op |= (uint32_t)(uint8_t)buf[i] << (8 * i); len |= (uint32_t)(uint8_t)buf[4 + i] << (8 * i); }
  if (len > (1u << 20)) { if (bad) *bad = true; return false; }
  if (buf.size() < 8 + (size_t)len) return false;
  json = buf.substr(8, len);
  buf.erase(0, 8 + (size_t)len);
  return true;
}

json discord_set_activity(const DiscordActivity& a, int pid, const std::string& nonce) {
  json args = {{"pid", pid}};
  if (a.active) {
    json act = json::object();
    auto cut = [](std::string s) { if (s.size() > 120) s = s.substr(0, 120); return s; };   // Discord limits lines to 128 chars
    if (!a.details.empty()) act["details"] = cut(a.details);
    if (!a.state.empty()) act["state"] = cut(a.state);
    if (a.startTime > 0) act["timestamps"] = {{"start", a.startTime}};
    if (!a.largeImage.empty()) {
      act["assets"] = {{"large_image", a.largeImage}};
      if (!a.largeText.empty()) act["assets"]["large_text"] = cut(a.largeText);
    }
    args["activity"] = act;
  }   // no "activity" key clears the status
  return {{"cmd", "SET_ACTIVITY"}, {"args", args}, {"nonce", nonce}};
}

std::vector<std::string> discord_ipc_candidates() {
  std::vector<std::string> out;
#ifdef _WIN32
  for (int i = 0; i < 10; i++) out.push_back("\\\\.\\pipe\\discord-ipc-" + std::to_string(i));
#else
  std::vector<std::string> bases;
  for (const char* v : {"XDG_RUNTIME_DIR", "TMPDIR", "TMP", "TEMP"})
    if (const char* e = getenv(v)) if (*e) bases.push_back(e);
  bases.push_back("/tmp");
  std::vector<std::string> dirs;
  for (auto& b : bases) {
    dirs.push_back(b);
    dirs.push_back(b + "/app/com.discordapp.Discord");        // Flatpak
    dirs.push_back(b + "/snap.discord");                      // Snap
  }
  for (auto& d : dirs)
    for (int i = 0; i < 10; i++) out.push_back(d + "/discord-ipc-" + std::to_string(i));
#endif
  return out;
}

// ---------------- transport ----------------
namespace {
struct Conn {
#ifdef _WIN32
  HANDLE h = INVALID_HANDLE_VALUE;
  bool open(const std::string& path) {
    h = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    return h != INVALID_HANDLE_VALUE;
  }
  bool write(const std::string& d) { DWORD n = 0; return WriteFile(h, d.data(), (DWORD)d.size(), &n, nullptr) && n == d.size(); }
  // Waits up to timeoutMs for data; returns bytes read, 0 = nothing yet, -1 = closed.
  int read(char* buf, int cap, int timeoutMs) {
    auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    for (;;) {
      DWORD avail = 0;
      if (!PeekNamedPipe(h, nullptr, 0, nullptr, &avail, nullptr)) return -1;
      if (avail) { DWORD n = 0; if (!ReadFile(h, buf, (DWORD)std::min<int>(cap, (int)avail), &n, nullptr)) return -1; return (int)n; }
      if (std::chrono::steady_clock::now() >= end) return 0;
      Sleep(20);
    }
  }
  void close() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); h = INVALID_HANDLE_VALUE; }
#else
  int fd = -1;
  bool open(const std::string& path) {
    if (path.size() >= sizeof(sockaddr_un::sun_path)) return false;
    fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return false;
    sockaddr_un a{};
    a.sun_family = AF_UNIX;
    memcpy(a.sun_path, path.c_str(), path.size() + 1);
    timeval tv{2, 0};
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    if (connect(fd, (sockaddr*)&a, sizeof a) != 0) { ::close(fd); fd = -1; return false; }
    return true;
  }
  bool write(const std::string& d) {
    size_t off = 0;
    while (off < d.size()) {
      ssize_t n = send(fd, d.data() + off, d.size() - off, MSG_NOSIGNAL);
      if (n <= 0) return false;
      off += (size_t)n;
    }
    return true;
  }
  int read(char* buf, int cap, int timeoutMs) {
    timeval tv{timeoutMs / 1000, (timeoutMs % 1000) * 1000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    ssize_t n = recv(fd, buf, (size_t)cap, 0);
    if (n > 0) return (int)n;
    if (n == 0) return -1;
    return (errno == EAGAIN || errno == EWOULDBLOCK) ? 0 : -1;
  }
  void close() { if (fd >= 0) ::close(fd); fd = -1; }
#endif
};

int my_pid() {
#ifdef _WIN32
  return (int)GetCurrentProcessId();
#else
  return (int)getpid();
#endif
}
}  // namespace

// ---------------- worker ----------------
void DiscordRpc::start(const std::string& clientId, const std::string& ipcPath) {
  stop();
  if (clientId.empty()) return;
  clientId_ = clientId;
  ipcPath_ = ipcPath;
  { std::lock_guard<std::mutex> l(m_); quit_ = false; dirty_ = true; }
  running_ = true;
  th_ = std::thread([this] { run(); });
}

void DiscordRpc::stop() {
  if (!running_) return;
  { std::lock_guard<std::mutex> l(m_); quit_ = true; }
  cv_.notify_all();
  if (th_.joinable()) th_.join();
  running_ = false;
  connected_ = false;
}

void DiscordRpc::set(const DiscordActivity& a) {
  std::lock_guard<std::mutex> l(m_);
  if (want_ == a) return;
  want_ = a;
  dirty_ = true;
  cv_.notify_all();
}

void DiscordRpc::run() {
  Conn c;
  std::string rx;
  bool open = false;
  int nonce = 0;
  auto closeConn = [&] { c.close(); open = false; connected_ = false; rx.clear(); };
  auto wait = [&](int ms) {   // returns false when asked to quit
    std::unique_lock<std::mutex> l(m_);
    cv_.wait_for(l, std::chrono::milliseconds(ms), [&] { return quit_; });
    return !quit_;
  };
  while (true) {
    { std::lock_guard<std::mutex> l(m_); if (quit_) break; }
    if (!open) {
      std::vector<std::string> paths = ipcPath_.empty() ? discord_ipc_candidates() : std::vector<std::string>{ipcPath_};
      for (auto& p : paths) if (c.open(p)) { open = true; break; }
      if (open) {
        // handshake, then wait for READY
        bool ready = c.write(discord_frame(0, json{{"v", 1}, {"client_id", clientId_}}.dump()));
        auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (ready && std::chrono::steady_clock::now() < until) {
          char buf[2048];
          int n = c.read(buf, sizeof buf, 500);
          if (n < 0) { ready = false; break; }
          rx.append(buf, (size_t)n);
          uint32_t op; std::string js; bool bad = false;
          bool got = false;
          while (discord_take_frame(rx, op, js, &bad)) {
            json j = json::parse(js, nullptr, false);
            if (op == 1 && j.is_object() && j.value("evt", "") == "READY") got = true;
            if (op == 2) ready = false;   // closed by Discord
          }
          if (bad) ready = false;
          if (got) break;
          if (!ready) break;
          if (!got && n == 0 && std::chrono::steady_clock::now() >= until) ready = false;
          if (got) break;
        }
        if (!ready || rx.size() > 0xFFFFFF) { closeConn(); }
        else { connected_ = true; std::lock_guard<std::mutex> l(m_); dirty_ = true; }
      }
      if (!open) { if (!wait(ipcPath_.empty() ? 15000 : 500)) break; continue; }
    }
    // connected: push changes, drain replies, notice a closed pipe
    DiscordActivity a; bool send = false;
    { std::lock_guard<std::mutex> l(m_); if (dirty_) { a = want_; send = true; dirty_ = false; } }
    if (send && !c.write(discord_frame(1, discord_set_activity(a, my_pid(), std::to_string(++nonce)).dump()))) { closeConn(); { std::lock_guard<std::mutex> l(m_); dirty_ = true; } continue; }
    char buf[2048];
    int n = c.read(buf, sizeof buf, 200);
    if (n < 0) { closeConn(); { std::lock_guard<std::mutex> l(m_); dirty_ = true; } if (!wait(2000)) break; continue; }
    if (n > 0) {
      rx.append(buf, (size_t)n);
      uint32_t op; std::string js; bool bad = false;
      while (discord_take_frame(rx, op, js, &bad)) if (op == 2) { closeConn(); break; }
      if (bad) closeConn();
    }
    { std::unique_lock<std::mutex> l(m_); if (quit_) break; }
  }
  if (open) {
    // clear the status on the way out so it does not linger
    c.write(discord_frame(1, discord_set_activity(DiscordActivity(), my_pid(), "bye").dump()));
  }
  c.close();
  connected_ = false;
}

DiscordRpc& discord() {
  static DiscordRpc d;
  return d;
}

}  // namespace ftl
