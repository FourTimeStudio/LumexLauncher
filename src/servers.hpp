// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Server list of an instance (servers.dat, NBT) and the Minecraft "server list ping" for status / latency.
#pragma once
#include "instance.hpp"

namespace ftl {

// ---- minimal NBT (enough to read and rewrite servers.dat without losing unknown fields) ----
struct Nbt {
  enum Type : uint8_t { End = 0, Byte, Short, Int, Long, Float, Double, ByteArray, String, List, Compound, IntArray, LongArray };
  Type type = End;
  int64_t num = 0;                  // Byte/Short/Int/Long
  double real = 0;                  // Float/Double
  std::string str;                  // String (modified UTF-8 bytes) / raw payload of the array types (incl. count)
  Type elemType = End;              // List
  std::vector<Nbt> items;           // List
  std::vector<std::pair<std::string, Nbt>> fields;   // Compound, in file order
  Nbt* find(const std::string& key);
  const Nbt* find(const std::string& key) const;
};
bool nbt_parse(const std::string& data, Nbt& root, std::string* rootName = nullptr);
std::string nbt_serialize(const Nbt& root, const std::string& rootName = "");

// ---- servers.dat ----
struct ServerEntry {
  std::string name, ip;
  bool hidden = false;
  Nbt raw;   // the original compound (icon, acceptTextures, ...) so a rewrite keeps what we do not understand
};
std::vector<ServerEntry> parse_servers_dat(const std::string& data);   // empty on garbage
std::string serialize_servers_dat(const std::vector<ServerEntry>& servers);
fs::path servers_dat_path(const Instance& inst);
std::vector<ServerEntry> read_servers(const Instance& inst);
bool write_servers(const Instance& inst, const std::vector<ServerEntry>& servers);   // keeps a servers.dat_old backup like the game

// ---- status ping ----
struct ServerStatus {
  bool ok = false;
  int latencyMs = -1;
  int online = 0, max = 0;
  std::string motd, version, error;
};
std::string motd_plain_text(const json& description);           // string or chat component -> plain text, colour codes removed
ServerStatus parse_status_json(const std::string& jsonText);    // pure (tested): fills everything but latency
std::string status_request_packets(const std::string& host, int port);   // handshake + status request, ready to send
ServerStatus ping_server(const std::string& host, int port, int timeoutMs = 4000);   // blocking; run on a worker thread

}  // namespace ftl
