// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Discord Rich Presence over the local Discord client's IPC pipe/socket (no network, no extra libraries).
// Needs a Discord application id (https://discord.com/developers/applications): build with -DLUMEX_DISCORD_CLIENT_ID=...
// or set "discordClientId" in settings.json. Without an id nothing is ever opened.
#pragma once
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include "util.hpp"

namespace ftl {

struct DiscordActivity {
  bool active = false;          // false = clear the status
  std::string details, state;   // two text lines
  int64_t startTime = 0;        // unix seconds, 0 = no timer
  std::string largeImage, largeText;   // asset key uploaded to the Discord application, optional
  bool operator==(const DiscordActivity& o) const {
    return active == o.active && details == o.details && state == o.state && startTime == o.startTime && largeImage == o.largeImage && largeText == o.largeText;
  }
};

// Pure (tested)
std::string discord_frame(uint32_t opcode, const std::string& json);   // [op u32 LE][len u32 LE][json]
// Takes one complete frame from the front of `buf`. False if more bytes are needed or the header is absurd (then `bad` is set).
bool discord_take_frame(std::string& buf, uint32_t& opcode, std::string& json, bool* bad = nullptr);
json discord_set_activity(const DiscordActivity& a, int pid, const std::string& nonce);   // the SET_ACTIVITY command
std::vector<std::string> discord_ipc_candidates();   // where the Discord client may listen, best first

class DiscordRpc {
 public:
  DiscordRpc() = default;
  ~DiscordRpc() { stop(); }
  // `ipcPath` overrides the search (tests). Safe to call again with a different id.
  void start(const std::string& clientId, const std::string& ipcPath = "");
  void stop();
  void set(const DiscordActivity& a);     // cheap; ignored when unchanged
  bool connected() const { return connected_; }

 private:
  void run();
  std::string clientId_, ipcPath_;
  std::thread th_;
  std::mutex m_;
  std::condition_variable cv_;
  DiscordActivity want_;
  bool dirty_ = false, quit_ = false;
  std::atomic<bool> connected_{false};
  bool running_ = false;
};

DiscordRpc& discord();

}  // namespace ftl
