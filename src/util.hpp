// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Lumex Launcher - utility layer: strings, files, hashing, logging, jobs, paths.
#pragma once
// windows.h (pulled in by curl/winsock too) defines min/max macros that break std::min/std::max.
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#endif
#include <atomic>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>
#include <nlohmann/json.hpp>

namespace ftl {
namespace fs = std::filesystem;
using json = nlohmann::json;

constexpr const char* kAppName = "LumexLauncher";
constexpr const char* kOldAppName = "FTLauncher";  // data folder used before the rename (migrated on start)
// Public Azure app (client) id; not a secret.
constexpr const char* kDefaultMsClientId = "cb8a51d2-8935-4eeb-8484-cb15108c50bf";
constexpr const char* kAppVersion = "0.1.5";

// ---------- strings ----------
std::string lower(std::string s);
std::string trim(const std::string& s);
std::string replace_all(std::string s, const std::string& from, const std::string& to);
std::vector<std::string> split(const std::string& s, char sep);
std::vector<std::string> split_args(const std::string& s);  // shell-like, honours "quotes"
std::string url_encode(const std::string& s);
bool starts_with(const std::string& s, const std::string& p);
bool ends_with(const std::string& s, const std::string& p);

// ---------- hashing / ids ----------
std::string sha1_hex(const std::string& data);
std::string sha1_file(const fs::path& p);  // "" on error
std::string md5_raw(const std::string& data);  // 16 raw bytes
std::string offline_uuid(const std::string& name);  // dashless, same as vanilla "OfflinePlayer:<name>"
std::string random_hex(size_t bytes);
std::string dash_uuid(const std::string& dashless);
std::string undash_uuid(std::string s);

// ---------- files ----------
bool read_file(const fs::path& p, std::string& out);
bool write_file(const fs::path& p, const std::string& data);  // atomic (tmp + rename)
json load_json(const fs::path& p, const json& fallback = json::object());
bool save_json(const fs::path& p, const json& j);

// ---------- platform ----------
std::string os_name();    // "linux" | "windows" | "osx"
std::string os_arch();    // "x64" | "aarch64" | "x86"
char cp_sep();            // ':' or ';'
void open_url(const std::string& url);
// Turns raw errors ("network error for https://...: Could not resolve host", "HTTP 429 from ...") into one short
// sentence for the user. Returns "" when the text is not a recognised network error (show it as it is then).
std::string friendly_network_error(const std::string& raw);
fs::path default_data_root();
// Portable mode: a file "portable.txt" next to the program means "keep all data in <program folder>/data".
// Returns that folder, or an empty path when portable mode is not requested.
fs::path portable_root(const fs::path& exeDir);

// ---------- logging / console buffer ----------
class LogBuffer {
 public:
  explicit LogBuffer(size_t cap = 20000) : cap_(cap) {}
  void push(const std::string& line);
  void clear();
  uint64_t version() const { return ver_.load(); }
  std::vector<std::string> snapshot() const;
  size_t size() const;
  std::string all() const;
 private:
  size_t cap_;
  mutable std::mutex m_;
  std::deque<std::string> lines_;
  std::atomic<uint64_t> ver_{0};
};
LogBuffer& launcher_log();
void log_info(const std::string& s);
void log_warn(const std::string& s);
void log_error(const std::string& s);

// ---------- progress / jobs ----------
struct Progress {
  std::atomic<float> frac{0};
  std::atomic<bool> cancel{false};
  void set_msg(const std::string& m) { std::lock_guard<std::mutex> l(mm); msg = m; }
  std::string get_msg() const { std::lock_guard<std::mutex> l(mm); return msg; }
 private:
  mutable std::mutex mm;
  std::string msg;
};

struct Job {
  std::string title;
  Progress prog;
  std::atomic<bool> done{false};
  std::mutex m;
  std::string error;  // empty on success
  std::function<void(Job&)> onFinish;  // runs on the UI thread via pump_jobs()
  std::string get_error() { std::lock_guard<std::mutex> l(m); return error; }
  void set_error(const std::string& e) { std::lock_guard<std::mutex> l(m); error = e; }
};
using JobPtr = std::shared_ptr<Job>;
// Runs fn on a worker thread. Exceptions become job errors.
JobPtr start_job(const std::string& title, std::function<void(Job&)> fn,
                 std::function<void(Job&)> onFinish = nullptr);
void pump_jobs();                       // call from UI thread each frame
std::vector<JobPtr> active_jobs();      // snapshot of unfinished jobs
void join_all_jobs();                   // used at shutdown / by the CLI

// ---------- paths ----------
struct Paths {
  fs::path root;
  fs::path instances() const { return root / "instances"; }
  fs::path versions() const { return root / "versions"; }
  fs::path libraries() const { return root / "libraries"; }
  fs::path assets() const { return root / "assets"; }
  fs::path runtimes() const { return root / "runtimes"; }
  fs::path cache() const { return root / "cache"; }
  fs::path skins() const { return root / "cache" / "skins"; }
  fs::path config() const { return root / "settings.json"; }
  fs::path accounts() const { return root / "accounts.json"; }
};
Paths& paths();
void init_paths(const fs::path& root);

}  // namespace ftl
