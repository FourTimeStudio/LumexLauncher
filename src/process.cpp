// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include "process.hpp"

#include <cstring>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace ftl {

#ifdef _WIN32
// ------------------------------------------------------------------ Windows (not tested in CI here)
struct Process::Impl {
  HANDLE proc = nullptr, readPipe = nullptr;
};
static std::wstring widen(const std::string& s) {
  if (s.empty()) return L"";
  int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
  std::wstring w(n, 0);
  MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
  return w;
}
static std::wstring quote_arg(const std::string& a) {
  std::wstring w = widen(a);
  if (!w.empty() && w.find_first_of(L" \t\"") == std::wstring::npos) return w;
  std::wstring o = L"\"";
  size_t bs = 0;
  for (wchar_t c : w) {
    if (c == L'\\') { bs++; continue; }
    if (c == L'"') { o.append(bs * 2 + 1, L'\\'); o += L'"'; }
    else { o.append(bs, L'\\'); o += c; }
    bs = 0;
  }
  o.append(bs * 2, L'\\');
  o += L'"';
  return o;
}
bool Process::start(const ProcSpec& spec, std::function<void(const std::string&)> onLine, std::function<void(int)> onExit, std::string* err) {
  SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
  HANDLE rd, wr;
  if (!CreatePipe(&rd, &wr, &sa, 0)) { if (err) *err = "CreatePipe failed"; return false; }
  SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
  STARTUPINFOW si{};
  si.cb = sizeof si;
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdOutput = si.hStdError = wr;
  // The launcher may have no console, in which case GetStdHandle gives an invalid handle and
  // CreateProcess fails with ERROR_INVALID_HANDLE. Always give the game an inheritable NUL stdin.
  SECURITY_ATTRIBUTES nsa{sizeof nsa, nullptr, TRUE};
  HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &nsa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  si.hStdInput = nul;
  std::wstring cmd;
  for (auto& a : spec.argv) { if (!cmd.empty()) cmd += L' '; cmd += quote_arg(a); }
  for (auto& [k, v] : spec.env) SetEnvironmentVariableW(widen(k).c_str(), widen(v).c_str());
  PROCESS_INFORMATION pi{};
  std::wstring cwd = widen(spec.cwd.string());
  BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, cwd.empty() ? nullptr : cwd.c_str(), &si, &pi);
  DWORD lastErr = GetLastError();
  CloseHandle(wr);
  if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
  if (!ok) {
    CloseHandle(rd);
    if (err) {
      char msg[256] = {0};
      FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, lastErr, 0, msg, sizeof msg - 1, nullptr);
      std::string m = msg;
      while (!m.empty() && (m.back() == '\n' || m.back() == '\r' || m.back() == ' ')) m.pop_back();
      *err = "CreateProcess failed (" + std::to_string(lastErr) + (m.empty() ? "" : ": " + m) + ")";
    }
    return false;
  }
  CloseHandle(pi.hThread);
  impl_ = new Impl{pi.hProcess, rd};
  running_ = true;
  Impl* im = impl_;
  reader_ = std::thread([this, im, onLine, onExit]() {
    std::string buf, line;
    char tmp[4096];
    DWORD n;
    while (ReadFile(im->readPipe, tmp, sizeof tmp, &n, nullptr) && n > 0) {
      buf.append(tmp, n);
      size_t pos;
      while ((pos = buf.find('\n')) != std::string::npos) {
        line = buf.substr(0, pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (onLine) onLine(line);
        buf.erase(0, pos + 1);
      }
    }
    if (!buf.empty() && onLine) onLine(buf);
    WaitForSingleObject(im->proc, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(im->proc, &code);
    running_ = false;
    if (onExit) onExit((int)code);
  });
  return true;
}
void Process::kill(bool) { if (impl_ && running_) TerminateProcess(impl_->proc, 1); }
void Process::wait() { if (reader_.joinable()) reader_.join(); }
Process::~Process() {
  kill(true);
  wait();
  if (impl_) { CloseHandle(impl_->proc); CloseHandle(impl_->readPipe); delete impl_; }
}
int run_shell(const std::string& cmd, const fs::path& cwd, std::function<void(const std::string&)> onLine) {
  ProcSpec s;
  s.argv = {"cmd.exe", "/C", cmd};
  s.cwd = cwd;
  return run_sync(s, onLine);
}

#else
// ------------------------------------------------------------------ POSIX
struct Process::Impl {
  pid_t pid = -1;
  int fd = -1;
};

bool Process::start(const ProcSpec& spec, std::function<void(const std::string&)> onLine, std::function<void(int)> onExit, std::string* err) {
  if (spec.argv.empty()) { if (err) *err = "empty command"; return false; }
  int pfd[2];
  if (pipe(pfd) != 0) { if (err) *err = "pipe failed"; return false; }
  // Build everything the child needs before fork (no allocation after fork).
  std::vector<char*> argv;
  for (auto& a : spec.argv) argv.push_back(const_cast<char*>(a.c_str()));
  argv.push_back(nullptr);
  std::string cwd = spec.cwd.string();
  std::vector<std::string> envs;
  for (auto& [k, v] : spec.env) envs.push_back(k + "=" + v);

  int errpipe[2];
  if (pipe(errpipe) != 0) { close(pfd[0]); close(pfd[1]); if (err) *err = "pipe failed"; return false; }
  fcntl(errpipe[1], F_SETFD, FD_CLOEXEC);

  pid_t pid = fork();
  if (pid < 0) {
    close(pfd[0]); close(pfd[1]); close(errpipe[0]); close(errpipe[1]);
    if (err) *err = "fork failed";
    return false;
  }
  if (pid == 0) {
    setpgid(0, 0);
    dup2(pfd[1], 1);
    dup2(pfd[1], 2);
    close(pfd[0]); close(pfd[1]); close(errpipe[0]);
    if (!cwd.empty() && chdir(cwd.c_str()) != 0) { int e = errno; (void)!write(errpipe[1], &e, sizeof e); _exit(127); }
    for (auto& e : envs) putenv(const_cast<char*>(e.c_str()));
    execvp(argv[0], argv.data());
    int e = errno;
    (void)!write(errpipe[1], &e, sizeof e);
    _exit(127);
  }
  close(pfd[1]);
  close(errpipe[1]);
  int childErr = 0;
  ssize_t n = read(errpipe[0], &childErr, sizeof childErr);
  close(errpipe[0]);
  if (n == (ssize_t)sizeof childErr) {  // exec failed
    close(pfd[0]);
    int st;
    waitpid(pid, &st, 0);
    if (err) *err = std::string("cannot start '") + spec.argv[0] + "': " + strerror(childErr);
    return false;
  }
  impl_ = new Impl{pid, pfd[0]};
  running_ = true;
  Impl* im = impl_;
  reader_ = std::thread([this, im, onLine, onExit]() {
    std::string buf;
    char tmp[4096];
    ssize_t r;
    while ((r = read(im->fd, tmp, sizeof tmp)) > 0 || (r < 0 && errno == EINTR)) {
      if (r < 0) continue;
      buf.append(tmp, (size_t)r);
      size_t pos;
      while ((pos = buf.find('\n')) != std::string::npos) {
        std::string line = buf.substr(0, pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (onLine) onLine(line);
        buf.erase(0, pos + 1);
      }
    }
    if (!buf.empty() && onLine) onLine(buf);
    int st = 0;
    waitpid(im->pid, &st, 0);
    int code = WIFEXITED(st) ? WEXITSTATUS(st) : (WIFSIGNALED(st) ? 128 + WTERMSIG(st) : -1);
    running_ = false;
    if (onExit) onExit(code);
  });
  return true;
}
void Process::kill(bool force) {
  if (impl_ && running_) ::kill(-impl_->pid, force ? SIGKILL : SIGTERM);
}
void Process::wait() { if (reader_.joinable()) reader_.join(); }
Process::~Process() {
  if (impl_ && running_) {
    ::kill(-impl_->pid, SIGTERM);
    // give it a moment, then force
    for (int i = 0; i < 30 && running_; i++) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    if (running_) ::kill(-impl_->pid, SIGKILL);
  }
  wait();
  if (impl_) { close(impl_->fd); delete impl_; }
}
int run_shell(const std::string& cmd, const fs::path& cwd, std::function<void(const std::string&)> onLine) {
  ProcSpec s;
  s.argv = {"/bin/sh", "-c", cmd};
  s.cwd = cwd;
  return run_sync(s, onLine);
}
#endif

int run_sync(const ProcSpec& spec, std::function<void(const std::string&)> onLine, std::string* err) {
  Process p;
  std::atomic<int> code{-1};
  if (!p.start(spec, onLine, [&](int c) { code = c; }, err)) return -1;
  p.wait();
  return code;
}

}  // namespace ftl
