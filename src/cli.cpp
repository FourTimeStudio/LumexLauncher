// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// ftl-cli: headless front-end to the same core as the GUI. Handy for scripting and for testing without a display.
#include <csignal>
#include <iostream>

#include "auth.hpp"
#include "java.hpp"
#include "launch.hpp"
#include "loaders.hpp"
#include "mods.hpp"
#include "mojang.hpp"
#include "process.hpp"
#include "skin.hpp"

using namespace ftl;

static void usage() {
  std::cout <<
      "ftl-cli [--root DIR] <command>\n"
      "  versions [--snapshots]                   list Minecraft versions\n"
      "  loader-versions <fabric|forge|neoforge> <mc>\n"
      "  create <name> <mc> [fabric|forge|neoforge <loader-version>]\n"
      "  list                                      list instances\n"
      "  account-add <name>                        add an offline account\n"
      "  accounts                                  list accounts\n"
      "  launch <instance-id> [account-name]       install what is missing and start the game\n"
      "  java <major>                              download the managed Java runtime\n"
      "  search <modrinth|curseforge> <query> [mc] [loader]\n"
      "  install-mod <instance-id> <modrinth|curseforge> <project-id>\n"
      "  skin <nick> <out.png>                     fetch an Ely.by skin\n"
      "  command <instance-id> [account-name]      print the launch command without starting\n";
}

static Loader parse_loader(const std::string& s) { return loader_from_string(s); }

int main(int argc, char** argv) {
  std::vector<std::string> args(argv + 1, argv + argc);
  fs::path root = default_data_root();
  if (args.size() >= 2 && args[0] == "--root") { root = args[1]; args.erase(args.begin(), args.begin() + 2); }
  if (args.empty()) { usage(); return 1; }
  init_paths(root);
  global_settings().load();
  instances().load();
  accounts().load();
  const std::string cmd = args[0];
  try {
    if (cmd == "versions") {
      bool snaps = args.size() > 1 && args[1] == "--snapshots";
      for (auto& v : fetch_manifest()) if (v.type == "release" || snaps) std::cout << v.id << "  (" << v.type << ")\n";
    } else if (cmd == "loader-versions" && args.size() >= 3) {
      for (auto& v : loader_versions(parse_loader(args[1]), args[2])) std::cout << v << "\n";
    } else if (cmd == "create" && args.size() >= 3) {
      Loader l = args.size() >= 5 ? parse_loader(args[3]) : Loader::Vanilla;
      std::string id = instances().create(args[1], args[2], l, args.size() >= 5 ? args[4] : "");
      std::cout << "created " << id << "\n";
    } else if (cmd == "list") {
      for (auto& i : instances().all())
        std::cout << i.id << "\t" << i.name << "\t" << i.mcVersion << "\t" << loader_label(i.loader) << " " << i.loaderVersion << "\n";
    } else if (cmd == "account-add" && args.size() >= 2) {
      std::string id = accounts().add_offline(args[1], true);
      if (id.empty()) { std::cerr << "invalid name (3-16 chars, letters/digits/_)\n"; return 1; }
      std::cout << "added " << id << "\n";
    } else if (cmd == "accounts") {
      for (auto& a : accounts().all()) std::cout << a.id << "\t" << a.type << "\t" << a.name << "\t" << dash_uuid(a.uuid) << "\n";
    } else if (cmd == "java" && args.size() >= 2) {
      Progress p;
      std::cout << ensure_java(atoi(args[1].c_str()), &p) << "\n";
    } else if ((cmd == "launch" || cmd == "command") && args.size() >= 2) {
      Instance* inst = instances().find(args[1]);
      if (!inst) { std::cerr << "no such instance\n"; return 1; }
      Account acc;
      if (args.size() >= 3) {
        bool found = false;
        for (auto& a : accounts().all()) if (a.name == args[2]) { acc = a; found = true; }
        if (!found) { std::string id = accounts().add_offline(args[2], true); if (id.empty()) { std::cerr << "invalid account name\n"; return 1; } acc = *accounts().find(id); }
      } else if (!accounts().all().empty()) acc = accounts().all()[0];
      else { std::cerr << "no accounts; pass a name\n"; return 1; }
      std::string err;
      if (acc.is_ms() && !ms_refresh_if_needed(acc, global_settings().msClientId, &err)) { std::cerr << "login: " << err << "\n"; return 1; }
      Progress p;
      std::atomic<bool> stop{false};
      std::thread watcher([&] {
        std::string last;
        while (!stop) {
          std::string m = p.get_msg();
          if (m != last) { std::cerr << "[" << int(p.frac * 100) << "%] " << m << "\n"; last = m; }
          std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
      });
      LaunchPlan plan;
      try { plan = prepare_launch(*inst, acc, global_settings(), &p); } catch (...) { stop = true; watcher.join(); throw; }
      stop = true;
      watcher.join();
      if (cmd == "command") {
        for (auto& a : plan.argv) {
          std::string shown = a == acc.launch_token() && acc.is_ms() ? "<token>" : a;
          std::cout << shown << "\n";
        }
        return 0;
      }
      if (!plan.preLaunch.empty()) run_shell(plan.preLaunch, plan.cwd, [](const std::string& l) { std::cout << "[pre] " << l << "\n"; });
      ProcSpec spec{plan.argv, plan.cwd, plan.env};
      Process proc;
      std::atomic<int> code{-1};
      if (!proc.start(spec, [](const std::string& l) { std::cout << l << std::endl; }, [&](int c) { code = c; }, &err)) { std::cerr << err << "\n"; return 1; }
      proc.wait();
      std::cerr << "game exited with code " << code << "\n";
      if (!plan.postExit.empty()) run_shell(plan.postExit, plan.cwd, [](const std::string& l) { std::cout << "[post] " << l << "\n"; });
      return code;
    } else if (cmd == "search" && args.size() >= 3) {
      std::string mc = args.size() > 3 ? args[3] : "";
      Loader l = args.size() > 4 ? parse_loader(args[4]) : Loader::Vanilla;
      SearchResult r = args[1] == "curseforge"
                           ? search_curseforge(args[2], mc, l, 0, 10, ModSort::Downloads, global_settings().curseforgeKey)
                           : search_modrinth(args[2], mc, l, 0, 10, ModSort::Downloads);
      for (auto& h : r.hits) std::cout << h.id << "\t" << h.title << "\t" << h.downloads << " downloads\n";
    } else if (cmd == "install-mod" && args.size() >= 4) {
      Instance* inst = instances().find(args[1]);
      if (!inst) { std::cerr << "no such instance\n"; return 1; }
      auto files = install_mod(*inst, args[2] == "curseforge" ? ModSource::CurseForge : ModSource::Modrinth, args[3],
                               global_settings().curseforgeKey, nullptr);
      for (auto& f : files) std::cout << "installed " << f << "\n";
    } else if (cmd == "skin" && args.size() >= 3) {
      SkinImage img;
      std::string err;
      if (!elyby_fetch(args[1], img, &err)) { std::cerr << err << "\n"; return 1; }
      SkinView v;
      std::vector<uint8_t> px;
      render_skin(img, v, 256, 320, px);
      std::cout << "skin ok (" << (img.slim ? "slim" : "classic") << ")\n";
    } else {
      usage();
      return 1;
    }
  } catch (const std::exception& e) {
    std::cerr << "error: " << e.what() << "\n";
    return 1;
  }
  join_all_jobs();
  return 0;
}
