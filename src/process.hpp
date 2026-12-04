// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Child process with captured stdout+stderr (used for the game and for loader installers).
#pragma once
#include "util.hpp"

namespace ftl {

struct ProcSpec {
  std::vector<std::string> argv;
  fs::path cwd;
  std::map<std::string, std::string> env;  // added to the inherited environment
};

class Process {
 public:
  Process() = default;
  ~Process();
  Process(const Process&) = delete;
  Process& operator=(const Process&) = delete;

  // onLine is called from a reader thread for every output line; onExit with the exit code.
  bool start(const ProcSpec& spec, std::function<void(const std::string&)> onLine,
             std::function<void(int)> onExit, std::string* err);
  bool running() const { return running_.load(); }
  void kill(bool force = false);  // polite first (SIGTERM / TerminateProcess), force = SIGKILL
  void wait();

 private:
  struct Impl;
  Impl* impl_ = nullptr;
  std::atomic<bool> running_{false};
  std::thread reader_;
};

// Runs to completion, forwarding output lines. Returns exit code (-1 on spawn failure).
int run_sync(const ProcSpec& spec, std::function<void(const std::string&)> onLine, std::string* err = nullptr);
// Runs a shell command line (used for pre/post launch hooks). Returns exit code.
int run_shell(const std::string& cmd, const fs::path& cwd, std::function<void(const std::string&)> onLine);

}  // namespace ftl
