// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Offline unit tests for the pure/logic parts of the core (no network needed).
#include <cstdlib>
#include <iostream>

#include "archive.hpp"
#include "iconcache.hpp"
#include "java.hpp"
#include "crash.hpp"
#include "i18n.hpp"
#include "image.hpp"
#include "launch.hpp"
#include "loaders.hpp"
#include "modpack.hpp"
#include "mods.hpp"
#include "mojang.hpp"
#include "skin.hpp"
#include "theme.hpp"
#include "updater.hpp"
#include "headless.hpp"
#include "packs.hpp"
#include "packfiles.hpp"
#include "servers.hpp"
#include "secrets.hpp"
#include "discord.hpp"
#include "extimport.hpp"
#ifndef _WIN32
#include <sys/socket.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#endif
#include "worlds.hpp"

using namespace ftl;

static int failures = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { failures++; std::cerr << "FAIL " << __FILE__ << ":" << __LINE__ << "  " #c "\n"; } } while (0)
#define CHECK_EQ(a, b) do { checks++; auto _a = (a); auto _b = (b); if (!(_a == _b)) { failures++; std::cerr << "FAIL " << __FILE__ << ":" << __LINE__ << "  " #a " == " #b "  (got '" << _a << "' vs '" << _b << "')\n"; } } while (0)

static void test_strings_hash() {
  CHECK_EQ(sha1_hex("abc"), std::string("a9993e364706816aba3e25717850c26c9cd0d89d"));
  CHECK_EQ(sha1_hex(""), std::string("da39a3ee5e6b4b0d3255bfef95601890afd80709"));
  std::string md5 = md5_raw("");
  char hex[33];
  for (int i = 0; i < 16; i++) snprintf(hex + i * 2, 3, "%02x", (unsigned char)md5[i]);
  CHECK_EQ(std::string(hex), std::string("d41d8cd98f00b204e9800998ecf8427e"));
  CHECK_EQ(dash_uuid(offline_uuid("Notch")), std::string("b50ad385-829d-3141-a216-7e7d7539ba7f"));
  auto a = split_args("-Dfoo=bar \"-Dx=a b\" --flag 'q r'");
  CHECK_EQ(a.size(), (size_t)4);
  CHECK_EQ(a[1], std::string("-Dx=a b"));
  CHECK_EQ(a[3], std::string("q r"));
  CHECK_EQ(url_encode("a b&c"), std::string("a%20b%26c"));
  CHECK(AccountStore::valid_offline_name("Steve_1"));
  CHECK(!AccountStore::valid_offline_name("ab"));
  CHECK(!AccountStore::valid_offline_name("bad name"));
  auto env = parse_env("A=1\n# c\nB = two words \n\nbad");
  CHECK_EQ(env.size(), (size_t)2);
  CHECK_EQ(env["B"], std::string("two words"));
}

static void test_rules_libs() {
  Features f;
  json allowLinux = json::parse(R"([{"action":"allow","os":{"name":"linux"}}])");
  json denyOsx = json::parse(R"([{"action":"allow"},{"action":"disallow","os":{"name":"osx"}}])");
  CHECK_EQ(rules_allow(allowLinux, f), os_name() == "linux");
  CHECK_EQ(rules_allow(denyOsx, f), os_name() != "osx");
  CHECK(rules_allow(json::array(), f));
  json feat = json::parse(R"([{"action":"allow","features":{"has_custom_resolution":true}}])");
  CHECK(!rules_allow(feat, f));
  f.has_custom_resolution = true;
  CHECK(rules_allow(feat, f));
  CHECK_EQ(maven_path("net.fabricmc:fabric-loader:0.16.0"), std::string("net/fabricmc/fabric-loader/0.16.0/fabric-loader-0.16.0.jar"));
  CHECK_EQ(maven_path("org.lwjgl:lwjgl:3.3.3:natives-linux"), std::string("org/lwjgl/lwjgl/3.3.3/lwjgl-3.3.3-natives-linux.jar"));
  CHECK_EQ(maven_path("a.b:c:1.0@zip"), std::string("a/b/c/1.0/c-1.0.zip"));

  json merged = json::parse(R"({"libraries":[
      {"name":"org.ow2.asm:asm:9.3"},{"name":"foo:bar:1"},{"name":"org.ow2.asm:asm:9.6"}]})");
  auto libs = active_libraries(merged, f);
  CHECK_EQ(libs.size(), (size_t)2);
  CHECK_EQ(libs[0].value("name", ""), std::string("org.ow2.asm:asm:9.6"));  // later (loader) version wins, keeps position
  CHECK(neoforge_mc_version("21.1.172") == "1.21.1");
  CHECK(neoforge_mc_version("21.0.5-beta") == "1.21");
  CHECK(neoforge_mc_version("20.4.237") == "1.20.4");
}

static void test_launch_build() {
  fs::path tmp = fs::temp_directory_path() / ("ftl-test-" + random_hex(4));
  init_paths(tmp);
  // vanilla-style json with modern arguments
  json vanilla = json::parse(R"({
    "id":"1.21","type":"release","mainClass":"net.minecraft.client.main.Main",
    "assetIndex":{"id":"17"},"_vanillaId":"1.21",
    "arguments":{
      "game":["--username","${auth_player_name}","--version","${version_name}",
              {"rules":[{"action":"allow","features":{"has_custom_resolution":true}}],"value":["--width","${resolution_width}","--height","${resolution_height}"]},
              {"rules":[{"action":"allow","features":{"is_demo_user":true}}],"value":"--demo"}],
      "jvm":["-Djava.library.path=${natives_directory}","-cp","${classpath}"]},
    "libraries":[{"name":"com.example:lib:1.0","downloads":{"artifact":{"path":"com/example/lib/1.0/lib-1.0.jar","url":"x","sha1":"y"}}}]})");
  Instance inst;
  inst.id = "t"; inst.name = "t"; inst.mcVersion = "1.21"; inst.versionId = "1.21";
  Account acc;
  acc.type = "offline"; acc.name = "Notch"; acc.uuid = offline_uuid("Notch");
  GlobalSettings g;
  g.maxMemMB = 3000; g.minMemMB = 256; g.jvmArgs = "-XX:+UseG1GC"; g.wrapper = "gamemoderun"; g.width = 1000; g.height = 600;
  inst.settings.maxMemMB = 6144;           // per-instance override beats global
  inst.settings.gameArgs = "--quickPlayPath x";
  GlobalSettings eff = effective(g, inst.settings);
  CHECK_EQ(eff.maxMemMB, 6144);
  CHECK_EQ(eff.minMemMB, 256);
  LaunchPlan plan = build_launch(inst, eff, acc, vanilla, "/usr/bin/java", tmp / "natives");
  auto& a = plan.argv;
  auto has = [&](const std::string& s) { return std::find(a.begin(), a.end(), s) != a.end(); };
  CHECK_EQ(a[0], std::string("gamemoderun"));
  CHECK_EQ(a[1], std::string("/usr/bin/java"));
  CHECK(has("-Xmx6144M")); CHECK(has("-Xms256M")); CHECK(has("-XX:+UseG1GC"));
  CHECK(has("--width")); CHECK(has("1000")); CHECK(has("600"));
  CHECK(!has("--demo"));
  CHECK(has("Notch"));
  CHECK(has("net.minecraft.client.main.Main"));
  CHECK(a.back() == "x");
  bool cpOk = false;
  for (size_t i = 0; i + 1 < a.size(); i++)
    if (a[i] == "-cp" && a[i + 1].find("lib-1.0.jar") != std::string::npos && a[i + 1].find("1.21.jar") != std::string::npos) cpOk = true;
  CHECK(cpOk);
  // legacy minecraftArguments
  json legacy = json::parse(R"({"id":"1.8.9","mainClass":"net.minecraft.client.main.Main","minecraftArguments":"--username ${auth_player_name} --uuid ${auth_uuid} --accessToken ${auth_access_token} --userType ${user_type}","libraries":[],"assetIndex":{"id":"1.8"}})");
  inst.versionId = "1.8.9";
  LaunchPlan lp = build_launch(inst, eff, acc, legacy, "java", tmp / "n");
  bool tok = false, sz = false;
  for (size_t i = 0; i + 1 < lp.argv.size(); i++) {
    if (lp.argv[i] == "--accessToken" && lp.argv[i + 1] == "0") tok = true;
    if (lp.argv[i] == "--width" && lp.argv[i + 1] == "1000") sz = true;
  }
  CHECK(tok); CHECK(sz);
  CHECK(std::find(lp.argv.begin(), lp.argv.end(), "-Djava.library.path=" + (tmp / "n").string()) != lp.argv.end());
  fs::remove_all(tmp);
}

static void test_inherit_merge() {
  fs::path tmp = fs::temp_directory_path() / ("ftl-test-" + random_hex(4));
  init_paths(tmp);
  save_json(paths().versions() / "1.20.1" / "1.20.1.json", json::parse(R"({"id":"1.20.1","mainClass":"A","libraries":[{"name":"a:b:1"}],
     "arguments":{"game":["g1"],"jvm":["j1"]}})"));
  save_json(paths().versions() / "fab" / "fab.json", json::parse(R"({"id":"fab","inheritsFrom":"1.20.1","mainClass":"B","libraries":[{"name":"c:d:2"}],
     "arguments":{"game":["g2"],"jvm":["j2"]}})"));
  json m = resolve_version("fab", false);
  CHECK_EQ(m["mainClass"].get<std::string>(), std::string("B"));
  CHECK_EQ(m["libraries"].size(), (size_t)2);
  CHECK_EQ(m["arguments"]["game"].size(), (size_t)2);
  CHECK_EQ(m["_vanillaId"].get<std::string>(), std::string("1.20.1"));
  bool threw = false;
  try { resolve_version("../evil", false); } catch (...) { threw = true; }
  CHECK(threw);
  fs::remove_all(tmp);
}

static void test_archives() {
  fs::path tmp = fs::temp_directory_path() / ("ftl-test-" + random_hex(4));
  fs::create_directories(tmp / "src/sub");
  write_file(tmp / "src/hello.txt", "hello world");
  write_file(tmp / "src/sub/deep.txt", std::string(100000, 'x'));
  std::string cmd = "cd " + (tmp / "src").string() + " && tar czf ../a.tar.gz . && (command -v zip >/dev/null && zip -qr ../a.zip . || true)";
  if (std::system(cmd.c_str()) != 0) { std::cerr << "skip archive test (no tar)\n"; return; }
  std::string err;
  CHECK(untargz(tmp / "a.tar.gz", tmp / "out1", &err));
  std::string s;
  CHECK(read_file(tmp / "out1/hello.txt", s)); CHECK_EQ(s, std::string("hello world"));
  CHECK(read_file(tmp / "out1/sub/deep.txt", s)); CHECK_EQ(s.size(), (size_t)100000);
  if (fs::exists(tmp / "a.zip")) {
    CHECK(unzip(tmp / "a.zip", tmp / "out2", &err));
    CHECK(read_file(tmp / "out2/sub/deep.txt", s)); CHECK_EQ(s.size(), (size_t)100000);
    CHECK(zip_read_entry(tmp / "a.zip", "hello.txt", s)); CHECK_EQ(s, std::string("hello world"));
    CHECK(!zip_read_entry(tmp / "a.zip", "nope", s));
  }
  // path traversal must be refused
  std::string evil = "cd " + tmp.string() + " && mkdir -p ev && cd ev && python3 -c \"import tarfile,io;t=tarfile.open('../evil.tar.gz','w:gz');i=tarfile.TarInfo('../escaped.txt');i.size=2;t.addfile(i,io.BytesIO(b'hi'));t.close()\"";
  if (std::system(evil.c_str()) == 0) {
    CHECK(!untargz(tmp / "evil.tar.gz", tmp / "out3", &err));
    CHECK(!fs::exists(tmp / "escaped.txt"));
  }
  fs::remove_all(tmp);
}

static void test_mods_helpers() {
  CHECK(safe_mod_filename("sodium-0.5.jar"));
  CHECK(!safe_mod_filename("../x.jar"));
  CHECK(!safe_mod_filename("a/b.jar"));
  CHECK(!safe_mod_filename("evil.exe"));
  CHECK(!safe_mod_filename(".hidden.jar"));
  json f = json::parse(modrinth_facets("1.20.1", Loader::Fabric));
  CHECK_EQ(f.size(), (size_t)3);
  CHECK_EQ(f[2][0].get<std::string>(), std::string("categories:fabric"));
  CHECK_EQ(curseforge_loader_id(Loader::NeoForge), 6);

  fs::path tmp = fs::temp_directory_path() / ("ftl-test-" + random_hex(4));
  init_paths(tmp);
  Instance i; i.id = "m"; i.name = "m"; i.mcVersion = "1.20.1";
  fs::create_directories(i.modsDir());
  write_file(i.modsDir() / "a.jar", "not really a jar");
  CHECK(set_mod_enabled(i, "a.jar", false));
  auto l = list_installed_mods(i);
  CHECK_EQ(l.size(), (size_t)1);
  CHECK(!l[0].enabled);
  CHECK(set_mod_enabled(i, "a.jar.disabled", true));
  CHECK(fs::exists(i.modsDir() / "a.jar"));
  CHECK(!delete_mod(i, "../../etc/passwd"));
  CHECK(delete_mod(i, "a.jar"));
  fs::remove_all(tmp);
}

static void test_skin() {
  SkinImage d = default_skin(false);
  CHECK(d.valid());
  SkinView v;
  std::vector<uint8_t> img;
  render_skin(d, v, 200, 300, img);
  size_t opaque = 0;
  for (size_t i = 3; i < img.size(); i += 4) opaque += img[i] == 255;
  CHECK(opaque > 3000);          // the model is actually drawn
  CHECK(opaque < 200 * 300 / 2); // ...and does not fill the whole frame
  // back and front must differ
  std::vector<uint8_t> back;
  v.yaw = 3.14159f;
  render_skin(d, v, 200, 300, back);
  CHECK(back != img);
  // slim arms render narrower than classic
  SkinImage s = default_skin(true);
  v.yaw = 0; v.pitch = 0;
  std::vector<uint8_t> a, b;
  render_skin(d, v, 200, 300, a);
  render_skin(s, v, 200, 300, b);
  auto count = [](const std::vector<uint8_t>& x) { size_t n = 0; for (size_t i = 3; i < x.size(); i += 4) n += x[i] == 255; return n; };
  CHECK(count(b) < count(a));
  // PNG decode rejects garbage
  SkinImage junk;
  CHECK(!decode_skin_png("not a png", junk));
}

static void test_skin_overlay() {
  auto paint = [](SkinImage& s, int x0, int y0, int w, int h, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    for (int y = y0; y < y0 + h; y++)
      for (int x = x0; x < x0 + w; x++) {
        uint8_t* p = &s.rgba[((size_t)y * 64 + x) * 4];
        p[0] = r; p[1] = g; p[2] = b; p[3] = a;
      }
  };
  auto count = [](const std::vector<uint8_t>& px, int rmin, int rmax, int gmin, int gmax) {
    size_t n = 0;
    for (size_t i = 0; i < px.size(); i += 4)
      if (px[i + 3] == 255 && px[i] >= rmin && px[i] <= rmax && px[i + 1] >= gmin && px[i + 1] <= gmax) n++;
    return n;
  };
  // Classic: a pure red hat must appear only when overlays are enabled.
  SkinImage d = default_skin(false);
  paint(d, 32, 0, 32, 16, 255, 0, 0, 255);
  SkinView v; v.yaw = 0; v.pitch = 0; v.overlays = true;
  std::vector<uint8_t> on, off;
  render_skin(d, v, 200, 300, on);
  v.overlays = false;
  render_skin(d, v, 200, 300, off);
  CHECK(on != off);
  CHECK(count(on, 150, 255, 0, 70) > 500);
  CHECK_EQ(count(off, 150, 255, 0, 70), (size_t)0);
  // Slim: the same overlay must render with the narrower arms too.
  SkinImage s = default_skin(true);
  paint(s, 32, 0, 32, 16, 0, 255, 0, 255);
  v.overlays = true;
  std::vector<uint8_t> slim;
  render_skin(s, v, 200, 300, slim);
  CHECK(count(slim, 0, 70, 150, 255) > 500);
  // Semi-transparent overlays blend with the base instead of replacing it.
  SkinImage t = default_skin(false);
  paint(t, 32, 0, 32, 16, 255, 0, 0, 128);
  std::vector<uint8_t> blend;
  render_skin(t, v, 200, 300, blend);
  CHECK(count(blend, 150, 255, 0, 40) < count(on, 150, 255, 0, 40));
}


static std::string b64(const std::string& in) {
  static const std::string tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  int val = 0, bits = -8;
  for (unsigned char c : in) {
    if (c == '=') break;
    size_t p = tbl.find((char)c);
    if (p == std::string::npos) continue;
    val = (val << 6) + (int)p;
    bits += 6;
    if (bits >= 0) { out += (char)((val >> bits) & 0xFF); bits -= 8; }
  }
  return out;
}

static void test_images() {
  std::string png = b64("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP4z8DwHwAFAAH/q842iQAAAABJRU5ErkJggg==");
  Image img;
  CHECK(decode_image(png, img));
  CHECK_EQ(img.w, 1);
  CHECK_EQ(img.h, 1);
  CHECK(img.valid());
  CHECK(!decode_image("definitely not an image at all", img));
  CHECK(!decode_image("", img));
  // fit_square keeps aspect ratio and centres: a 4x2 opaque image in a 8x8 box becomes 8x4 centred
  Image wide;
  wide.w = 4; wide.h = 2; wide.rgba.assign(4 * 2 * 4, 255);
  Image sq = fit_square(wide, 8);
  CHECK_EQ(sq.w, 8);
  CHECK(sq.valid());
  auto alpha = [&](int x, int y) { return sq.rgba[((size_t)y * 8 + x) * 4 + 3]; };
  CHECK_EQ((int)alpha(4, 4), 255);  // centre filled
  CHECK_EQ((int)alpha(4, 0), 0);    // top padding transparent
  CHECK_EQ((int)alpha(4, 7), 0);    // bottom padding transparent
  // downscale averages: 2x2 checker of black/white opaque -> 1 px mid grey
  Image chk;
  chk.w = 2; chk.h = 2; chk.rgba = {0,0,0,255, 255,255,255,255, 255,255,255,255, 0,0,0,255};
  Image one = fit_square(chk, 1);
  CHECK(one.rgba[0] > 100 && one.rgba[0] < 160);
#ifdef FTL_HAVE_WEBP
  CHECK(webp_supported());
#endif
}

static void test_icon_entries() {
  fs::path tmp = fs::temp_directory_path() / ("ftl-test-" + random_hex(4));
  fs::create_directories(tmp);
  std::string script = R"PY(
import sys, zipfile
d = sys.argv[1]
z = zipfile.ZipFile(d + '/fab.jar', 'w')
z.writestr('fabric.mod.json', '{"id":"x","icon":{"16":"small.png","128":"big.png"}}')
z.close()
z = zipfile.ZipFile(d + '/fab2.jar', 'w')
z.writestr('fabric.mod.json', '{"id":"x","icon":"assets/x/icon.png"}')
z.close()
z = zipfile.ZipFile(d + '/forge.jar', 'w')
z.writestr('META-INF/mods.toml', 'modLoader="javafml"\nlogoFile="logo.png"\n')
z.close()
)PY";
  write_file(tmp / "mk.py", script);
  if (std::system(("python3 '" + (tmp / "mk.py").string() + "' '" + tmp.string() + "'").c_str()) != 0) {
    std::cerr << "skip icon entry test (no python3)\n";
    fs::remove_all(tmp);
    return;
  }
  CHECK_EQ(IconCache::jar_icon_entry(tmp / "fab.jar"), std::string("big.png"));
  CHECK_EQ(IconCache::jar_icon_entry(tmp / "fab2.jar"), std::string("assets/x/icon.png"));
  CHECK_EQ(IconCache::jar_icon_entry(tmp / "forge.jar"), std::string("logo.png"));
  CHECK_EQ(IconCache::jar_icon_entry(tmp / "missing.jar"), std::string(""));
  fs::remove_all(tmp);
}

static void test_modpack() {
  CHECK(safe_relative_path("mods/a.jar"));
  CHECK(!safe_relative_path("../x"));
  CHECK(!safe_relative_path("mods/../../x"));
  CHECK(!safe_relative_path("/etc/passwd"));
  CHECK(!safe_relative_path("C:\\x"));
  json idx = json::parse(R"({"formatVersion":1,"game":"minecraft","name":"Pack","versionId":"1",
    "dependencies":{"minecraft":"1.20.1","fabric-loader":"0.15.0"},
    "files":[{"path":"mods/a.jar","hashes":{"sha1":"abc"},"downloads":["https://cdn.example/a.jar"],"fileSize":10},
             {"path":"mods/server.jar","downloads":["https://x/s.jar"],"env":{"client":"unsupported"}}]})");
  MrpackInfo info;
  std::string err;
  CHECK(parse_mrpack_index(idx, info, &err));
  CHECK(info.loader == Loader::Fabric);
  CHECK_EQ(info.mcVersion, std::string("1.20.1"));
  CHECK_EQ(info.files.size(), (size_t)1);
  CHECK_EQ(info.files[0].sha1, std::string("abc"));
  json bad = idx; bad["files"][0]["path"] = "../evil.jar";
  CHECK(!parse_mrpack_index(bad, info, &err));
  json other = idx; other["dependencies"] = json::parse(R"({"minecraft":"1.20.1","liteloader":"1"})");
  CHECK(!parse_mrpack_index(other, info, &err));

  // export -> import round trip (no network: the pack has no downloadable files)
  fs::path tmp = fs::temp_directory_path() / ("ftl-test-mp-" + random_hex(4));
  init_paths(tmp);
  std::string id = instances().create("Round Trip", "1.20.1", Loader::Fabric, "0.15.0");
  Instance* inst = instances().find(id);
  write_file(inst->modsDir() / "m.jar", std::string(5000, 'x'));
  write_file(inst->modsDir() / "off.jar.disabled", "nope");
  write_file(inst->gameDir() / "config" / "c.toml", "a=1\n");
  fs::path out = tmp / "out" / "pack.mrpack";
  CHECK(export_mrpack(*inst, out, nullptr, &err));
  std::string got;
  CHECK(zip_read_entry(out, "overrides/mods/m.jar", got));
  CHECK_EQ(got.size(), (size_t)5000);
  CHECK(!zip_read_entry(out, "overrides/mods/off.jar.disabled", got));
  CHECK(zip_read_entry(out, "overrides/config/c.toml", got));
  CHECK_EQ(got, std::string("a=1\n"));
  Instance imported;
  CHECK(import_mrpack(out, nullptr, imported, &err));
  instances().adopt(imported);
  Instance* i2 = instances().find(imported.id);
  CHECK(i2 && i2->loader == Loader::Fabric && i2->loaderVersion == "0.15.0");
  CHECK(i2 && fs::exists(i2->modsDir() / "m.jar"));
  CHECK(i2 && fs::exists(i2->gameDir() / "config" / "c.toml"));
  CHECK(!import_mrpack(tmp / "missing.mrpack", nullptr, imported, &err));
  fs::remove_all(tmp);
}

static void test_updates() {
  json resp = json::parse(R"({
    "aaa":{"version_type":"release","version_number":"2.0","project_id":"P1","files":[{"primary":true,"filename":"a-2.0.jar","url":"https://cdn/a-2.0.jar","hashes":{"sha1":"bbb"}}]},
    "ccc":{"version_type":"release","version_number":"1.0","project_id":"P2","files":[{"primary":true,"filename":"c-1.0.jar","url":"https://cdn/c.jar","hashes":{"sha1":"ccc"}}]},
    "ddd":{"version_type":"beta","version_number":"3.0b","project_id":"P3","files":[{"primary":true,"filename":"d.jar","url":"https://cdn/d.jar","hashes":{"sha1":"eee"}}]},
    "fff":{"version_type":"release","version_number":"9","project_id":"P4","files":[{"primary":true,"filename":"../x.jar","url":"https://cdn/x.jar","hashes":{"sha1":"ggg"}}]}
  })");
  std::map<std::string, std::string> h = {{"aaa", "a-1.0.jar"}, {"ccc", "c-1.0.jar"}, {"ddd", "d.jar"}, {"fff", "f.jar"}};
  auto ups = parse_modrinth_updates(resp, h);
  CHECK_EQ(ups.size(), (size_t)1);
  if (!ups.empty()) {
    CHECK_EQ(ups[0].file, std::string("a-1.0.jar"));
    CHECK_EQ(ups[0].newFilename, std::string("a-2.0.jar"));
    CHECK_EQ(ups[0].sha1, std::string("bbb"));
  }
  CHECK(parse_modrinth_updates(json::array(), h).empty());
  CHECK(safe_mod_filename("pack.zip", ContentType::ResourcePack));
  CHECK(!safe_mod_filename("pack.jar", ContentType::Shader));
  CHECK(!safe_mod_filename("a.zip", ContentType::Mod));
  CHECK_EQ(std::string(content_dir(ContentType::Shader)), std::string("shaderpacks"));
  CHECK(modrinth_facets("1.21", Loader::Fabric, ContentType::ResourcePack).find("project_type:resourcepack") != std::string::npos);
  CHECK(modrinth_facets("1.21", Loader::Fabric, ContentType::ResourcePack).find("categories:fabric") == std::string::npos);
}

static void test_worlds() {
  CHECK(safe_entry_name("My World"));
  CHECK(!safe_entry_name("../x"));
  CHECK(!safe_entry_name("a/b"));
  CHECK(!safe_entry_name(""));
  fs::path tmp = fs::temp_directory_path() / ("ftl-test-w-" + random_hex(4));
  init_paths(tmp);
  std::string id = instances().create("W", "1.20.1", Loader::Vanilla, "");
  Instance* inst = instances().find(id);
  fs::path w = inst->gameDir() / "saves" / "Alpha";
  write_file(w / "level.dat", "lvl");
  write_file(w / "region" / "r.0.0.mca", std::string(3000, 'r'));
  write_file(w / "session.lock", "lock");
  write_file(inst->gameDir() / "saves" / "not-a-world" / "x.txt", "x");
  auto ws = list_worlds(*inst);
  CHECK_EQ(ws.size(), (size_t)1);
  CHECK(!ws.empty() && ws[0].name == "Alpha" && ws[0].sizeBytes >= 3000);
  std::string err;
  CHECK(!backup_world(*inst, "../Alpha", nullptr, &err));
  CHECK(!backup_world(*inst, "Nope", nullptr, &err));
  CHECK(backup_world(*inst, "Alpha", nullptr, &err));
  auto bs = list_backups(*inst);
  CHECK_EQ(bs.size(), (size_t)1);
  CHECK(!bs.empty() && bs[0].world == "Alpha");
  std::string as;
  CHECK(!bs.empty() && restore_backup(*inst, bs[0].file, &as, &err));
  CHECK_EQ(as, std::string("Alpha (restored)"));
  CHECK(fs::exists(inst->gameDir() / "saves" / "Alpha (restored)" / "region" / "r.0.0.mca"));
  CHECK(!fs::exists(inst->gameDir() / "saves" / "Alpha (restored)" / "session.lock"));
  CHECK(delete_world(*inst, "Alpha (restored)"));
  CHECK(!delete_world(*inst, "../saves"));
  CHECK(!bs.empty() && delete_backup(*inst, bs[0].file));
  CHECK(list_backups(*inst).empty());
  write_file(inst->gameDir() / "screenshots" / "a.png", "x");
  write_file(inst->gameDir() / "screenshots" / "b.txt", "x");
  CHECK_EQ(list_screenshots(*inst).size(), (size_t)1);
  fs::remove_all(tmp);
}

static void test_versions() {
  json mr = json::parse(R"([
    {"name":"Beta 2","version_number":"2.0-beta","version_type":"beta","date_published":"2025-05-01T10:00:00Z",
     "files":[{"url":"https://x/a.jar","filename":"a-2.0.jar","primary":true,"hashes":{"sha1":"aa"}}],
     "dependencies":[{"project_id":"P1","dependency_type":"required"},{"project_id":"P2","dependency_type":"optional"}]},
    {"name":"One","version_number":"1.0","version_type":"release","date_published":"2025-04-01T10:00:00Z",
     "files":[{"url":"https://x/b.txt","filename":"x.txt","primary":false},{"url":"https://x/b.jar","filename":"a-1.0.jar","primary":false}],"dependencies":[]},
    {"name":"Bad","version_number":"0","version_type":"release","files":[{"url":"https://x/e","filename":"../evil.jar","primary":true}]},
    {"name":"NoFiles","version_number":"9","files":[]}
  ])");
  auto v = parse_modrinth_versions(mr, "PX", ContentType::Mod);
  CHECK(v.size() == 2);
  CHECK(v[0].number == "2.0-beta" && v[0].type == "beta" && v[0].date == "2025-05-01");
  CHECK(v[0].file.sha1 == "aa" && v[0].file.projectId == "PX");
  CHECK(v[0].file.requiredDeps.size() == 1 && v[0].file.requiredDeps[0] == "P1");
  CHECK(v[1].file.filename == "a-1.0.jar");
  CHECK(parse_modrinth_versions(json::object(), "P", ContentType::Mod).empty());

  json cf = json::parse(R"({"data":[
    {"id":1234567,"displayName":"Old","fileName":"m-1.jar","releaseType":1,"fileDate":"2024-01-02T00:00:00Z","downloadUrl":"https://cdn/m-1.jar","hashes":[{"algo":1,"value":"h1"}],"dependencies":[]},
    {"id":1234999,"displayName":"New","fileName":"m-2.jar","releaseType":2,"fileDate":"2025-01-02T00:00:00Z","downloadUrl":null,"dependencies":[{"modId":77,"relationType":3},{"modId":78,"relationType":2}]}
  ]})");
  auto c = parse_curseforge_files(cf, "42", ContentType::Mod);
  CHECK(c.size() == 2);
  CHECK(c[0].name == "New" && c[0].type == "beta");   // newest first
  CHECK(c[0].file.url == "https://edge.forgecdn.net/files/1234/999/m-2.jar");
  CHECK(c[0].file.requiredDeps.size() == 1 && c[0].file.requiredDeps[0] == "77");
  CHECK(c[1].file.sha1 == "h1" && c[1].type == "release");
}

static void test_skin_upload() {
  std::string mp = build_multipart("BND", {{"variant", "slim"}}, "file", "skin.png", "image/png", std::string("\x89PNG\0\1", 6));
  CHECK(mp.find("--BND\r\nContent-Disposition: form-data; name=\"variant\"\r\n\r\nslim\r\n") == 0);
  CHECK(mp.find("name=\"file\"; filename=\"skin.png\"\r\nContent-Type: image/png\r\n\r\n") != std::string::npos);
  CHECK(mp.substr(mp.size() - 9) == "--BND--\r\n" || mp.substr(mp.size() - 11) == "\r\n--BND--\r\n");
  std::string err;
  CHECK(!validate_skin_png("hello", &err) && err.find("PNG") != std::string::npos);
  Account a; a.type = "offline";
  CHECK(!upload_skin_ms(a, "x", "", false, &err) && err.find("Microsoft") != std::string::npos);
}

static void test_quilt() {
  CHECK(loader_from_string("quilt") == Loader::Quilt);
  CHECK(std::string(loader_name(Loader::Quilt)) == "quilt" && std::string(loader_label(Loader::Quilt)) == "Quilt");
  CHECK(curseforge_loader_id(Loader::Quilt) == 5);
  json f = json::parse(modrinth_facets("1.20.1", Loader::Quilt, ContentType::Mod));
  CHECK(f.dump().find("categories:quilt") != std::string::npos && f.dump().find("categories:fabric") != std::string::npos);
  MrpackInfo info; std::string err;
  CHECK(parse_mrpack_index(json::parse(R"({"formatVersion":1,"game":"minecraft","name":"q","versionId":"1","files":[],"dependencies":{"minecraft":"1.20.1","quilt-loader":"0.26.0"}})"), info, &err));
  CHECK(info.loader == Loader::Quilt && info.loaderVersion == "0.26.0");
}

static void test_java_parse() {
  CHECK(parse_java_major("openjdk version \"1.8.0_392\" 2023-10-17\nOpenJDK Runtime") == 8);
  CHECK(parse_java_major("openjdk version \"17.0.9\" 2023-10-17") == 17);
  CHECK(parse_java_major("java version \"21\" 2023-09-19") == 21);
  CHECK(parse_java_major("openjdk version \"25-ea\" 2025-09-16") == 25);
  CHECK(parse_java_major("no java here") == 0 && parse_java_major("") == 0);
  CHECK(suggested_max_mem_mb(0) == 4096 && suggested_max_mem_mb(4096) == 2048 && suggested_max_mem_mb(16384) == 4096 && suggested_max_mem_mb(65536) == 8192);
  CHECK(suggested_max_mem_mb(12345) % 256 == 0);
}

static void test_i18n() {
  CHECK(std::string(tr("Install")) == "Install");   // no language loaded: the key itself
  auto t = i18n_parse(R"({"@language":"Test","Install":"Установить","Empty":"","Num":5,"Page %d":"Стр. %d"})");
  CHECK(t.size() == 3 && t["Install"] == "Установить" && !t.count("Empty") && !t.count("Num"));
  fs::path dir = fs::temp_directory_path() / ("ftl-test-lang-" + random_hex(4));
  fs::create_directories(dir);
  write_file(dir / "xx.json", R"({"@language":"Xish","Install":"Ins","Page %d":"P %d"})");
  write_file(dir / "bad.json", "not json");
  write_file(dir / "stub.json", R"({"@language":"Stub","Install":"Install","Page %d":"Page %d"})");
  auto langs = i18n_available({dir});
  CHECK(langs.size() >= 2 && langs[0].code == "en");
  bool foundXx = false;
  for (auto& l : langs) if (l.code == "xx" && l.name == "Xish") foundXx = true;
  CHECK(foundXx);
  bool foundStub = false;
  for (auto& l : langs) if (l.code == "stub" || l.code == "bad") foundStub = true;
  CHECK(!foundStub);                                              // unfinished stubs and broken files are hidden
  CHECK(i18n_translated_count(i18n_parse(R"({"@language":"x","A":"A","B":"b"})")) == 1);
  CHECK(i18n_set("xx", {dir}) && i18n_current() == "xx");
  CHECK(std::string(tr("Install")) == "Ins");
  CHECK(std::string(tr("Install##btn1")) == "Ins##btn1");        // widget id survives
  CHECK(std::string(tr("Page %d")) == "P %d");
  CHECK(std::string(tr("Unknown text")) == "Unknown text");      // untranslated stays English
  const char* keep = tr("Install");
  CHECK(i18n_set("en", {dir}) && std::string(tr("Install")) == "Install");
  CHECK(std::string(keep) == "Ins");                             // old pointers stay valid after a switch
  CHECK(!i18n_set("nope", {dir}) && i18n_current() == "en");
  CHECK(!i18n_set("bad", {dir}));
  CHECK(language_code_from_locale("ru_RU.UTF-8") == "ru" && language_code_from_locale("en-US") == "en");
  CHECK(language_code_from_locale("C") == "en" && language_code_from_locale("") == "en" && language_code_from_locale("uk_UA") == "uk");
  fs::remove_all(dir);
}

static void test_server_join() {
  auto a = parse_server_address("mc.example.com");
  CHECK(a.valid() && a.host == "mc.example.com" && a.port == 25565);
  a = parse_server_address("  play.me:19132 ");
  CHECK(a.valid() && a.host == "play.me" && a.port == 19132);
  a = parse_server_address("[::1]:2000");
  CHECK(a.valid() && a.host == "::1" && a.port == 2000);
  CHECK(parse_server_address("[::1]").port == 25565);
  CHECK(!parse_server_address("").valid() && !parse_server_address("host:").valid() && !parse_server_address("host:99999").valid());
  CHECK(!parse_server_address("bad host").valid() && !parse_server_address("a:b:c").valid() && !parse_server_address("host:0").valid());
  CHECK(!parse_server_address("x; rm -rf").valid());
}

static void test_mod_filter() {
  InstalledMod m; m.name = "Sodium"; m.file = "sodium-fabric-0.5.jar.disabled"; m.version = "0.5.8"; m.source = "Modrinth";
  CHECK(installed_mod_matches(m, "") && installed_mod_matches(m, "sod") && installed_mod_matches(m, "fabric"));
  CHECK(installed_mod_matches(m, "0.5.8") && installed_mod_matches(m, "modrin") && !installed_mod_matches(m, "lithium"));
}

static void test_cf_updates() {
  auto mk = [](const char* file, const char* date, const char* type) {
    ModVersion v; v.file.filename = file; v.date = date; v.type = type; return v;
  };
  std::vector<ModVersion> vs = {mk("m-3-beta.jar", "2025-03-01", "beta"), mk("m-2.jar", "2025-02-01", "release"), mk("m-1.jar", "2025-01-01", "release")};
  const ModVersion* u = pick_curseforge_update(vs, "m-1.jar");
  CHECK(u && u->file.filename == "m-2.jar");                  // beta skipped for a release install
  CHECK(pick_curseforge_update(vs, "m-2.jar") == nullptr);    // only a beta is newer
  u = pick_curseforge_update(vs, "m-2.jar");
  CHECK(!u);
  vs[1].type = "beta";
  std::vector<ModVersion> betas = {mk("b-2.jar", "2025-02-01", "beta"), mk("b-1.jar", "2025-01-01", "beta")};
  u = pick_curseforge_update(betas, "b-1.jar");
  CHECK(u && u->file.filename == "b-2.jar");                  // beta installs may move to betas
  CHECK(pick_curseforge_update(vs, "unknown.jar") == nullptr && pick_curseforge_update({}, "x.jar") == nullptr);
  CHECK(pick_curseforge_update(vs, "m-3-beta.jar") == nullptr);   // already newest
}

static bool has_finding(const std::vector<CrashFinding>& v, const std::string& id) {
  for (auto& f : v) if (f.id == id) return true;
  return false;
}

static void test_updater() {
  CHECK_EQ(sha256_hex("abc"), std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
  CHECK_EQ(sha256_hex(""), std::string("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
  CHECK_EQ(sha256_hex(std::string(1000, 'a')).size(), (size_t)64);
  std::vector<int> v; bool pre = false;
  CHECK(parse_version("v1.2.3", v, &pre) && v == std::vector<int>({1, 2, 3}) && !pre);
  CHECK(parse_version("0.2.0-beta.1", v, &pre) && v == std::vector<int>({0, 2, 0}) && pre);
  CHECK(!parse_version("", v) && !parse_version("latest", v) && !parse_version("1..2", v) && !parse_version("1.2.", v));
  CHECK(compare_versions("0.1.1", "0.1.0") > 0 && compare_versions("v0.1.0", "0.1.0") == 0);
  CHECK(compare_versions("0.10.0", "0.9.0") > 0 && compare_versions("1.0", "1.0.0") == 0);
  CHECK(compare_versions("1.0.0-rc1", "1.0.0") < 0 && compare_versions("1.0.1-rc1", "1.0.0") > 0);

  std::string want = update_asset_name();
  json rel = {{"tag_name", "v0.2.0"}, {"html_url", "https://github.com/x/y/releases/tag/v0.2.0"}, {"body", "Notes"},
              {"assets", json::array({{{"name", "other.zip"}, {"browser_download_url", "https://e/other"}},
                                      {{"name", want}, {"browser_download_url", "https://e/pkg"}, {"size", 1234},
                                       {"digest", "sha256:ABCDEF"}}})}};
  UpdateInfo u;
  CHECK(parse_release(rel, "0.1.0", u) && u.available && u.version == "0.2.0" && u.assetUrl == "https://e/pkg");
  CHECK(u.sha256 == "abcdef" && u.assetSize == 1234 && u.notes == "Notes");
  CHECK(parse_release(rel, "0.2.0", u) && !u.available);
  CHECK(parse_release(rel, "0.3.0", u) && !u.available);
  rel["prerelease"] = true;
  CHECK(parse_release(rel, "0.1.0", u) && !u.available);
  rel["prerelease"] = false; rel["assets"] = json::array();
  CHECK(parse_release(rel, "0.1.0", u) && !u.available);   // release without a package for this OS
  CHECK(!parse_release(json::object(), "0.1.0", u) && !parse_release(json{{"tag_name", "nightly"}}, "0.1.0", u));

  // stage + apply with a running-exe style swap, rollback on failure
  fs::path base = fs::temp_directory_path() / ("lumex-upd-" + random_hex(4));
  fs::path stage = base / "stage" / "Release", inst = base / "inst";
  fs::create_directories(stage / "lang"); fs::create_directories(inst / "lang");
  write_file(stage / "app.bin", "new"); write_file(stage / "lang" / "ru.json", "{new}"); write_file(stage / "lang" / "de.json", "{de}");
  write_file(inst / "app.bin", "old"); write_file(inst / "lang" / "ru.json", "{old}"); write_file(inst / "mine.txt", "keep");
  std::string err; std::string zipPath = (base / "pkg.zip").string();
  std::vector<ZipItem> items;
  items.push_back({"Release/app.bin", "new", {}}); items.push_back({"Release/lang/de.json", "{de}", {}});
  CHECK(zip_create(zipPath, items, &err));
  fs::path root;
  CHECK(stage_update(zipPath, "app.bin", root, &err) && root.filename() == "Release");
  CHECK(!stage_update(zipPath, "missing.exe", root, &err));
  CHECK(apply_update(stage, inst, &err));
  std::string c;
  read_file(inst / "app.bin", c); CHECK_EQ(c, std::string("new"));
  read_file(inst / "app.bin.old", c); CHECK_EQ(c, std::string("old"));
  read_file(inst / "lang" / "ru.json", c); CHECK_EQ(c, std::string("{new}"));
  CHECK(fs::exists(inst / "lang" / "de.json") && fs::exists(inst / "mine.txt"));
  cleanup_old_files(inst);
  CHECK(!fs::exists(inst / "app.bin.old") && !fs::exists(inst / "lang" / "ru.json.old") && fs::exists(inst / "app.bin"));
  CHECK(dir_writable(inst));
  CHECK(!apply_update(base / "nothing", inst, &err));
  std::error_code ec; fs::remove_all(base, ec);
}

static void test_cf_pack() {
  json m = {{"minecraftVersion", ""}, {"manifestType", "minecraftModpack"}, {"name", "Cool Pack"}, {"version", "1.2"}, {"author", "me"},
            {"overrides", "overrides"},
            {"minecraft", {{"version", "1.20.1"}, {"modLoaders", json::array({{{"id", "forge-47.2.0"}, {"primary", true}}})}}},
            {"files", json::array({{{"projectID", 10}, {"fileID", 1001}, {"required", true}},
                                   {{"projectID", 20}, {"fileID", 2002}, {"required", false}},
                                   {{"projectID", 30}, {"fileID", 3003}}})}};
  CfPackInfo info; std::string err;
  CHECK(parse_curseforge_manifest(m, info, &err));
  CHECK(info.name == "Cool Pack" && info.mcVersion == "1.20.1" && info.loader == Loader::Forge && info.loaderVersion == "47.2.0");
  CHECK(info.files.size() == 3 && info.files[1].fileId == 2002 && !info.files[1].required && info.files[2].required);
  m["minecraft"]["modLoaders"] = json::array({{{"id", "fabric-0.15.7"}}});
  CHECK(parse_curseforge_manifest(m, info, &err) && info.loader == Loader::Fabric && info.loaderVersion == "0.15.7");
  m["minecraft"]["modLoaders"] = json::array({{{"id", "neoforge-21.1.5"}}, {{"id", "quilt-0.26.0"}, {"primary", true}}});
  CHECK(parse_curseforge_manifest(m, info, &err) && info.loader == Loader::Quilt);
  m["minecraft"]["modLoaders"] = json::array({{{"id", "liteloader-1.0"}}});
  CHECK(!parse_curseforge_manifest(m, info, &err) && err.find("unsupported") != std::string::npos);
  m["minecraft"]["modLoaders"] = json::array();
  CHECK(parse_curseforge_manifest(m, info, &err) && info.loader == Loader::Vanilla);
  m["overrides"] = "../evil";
  CHECK(!parse_curseforge_manifest(m, info, &err));
  m["overrides"] = "overrides"; m["files"] = json::array({{{"projectID", "x"}, {"fileID", 1}}});
  CHECK(!parse_curseforge_manifest(m, info, &err));
  CHECK(!parse_curseforge_manifest(json::object(), info, &err));

  CHECK(cf_class_folder(6) == "mods" && cf_class_folder(12) == "resourcepacks" && cf_class_folder(6552) == "shaderpacks" && cf_class_folder(999) == "mods");
  CHECK_EQ(cf_cdn_url(4567890, "My Mod-1.0.jar"), std::string("https://edge.forgecdn.net/files/4567/890/My%20Mod-1.0.jar"));

  m["files"] = json::array({{{"projectID", 10}, {"fileID", 1001}}, {{"projectID", 20}, {"fileID", 2002}}, {{"projectID", 30}, {"fileID", 3003}}});
  parse_curseforge_manifest(m, info, &err);
  json files = json::array({
    {{"id", 1001}, {"fileName", "a.jar"}, {"downloadUrl", "https://cdn.example/a.jar"}, {"fileLength", 5}, {"hashes", json::array({{{"value", "AB12"}, {"algo", 1}}, {{"value", "ff"}, {"algo", 2}}})}},
    {{"id", 2002}, {"fileName", "pack.zip"}, {"downloadUrl", nullptr}}});
  json mods = json::array({{{"id", 10}, {"classId", 6}}, {{"id", 20}, {"classId", 12}}});
  std::vector<DlItem> items; std::vector<std::string> missing;
  CHECK(resolve_cf_files(info, files, mods, items, missing, &err));
  CHECK(items.size() == 2 && missing.size() == 1 && missing[0] == "30/3003");
  CHECK(items[0].path == "mods/a.jar" && items[0].url == "https://cdn.example/a.jar" && items[0].sha1 == "ab12" && items[0].size == 5);
  CHECK(items[1].path == "resourcepacks/pack.zip" && items[1].url == "https://edge.forgecdn.net/files/2/2/pack.zip");
  files[0]["fileName"] = "../x.jar";
  CHECK(!resolve_cf_files(info, files, mods, items, missing, &err));
  files[0]["fileName"] = "a.jar"; files[0]["downloadUrl"] = "http://insecure/a.jar";
  CHECK(!resolve_cf_files(info, files, mods, items, missing, &err));

  // import_modpack: a zip with neither index is rejected; a pack without files needs no API key
  fs::path base = fs::temp_directory_path() / ("lumex-cf-" + random_hex(4));
  fs::create_directories(base);
  init_paths(base / "root");
  std::string e2; Instance out;
  std::vector<ZipItem> bad; bad.push_back({"readme.txt", "hi", {}});
  CHECK(zip_create(base / "bad.zip", bad, &e2));
  CHECK(!import_modpack(base / "bad.zip", "", nullptr, out, &e2) && e2.find("neither") != std::string::npos);
  json mini = {{"name", "Mini"}, {"minecraft", {{"version", "1.20.1"}, {"modLoaders", json::array({{{"id", "fabric-0.15.7"}, {"primary", true}}})}}}, {"files", json::array()}, {"overrides", "overrides"}};
  std::vector<ZipItem> good;
  good.push_back({"manifest.json", mini.dump(), {}}); good.push_back({"overrides/config/x.toml", "k=1", {}});
  CHECK(zip_create(base / "good.zip", good, &e2));
  CHECK(import_modpack(base / "good.zip", "", nullptr, out, &e2));
  CHECK(out.name == "Mini" && out.loader == Loader::Fabric && out.mcVersion == "1.20.1");
  std::string cfg; CHECK(read_file(out.gameDir() / "config" / "x.toml", cfg) && cfg == "k=1");
  mini["files"] = json::array({{{"projectID", 1}, {"fileID", 2}}});
  good[0].data = mini.dump(); zip_create(base / "needkey.zip", good, &e2);
  CHECK(!import_modpack(base / "needkey.zip", "", nullptr, out, &e2) && e2.find("API key") != std::string::npos);
  std::error_code ec; fs::remove_all(base, ec);
}

static void test_elyby() {
  Account a;
  a.type = "elyby"; a.accessToken = "tok";
  CHECK(a.is_ely() && a.has_token() && !a.is_ms() && a.launch_token() == "tok" && a.user_type() == "mojang");
  CHECK(std::string(a.type_label()) == "Ely.by");
  Account off; off.type = "offline";
  CHECK(!off.has_token() && off.launch_token() == "0" && off.user_type() == "legacy");

  json ok = {{"accessToken", "AT"}, {"clientToken", "CT"}, {"selectedProfile", {{"id", "11111111-2222-3333-4444-555555555555"}, {"name", "Steve_Ely"}}}};
  Account out; std::string err;
  CHECK(ely_parse_auth(ok, "mine", out, &err));
  CHECK(out.type == "elyby" && out.name == "Steve_Ely" && out.uuid == "11111111222233334444555555555555" && out.accessToken == "AT" && out.refreshToken == "CT");
  json noClient = ok; noClient.erase("clientToken");
  CHECK(ely_parse_auth(noClient, "mine", out, &err) && out.refreshToken == "mine");
  json viaList = {{"accessToken", "AT"}, {"availableProfiles", json::array({{{"id", "abcd"}, {"name", "Alex"}}})}};
  CHECK(ely_parse_auth(viaList, "c", out, &err) && out.name == "Alex");
  CHECK(!ely_parse_auth(json{{"accessToken", "AT"}}, "c", out, &err) && err.find("profile") != std::string::npos);
  CHECK(!ely_parse_auth(json::object(), "c", out, &err));
  CHECK(ely_error_text(json{{"error", "ForbiddenOperationException"}, {"errorMessage", "Account protected with two factor auth."}}, 401) == "Account protected with two factor auth.");
  CHECK(ely_error_text(json{{"error", "Oops"}}, 400) == "Oops" && ely_error_text(json(), 502) == "HTTP 502");

  Account j = Account::from_json(a.to_json());
  CHECK(j.type == "elyby" && j.accessToken == "tok");
  CHECK(account_refresh_if_needed(off, "", &err));   // offline accounts need nothing

  // authlib-injector
  fs::path jar = "/x/authlib-injector-1.2.5.jar";
  CHECK(authlib_injector_arg(jar) == "-javaagent:/x/authlib-injector-1.2.5.jar=https://authserver.ely.by/api/authlib-injector");
  json rel = {{"assets", json::array({{{"name", "authlib-injector-1.2.6-sources.jar"}, {"browser_download_url", "https://g/src.jar"}},
                                      {{"name", "authlib-injector-1.2.6.jar"}, {"browser_download_url", "https://g/a.jar"}, {"digest", "sha256:AB"}}})}};
  std::string sha;
  CHECK(authlib_asset_url(rel, &sha) == "https://g/a.jar" && sha == "ab");
  CHECK(authlib_asset_url(json::object()).empty() && authlib_asset_url(json{{"assets", json::array({{{"name", "x.zip"}}})}}).empty());
  fs::path dir = fs::temp_directory_path() / ("lumex-al-" + random_hex(4));
  fs::create_directories(dir);
  CHECK(find_authlib_jar(dir).empty());
  write_file(dir / "authlib-injector-1.2.4.jar", "a"); write_file(dir / "authlib-injector-1.2.5.jar", "b"); write_file(dir / "notes.txt", "c");
  CHECK(find_authlib_jar(dir).filename() == "authlib-injector-1.2.5.jar");
  std::error_code ec; fs::remove_all(dir, ec);

  // launch plan: the agent goes right after the memory flags, only for Ely.by accounts
  Instance inst; inst.id = "t"; inst.name = "t"; inst.mcVersion = "1.20.1";
  GlobalSettings eff;
  json merged = {{"mainClass", "Main"}, {"type", "release"}, {"minecraftArguments", "--username ${auth_player_name} --accessToken ${auth_access_token} --userType ${user_type} --uuid ${auth_uuid}"}};
  LaunchPlan lp = build_launch(inst, eff, a, merged, "/j/java", "/n", jar);
  size_t agent = 0; for (size_t i = 0; i < lp.argv.size(); i++) if (starts_with(lp.argv[i], "-javaagent:")) agent = i;
  CHECK(agent > 0 && lp.argv[agent] == authlib_injector_arg(jar) && starts_with(lp.argv[agent - 1], "-Xmx"));
  std::string joined; for (auto& x : lp.argv) joined += x + " ";
  CHECK(joined.find("--accessToken tok") != std::string::npos && joined.find("--userType mojang") != std::string::npos);
  LaunchPlan lo = build_launch(inst, eff, off, merged, "/j/java", "/n", jar);
  bool any = false; for (auto& x : lo.argv) if (starts_with(x, "-javaagent:")) any = true;
  CHECK(!any);
}

static void test_theme() {
  CHECK(theme_slot_count() == 30 && std::string(theme_slot_name(0)) == "bg" && theme_slot_index("accent") == 8 && theme_slot_index("nope") == -1);
  uint32_t c = 0;
  CHECK(parse_hex_color("#a1B2c3", c) && c == 0xa1b2c3 && parse_hex_color("fff", c) && c == 0xffffff && parse_hex_color(" #000 ", c) && c == 0);
  CHECK(!parse_hex_color("", c) && !parse_hex_color("#12345", c) && !parse_hex_color("#gggggg", c) && !parse_hex_color("#1234567", c));
  CHECK_EQ(hex_color(0x0a0b0c), std::string("#0a0b0c"));
  CHECK(mix_color(0x000000, 0xffffff, 0.5f) == 0x808080 && mix_color(0x102030, 0x102030, 0.7f) == 0x102030);
  CHECK(color_luminance(0xffffff) > 0.99f && color_luminance(0x000000) < 0.01f && color_luminance(0xf0a22b) > 0.4f);

  auto all = builtin_themes();
  CHECK(all.size() >= 8 && all[0].id == "dark" && all[1].id == "light");
  std::set<std::string> ids;
  for (auto& t : all) { CHECK(t.builtin && !t.name.empty()); ids.insert(t.id); CHECK(compute_palette(t).size() == theme_slot_count()); }
  CHECK(ids.size() == all.size());
  CHECK(compute_palette(all[0]) == base_palette(false) && compute_palette(all[1]) == base_palette(true));
  // the derivation reproduces the original dark palette from its own three colours (accent group excepted)
  Theme d = all[0]; d.raw = false;
  auto pd = compute_palette(d), bd = base_palette(false);
  int same = 0; for (size_t i = 0; i < pd.size(); i++) if (std::abs((int)(pd[i] >> 16 & 255) - (int)(bd[i] >> 16 & 255)) <= 1) same++;
  CHECK(same >= 26);
  // a custom theme: bg/text/accent land where they should, the rest follows, overrides win
  Theme m; m.name = "T"; m.bg = 0x0d1117; m.text = 0xe6edf3; m.accent = 0x58a6ff;
  auto pm = compute_palette(m);
  CHECK(pm[0] == 0x0d1117 && pm[6] == 0xe6edf3 && pm[8] == 0x58a6ff);
  CHECK(pm[9] != pm[8] && pm[10] != pm[8]);
  CHECK(pm[14] == 0xf4f4f4);   // dark blue accent: light text on the button
  Theme y = m; y.accent = 0xf0a22b; CHECK(compute_palette(y)[14] == 0x101010);   // bright accent: dark text
  m.over["panel"] = 0x123456;
  CHECK(compute_palette(m)[theme_slot_index("panel")] == 0x123456);
  Theme lt = m; lt.light = true; lt.over.clear(); lt.bg = 0xffffff; lt.text = 0x000000;
  CHECK(compute_palette(lt)[theme_slot_index("panel")] == 0xffffff);   // light panels sit above the background

  CHECK_EQ(theme_slug("My Theme!"), std::string("my-theme"));
  CHECK_EQ(theme_slug("  "), std::string("theme"));
  CHECK_EQ(theme_slug("Тема"), std::string("theme"));

  json j = theme_to_json(m);
  Theme back; std::string err;
  CHECK(theme_from_json(j, back, &err) && back.name == "T" && back.bg == m.bg && back.accent == m.accent && back.over.at("panel") == 0x123456 && !back.light);
  CHECK(theme_from_json(json{{"name", "Mini"}}, back, &err) && back.bg == 0x101010 && !back.light);
  CHECK(theme_from_json(json{{"name", "L"}, {"base", "light"}}, back, &err) && back.light && back.bg == 0xf3f3f3);
  CHECK(!theme_from_json(json{{"base", "dark"}}, back, &err) && !theme_from_json(json::array(), back, &err));
  CHECK(!theme_from_json(json{{"name", "x"}, {"base", "blue"}}, back, &err));
  CHECK(!theme_from_json(json{{"name", "x"}, {"accent", "red"}}, back, &err) && err.find("accent") != std::string::npos);
  CHECK(!theme_from_json(json{{"name", "x"}, {"colors", {{"nonsense", "#fff"}}}}, back, &err) && err.find("unknown") != std::string::npos);
  CHECK(!theme_from_json(json{{"name", "x"}, {"colors", {{"panel", 5}}}}, back, &err));

  fs::path dir = fs::temp_directory_path() / ("lumex-th-" + random_hex(4));
  CHECK(load_user_themes(dir).empty());
  m.id.clear();
  std::string id1 = save_user_theme(dir, m, &err), id2 = save_user_theme(dir, m, &err);
  CHECK(id1 == "u:t" && id2 == "u:t-2");
  m.id = id1; m.accent = 0x00ff00;
  CHECK(save_user_theme(dir, m, &err) == id1);   // an existing user theme is overwritten, not duplicated
  write_file(dir / "broken.json", "{not json"); write_file(dir / "noname.json", "{}"); write_file(dir / "notes.txt", "x");
  auto users = load_user_themes(dir);
  CHECK(users.size() == 2 && users[0].id == "u:t-2" && users[1].id == "u:t" && users[1].accent == 0x00ff00 && !users[0].builtin);
  CHECK(!delete_user_theme(dir, "dark") && !delete_user_theme(dir, "u:../x") && !delete_user_theme(dir, "u:missing"));
  CHECK(delete_user_theme(dir, "u:t") && load_user_themes(dir).size() == 1);
  std::error_code ec; fs::remove_all(dir, ec);
}

static void test_crash() {
  CHECK(java_for_class_version(65) == 21 && java_for_class_version(61) == 17 && java_for_class_version(52) == 8 && java_for_class_version(3) == 0);

  auto oom = analyze_crash_text("[12:00:01] [Render thread/ERROR]: Unable to launch\\njava.lang.OutOfMemoryError: Java heap space\\n\tat net.minecraft.A.b(A.java:1)\\n");
  CHECK(has_finding(oom, "oom") && oom[0].level == CrashFinding::Error);

  auto jv = analyze_crash_text("Caused by: java.lang.UnsupportedClassVersionError: net/foo/Bar has been compiled by a more recent version of the Java Runtime (class file version 65.0), this version of the Java Runtime only recognizes class file versions up to 61.0");
  CHECK(has_finding(jv, "java-version") && jv[0].detail.find("Java 21") != std::string::npos && jv[0].detail.find("Java 17") != std::string::npos);

  auto fab = analyze_crash_text(
      "net.fabricmc.loader.impl.FormattedException: Some of your mods are incompatible with the game or each other!\n"
      "A potential solution has been determined:\n"
      "\t - Install fabric-api, any version.\n"
      "Unmet dependency listing:\n"
      "\t - Mod 'Sodium Extra' (sodium-extra) 0.5.0 requires any version of fabric-api, which is missing!\n"
      "\t - Mod 'Iris' (iris) 1.7 requires version 0.5.8 or later of sodium, which is missing!\n");
  CHECK(has_finding(fab, "missing-dep"));
  for (auto& f : fab) if (f.id == "missing-dep") CHECK(f.detail.find("Sodium Extra") != std::string::npos && f.advice.find("Fabric API") != std::string::npos);

  auto forge = analyze_crash_text(
      "Missing or unsupported mandatory dependencies:\n"
      "\tMod ID: 'architectury', Requested by: 'create', Expected range: '[9.0,)', Actual version: '[MISSING]'\n"
      "\tMod ID: 'cloth_config', Requested by: 'jei', Expected range: '[11,)', Actual version: '10.1'\n"
      "\nsome other line\n");
  CHECK(has_finding(forge, "missing-dep"));
  for (auto& f : forge) if (f.id == "missing-dep") CHECK(f.detail.find("architectury") != std::string::npos && f.detail.find("needed by create") != std::string::npos && f.detail.find("10.1") != std::string::npos);

  auto dup = analyze_crash_text("net.fabricmc.loader.impl.discovery.ModResolutionException: Duplicate mod id found: sodium\nFound duplicate mods:\n");
  CHECK(has_finding(dup, "duplicate-mod"));

  auto mix = analyze_crash_text("[main/FATAL]: Mixin apply for mod lithium failed lithium.mixins.json:gen.Foo from mod lithium -> net.minecraft.Bar: org.spongepowered.asm.mixin.injection.throwables.InvalidInjectionException");
  CHECK(has_finding(mix, "mixin") && mix[0].detail.find("lithium") != std::string::npos);

  auto sus = analyze_crash_text(
      "---- Minecraft Crash Report ----\n// Oops\n\nDescription: Ticking entity\n\n-- Suspected Mods --\n\tSuspected Mods: \n\t\tFoo Mod (foomod), Version: 1.2\n\t\t\tfoo.jar\n\nStacktrace:\n");
  CHECK(has_finding(sus, "suspected"));
  CHECK(!has_finding(analyze_crash_text("-- Suspected Mods: None --\n"), "suspected"));

  auto gl = analyze_crash_text("[main/ERROR]: GLFW error 65542: WGL: The driver does not appear to support OpenGL");
  CHECK(has_finding(gl, "opengl"));

  auto hs = analyze_crash_text("#\n# A fatal error has been detected by the Java Runtime Environment:\n#\n#  EXCEPTION_ACCESS_VIOLATION (0xc0000005) at pc=0x00007ff\n# Problematic frame:\n# C  [nvoglv64.dll+0x5a1234]\n#\n");
  CHECK(has_finding(hs, "jvm-gpu") && !has_finding(hs, "jvm-crash"));
  CHECK(has_finding(analyze_crash_text("# A fatal error has been detected by the Java Runtime Environment:\n# Problematic frame:\n# V  [jvm.dll+0x1234]\n"), "jvm-crash"));

  auto cls = analyze_crash_text("java.lang.NoSuchMethodError: 'void net.minecraft.client.Foo.bar(int)'\n");
  CHECK(has_finding(cls, "class-error") && cls[0].level == CrashFinding::Warning);

  CHECK(has_finding(analyze_crash_text("Error occurred during initialization of VM\nCould not reserve enough space for 8388608KB object heap"), "heap-reserve"));
  CHECK(analyze_crash_text("Everything is fine\nSaved the game\n").empty());
  CHECK(analyze_crash_text("").empty());
  // errors are listed before warnings
  auto mixed = analyze_crash_text("java.lang.NoSuchMethodError: x\njava.lang.OutOfMemoryError: Java heap space\n");
  CHECK(mixed.size() == 2 && mixed[0].level == CrashFinding::Error);

  std::string red = redact_log("token=abcdef123456789 path C:\\Users\\Ivan\\AppData\\x /home/ivan/.local and /Users/bob/Library", {"abcdef123456789", "short"});
  CHECK(red.find("abcdef") == std::string::npos && red.find("Ivan") == std::string::npos && red.find("ivan") == std::string::npos && red.find("bob") == std::string::npos);
  CHECK(red.find("<hidden>") != std::string::npos && red.find("<user>") != std::string::npos);

  // gather: newest crash report from this run wins over latest.log
  fs::path root = fs::temp_directory_path() / ("ftl-crash-" + random_hex(4));
  init_paths(root);
  Instance inst; inst.id = "ci";
  fs::create_directories(inst.gameDir() / "crash-reports"); fs::create_directories(inst.gameDir() / "logs");
  write_file(inst.gameDir() / "logs" / "latest.log", "log line\n");
  std::string src;
  CHECK(gather_crash_text(inst, 0, &src).find("log line") != std::string::npos && src.find("latest.log") != std::string::npos);
  write_file(inst.gameDir() / "crash-reports" / "crash-2026.txt", "REPORT\n");
  CHECK(gather_crash_text(inst, 0, &src).find("REPORT") != std::string::npos && src.find("crash report") != std::string::npos);
  CHECK(gather_crash_text(inst, (int64_t)time(nullptr) + 3600, &src).find("log line") != std::string::npos);   // report is older than this run
  fs::remove_all(root);
}

static void test_headless() {
  auto a = parse_headless_args({"--root", "x", "--launch", "my-pack", "--account", "Steve"});
  CHECK(a.launch && a.instance == "my-pack" && a.account == "Steve");
  a = parse_headless_args({"--launch=abc"});
  CHECK(a.launch && a.instance == "abc" && a.account.empty());
  CHECK(!parse_headless_args({"--launch"}).launch);
  CHECK(!parse_headless_args({}).launch);
  CHECK(!parse_headless_args({"--account", "x"}).launch);
  fs::path tmp = fs::temp_directory_path() / ("ftl-test-hl-" + random_hex(4));
  init_paths(tmp);
  std::string id = instances().create("Headless Pack", "1.20.1", Loader::Vanilla, "");
  CHECK(find_instance_id(id) == id);
  CHECK(find_instance_id("headless pack") == id);   // case-insensitive name
  CHECK(find_instance_id("nope").empty());
  CHECK(find_instance_id("").empty());
  std::string id2 = instances().create("Headless Pack", "1.20.1", Loader::Vanilla, "");
  CHECK(find_instance_id("Headless Pack").empty());   // ambiguous name
  CHECK(find_instance_id(id2) == id2);
}

static void test_packs() {
  CHECK(modrinth_pack_facets("") == R"([["project_type:modpack"]])");
  CHECK(modrinth_pack_facets("1.20.1") == R"([["project_type:modpack"],["versions:1.20.1"]])");
  json mr = json::parse(R"([
    {"name":"Old","version_number":"1.0","version_type":"release","date_published":"2024-01-02T10:00:00Z","game_versions":["1.19.2"],"loaders":["Fabric"],
     "files":[{"filename":"old.mrpack","url":"https://cdn.modrinth.com/a/old.mrpack","primary":true,"hashes":{"sha1":"aa"}}]},
    {"name":"New","version_number":"2.0","version_type":"beta","date_published":"2024-06-02T10:00:00Z","game_versions":["1.20.1","1.20"],"loaders":["fabric"],
     "files":[{"filename":"readme.txt","url":"https://x/readme.txt","primary":false},{"filename":"new.mrpack","url":"https://cdn.modrinth.com/a/new.mrpack","primary":false,"hashes":{"sha1":"bb"}}]},
    {"name":"Evil","version_number":"3","version_type":"release","date_published":"2024-07-01T00:00:00Z","files":[{"filename":"../evil.mrpack","url":"https://x/e","primary":true}]},
    {"name":"NoFiles","files":[]}
  ])");
  auto mv = parse_modrinth_pack_versions(mr, "P1");
  CHECK(mv.size() == 2);
  CHECK(mv[0].name == "New" && mv[0].filename == "new.mrpack" && mv[0].sha1 == "bb" && mv[0].date == "2024-06-02");
  CHECK(mv[0].gameVersions.size() == 2 && mv[0].loaders.size() == 1 && mv[0].loaders[0] == "fabric");
  CHECK(mv[1].loaders[0] == "fabric");   // lower-cased
  CHECK(pick_default_pack_version(mv) == 1);   // newest *release*, not the newer beta
  CHECK(pick_default_pack_version({}) == -1);
  CHECK(pack_versions_label(mv[0]) == "1.20.1 +1");
  CHECK(pack_versions_label(mv[1]) == "1.19.2");

  json cf = json::parse(R"({"data":[
    {"id":5001234,"displayName":"Pack 1.2","fileName":"Pack-1.2.zip","releaseType":1,"fileDate":"2024-05-01T00:00:00Z","downloadUrl":"https://edge.forgecdn.net/files/5001/234/Pack-1.2.zip",
     "hashes":[{"algo":1,"value":"cc"}],"gameVersions":["1.20.1","Forge"]},
    {"id":5001300,"displayName":"Pack 1.3","fileName":"Pack 1.3.zip","releaseType":2,"fileDate":"2024-06-01T00:00:00Z","downloadUrl":null,"gameVersions":["Fabric","1.20.4"]},
    {"id":5001301,"displayName":"Server","fileName":"Pack-server.zip","isServerPack":true,"fileDate":"2024-06-02T00:00:00Z","downloadUrl":"https://x/s.zip"},
    {"id":5001302,"displayName":"Bad","fileName":"../x.zip","fileDate":"2024-06-03T00:00:00Z","downloadUrl":"https://x/b.zip"}
  ]})");
  auto cv = parse_curseforge_pack_files(cf, "77");
  CHECK(cv.size() == 2);
  CHECK(cv[0].filename == "Pack 1.3.zip" && cv[0].type == "beta");
  CHECK(cv[0].url.find("edge.forgecdn.net/files/5001/300/") != std::string::npos);   // CDN fallback
  CHECK(cv[0].loaders.size() == 1 && cv[0].loaders[0] == "fabric" && cv[0].gameVersions.size() == 1 && cv[0].gameVersions[0] == "1.20.4");
  CHECK(cv[1].sha1 == "cc" && cv[1].loaders[0] == "forge" && cv[1].gameVersions[0] == "1.20.1");
  CHECK(pick_default_pack_version(cv) == 1);
  CHECK(parse_curseforge_pack_files(json::object(), "1").empty());
}

static void test_pack_update() {
  fs::path tmp = fs::temp_directory_path() / ("ftl-test-pu-" + random_hex(4));
  init_paths(tmp);
  // state json round trip, unsafe keys dropped
  PackState a; a.source = "modrinth"; a.projectId = "P"; a.versionName = "v1"; a.versionNumber = "1.0"; a.date = "2024-01-01";
  a.files["mods/a.jar"] = ""; a.files["config/c.toml"] = "h1";
  CHECK(pack_state_to_json_roundtrip_ok(a));
  json bad = pack_state_to_json(a); bad["files"]["../evil"] = "x";
  CHECK(pack_state_from_json(bad).files.size() == 2);
  CHECK(a.updatable() && !PackState().updatable());

  // plan: old pack had a.jar, b.jar, c.toml, d.toml, e.toml ; new has a.jar(new), c.toml, d.toml, e.toml, f.toml
  fs::path game = tmp / "game";
  write_file(game / "config" / "c.toml", "orig-c");   // untouched by the user -> replaced
  write_file(game / "config" / "d.toml", "user edited");   // edited -> kept
  write_file(game / "config" / "e.toml", "same-as-new");   // already identical -> nothing to do
  PackState o, n;
  o.files = {{"mods/a.jar", ""}, {"mods/b.jar", ""}, {"config/c.toml", sha1_hex("orig-c")}, {"config/d.toml", sha1_hex("orig-d")}, {"config/e.toml", sha1_hex("old-e")}};
  n.files = {{"mods/a.jar", ""}, {"config/c.toml", sha1_hex("new-c")}, {"config/d.toml", sha1_hex("new-d")}, {"config/e.toml", sha1_hex("same-as-new")}, {"config/f.toml", sha1_hex("f")}};
  PackUpdatePlan pl = plan_pack_update(o, n, game);
  CHECK(pl.remove == std::vector<std::string>{"mods/b.jar"});
  std::set<std::string> w(pl.write.begin(), pl.write.end());
  CHECK(w.count("mods/a.jar") && w.count("config/c.toml") && w.count("config/f.toml") && !w.count("config/d.toml") && !w.count("config/e.toml"));
  CHECK(pl.keep == std::vector<std::string>{"config/d.toml"});

  // versions
  std::vector<PackVersion> vs(3);
  vs[0].name = "v3"; vs[0].number = "3.0"; vs[0].type = "beta"; vs[0].date = "2024-03-01";
  vs[1].name = "v2"; vs[1].number = "2.0"; vs[1].type = "release"; vs[1].date = "2024-02-01";
  vs[2].name = "v1"; vs[2].number = "1.0"; vs[2].type = "release"; vs[2].date = "2024-01-01";
  CHECK(find_installed_pack_version(vs, a) == 2);
  CHECK(pick_pack_update(vs, a) == 1);   // newest release, not the newer beta
  PackState cur = a; cur.versionName = "v2"; cur.versionNumber = "2.0"; cur.date = "2024-02-01";
  CHECK(pick_pack_update(vs, cur) == 0);   // only a beta is newer
  cur.versionName = "v3"; cur.versionNumber = "3.0"; cur.date = "2024-03-01";
  CHECK(pick_pack_update(vs, cur) == -1);
  CHECK(!pack_version_newer(vs[2], a));
  PackState nodate; CHECK(!pack_version_newer(vs[0], nodate));
  fs::remove_all(tmp);
}

static void test_packfiles() {
  fs::path tmp = fs::temp_directory_path() / ("ftl-test-pf-" + random_hex(4));
  init_paths(tmp);
  std::string id = instances().create("PF", "1.20.1", Loader::Vanilla, "");
  Instance* inst = instances().find(id);
  CHECK(list_pack_entries(*inst, PackKind::Resource).empty());   // folder missing
  write_file(inst->gameDir() / "resourcepacks" / "a.zip", std::string(100, 'x'));
  write_file(inst->gameDir() / "resourcepacks" / "notes.txt", "x");
  write_file(inst->gameDir() / "resourcepacks" / "folderpack" / "pack.mcmeta", "{}");
  write_file(inst->gameDir() / "resourcepacks" / ".hidden.zip", "x");
  auto rp = list_pack_entries(*inst, PackKind::Resource);
  CHECK(rp.size() == 2);
  bool sawDir = false, sawZip = false;
  for (auto& e : rp) { if (e.name == "folderpack" && e.isDir && e.sizeBytes == 2) sawDir = true; if (e.name == "a.zip" && !e.isDir && e.sizeBytes == 100) sawZip = true; }
  CHECK(sawDir && sawZip);
  CHECK(is_pack_entry_name("x.ZIP", false) && !is_pack_entry_name("x.jar", false) && is_pack_entry_name("dir", true) && !is_pack_entry_name("", true));
  // data packs live inside a world; bad world names are refused
  write_file(inst->gameDir() / "saves" / "W1" / "datapacks" / "dp.zip", "z");
  CHECK(list_pack_entries(*inst, PackKind::Data, "W1").size() == 1);
  CHECK(list_pack_entries(*inst, PackKind::Data, "../W1").empty());
  CHECK(pack_folder(*inst, PackKind::Data, "a/b").empty());
  // delete
  CHECK(!delete_pack_entry(*inst, PackKind::Resource, "../x"));
  CHECK(!delete_pack_entry(*inst, PackKind::Resource, "missing.zip"));
  CHECK(delete_pack_entry(*inst, PackKind::Resource, "a.zip"));
  CHECK(delete_pack_entry(*inst, PackKind::Resource, "folderpack"));
  CHECK(list_pack_entries(*inst, PackKind::Resource).empty());
  CHECK(delete_pack_entry(*inst, PackKind::Data, "dp.zip", "W1"));
  fs::remove_all(tmp);
}

static void test_servers() {
  // NBT round trip with unknown fields preserved
  ServerEntry a; a.name = "My Server"; a.ip = "mc.example.com:25565";
  ServerEntry b; b.name = "Other"; b.ip = "10.0.0.5"; b.hidden = true;
  std::string dat = serialize_servers_dat({a, b});
  auto back = parse_servers_dat(dat);
  CHECK(back.size() == 2 && back[0].name == "My Server" && back[0].ip == "mc.example.com:25565" && back[1].hidden && back[1].ip == "10.0.0.5");
  Nbt extra; extra.type = Nbt::String; extra.str = "iconbase64";
  back[0].raw.fields.emplace_back("icon", extra);
  Nbt acc; acc.type = Nbt::Byte; acc.num = 1;
  back[0].raw.fields.emplace_back("acceptTextures", acc);
  back[0].name = "Renamed";
  auto again = parse_servers_dat(serialize_servers_dat(back));
  CHECK(again.size() == 2 && again[0].name == "Renamed");
  CHECK(again[0].raw.find("icon") && again[0].raw.find("icon")->str == "iconbase64");
  CHECK(again[0].raw.find("acceptTextures") && again[0].raw.find("acceptTextures")->num == 1);
  // garbage never crashes
  CHECK(parse_servers_dat("").empty());
  CHECK(parse_servers_dat("not nbt at all").empty());
  CHECK(parse_servers_dat(dat.substr(0, dat.size() / 2)).empty());
  for (size_t cut = 0; cut < dat.size(); cut += 3) parse_servers_dat(dat.substr(0, cut));
  std::string evil = dat; for (size_t i = 8; i < 14 && i < evil.size(); i++) evil[i] = (char)0xFF;
  parse_servers_dat(evil);
  // file level
  fs::path tmp = fs::temp_directory_path() / ("ftl-test-srv-" + random_hex(4));
  init_paths(tmp);
  std::string id = instances().create("Srv", "1.20.1", Loader::Vanilla, "");
  Instance* inst = instances().find(id);
  CHECK(read_servers(*inst).empty());
  CHECK(write_servers(*inst, {a, b}));
  CHECK(read_servers(*inst).size() == 2);
  CHECK(write_servers(*inst, {a}));
  CHECK(read_servers(*inst).size() == 1 && fs::exists(servers_dat_path(*inst).string() + "_old"));
  fs::remove_all(tmp);

  // MOTD / status parsing
  CHECK(motd_plain_text(json("\xC2\xA7" "aHello \xC2\xA7" "lWorld")) == "Hello World");
  CHECK(motd_plain_text(json::parse(R"({"text":"A","extra":[{"text":"B"},"C"]})")) == "ABC");
  ServerStatus st = parse_status_json(R"({"version":{"name":"Paper 1.20.1","protocol":763},"players":{"max":100,"online":7},"description":{"text":"Hi\nthere"}})");
  CHECK(st.ok && st.online == 7 && st.max == 100 && st.version == "Paper 1.20.1" && st.motd == "Hi there");
  CHECK(!parse_status_json("garbage").ok);
  std::string pk = status_request_packets("example.com", 25565);
  CHECK(!pk.empty() && (uint8_t)pk[0] == pk.size() - 1 - 2 && pk.find("example.com") != std::string::npos);   // first packet length covers the handshake
  CHECK(pk.substr(pk.size() - 2) == std::string("\x01\x00", 2));

#ifndef _WIN32
  // live ping against a tiny fake server on loopback
  int ls = socket(AF_INET, SOCK_STREAM, 0);
  int one = 1; setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  sockaddr_in sa{}; sa.sin_family = AF_INET; sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK); sa.sin_port = 0;
  CHECK(bind(ls, (sockaddr*)&sa, sizeof sa) == 0 && listen(ls, 1) == 0);
  socklen_t sl = sizeof sa; getsockname(ls, (sockaddr*)&sa, &sl);
  int port = ntohs(sa.sin_port);
  std::thread srv([ls] {
    int c = accept(ls, nullptr, nullptr);
    char buf[256];
    size_t got = 0;
    // read handshake + status request (we know the lengths: parse the two length-prefixed packets)
    auto rd = [&](size_t n) { while (got < n) { ssize_t r = recv(c, buf + got, n - got, 0); if (r <= 0) return; got += (size_t)r; } };
    rd(1); size_t l1 = (uint8_t)buf[0]; got = 0; rd(l1);
    got = 0; rd(1); size_t l2 = (uint8_t)buf[0]; got = 0; rd(l2);
    std::string js = R"({"version":{"name":"Test 1.20"},"players":{"max":20,"online":3},"description":"\u00a7bFake \u00a7rserver"})";
    std::string body; body.push_back(0); body.push_back((char)js.size()); body += js;   // js.size() < 128 -> 1 byte varint
    std::string out; out.push_back((char)body.size()); out += body;
    send(c, out.data(), out.size(), 0);
    got = 0; rd(1); size_t l3 = (uint8_t)buf[0]; got = 0; rd(l3);   // ping packet
    std::string pong; pong.push_back(9); pong.append(buf, 9);
    send(c, pong.data(), pong.size(), 0);
    close(c);
  });
  ServerStatus live = ping_server("127.0.0.1", port, 3000);
  srv.join();
  close(ls);
  CHECK(live.ok && live.online == 3 && live.max == 20 && live.version == "Test 1.20" && live.motd == "Fake server" && live.latencyMs >= 0);
#endif
  CHECK(!ping_server("127.0.0.1", 1, 500).ok);   // nothing listens there
}

#ifndef _WIN32
static void test_keystore() {
  fs::path tmp = fs::temp_directory_path() / ("ftl-test-ks-" + random_hex(4));
  fs::path bin = tmp / "bin", root = tmp / "root", store = tmp / "store.txt";
  fs::create_directories(bin); fs::create_directories(root);
  // a stand-in for `secret-tool`: store reads the secret from stdin, lookup prints it
  write_file(bin / "secret-tool", "#!/bin/sh\nF='" + store.string() + "'\ncase \"$1\" in\n  store) cat > \"$F\" ;;\n  lookup) [ -f \"$F\" ] && cat \"$F\" || exit 1 ;;\n  *) exit 2 ;;\nesac\n");
  fs::permissions(bin / "secret-tool", fs::perms::owner_all);
  std::string oldPath = getenv("PATH") ? getenv("PATH") : "";
  Paths saved = paths();
  paths().root = root;

  // 1. no keystore: key file, "key" method
  setenv("LUMEX_NO_KEYSTORE", "1", 1);
  secret_reset_cache();
  std::string a = secret_protect("token-A");
  CHECK(starts_with(a, "enc1:key:"));
  CHECK(fs::exists(root / ".secret.key"));
  std::string fileKey; read_file(root / ".secret.key", fileKey);

  // 2. keystore appears: the old key moves in, old tokens still open, new ones use "kc"
  setenv("PATH", (bin.string() + ":" + oldPath).c_str(), 1);
  unsetenv("LUMEX_NO_KEYSTORE");
  secret_reset_cache();
  std::string plain;
  CHECK(secret_unprotect(a, plain) && plain == "token-A");
  CHECK(!fs::exists(root / ".secret.key"));
  CHECK(fs::exists(store));
  std::string b = secret_protect("token-B");
  CHECK(starts_with(b, "enc1:kc:"));
  secret_reset_cache();
  CHECK(secret_unprotect(b, plain) && plain == "token-B");
  CHECK(secret_unprotect(a, plain) && plain == "token-A");

  // 3. a fresh data folder with a keystore never writes a key file
  fs::path root2 = tmp / "root2"; fs::create_directories(root2);
  paths().root = root2;
  secret_reset_cache();
  std::string c = secret_protect("token-C");
  CHECK(starts_with(c, "enc1:kc:") && !fs::exists(root2 / ".secret.key"));
  CHECK(secret_unprotect(c, plain) && plain == "token-C");

  setenv("LUMEX_NO_KEYSTORE", "1", 1);   // the other tests must not touch a real keyring
  setenv("PATH", oldPath.c_str(), 1);
  paths() = saved;
  secret_reset_cache();
  fs::remove_all(tmp);
}
#endif

static void test_portable() {
  fs::path tmp = fs::temp_directory_path() / ("ftl-test-port-" + random_hex(4));
  fs::create_directories(tmp);
  CHECK(portable_root(tmp).empty());
  CHECK(portable_root(fs::path()).empty());
  write_file(tmp / "portable.txt", "");
  CHECK(portable_root(tmp) == tmp / "data");
  fs::remove_all(tmp);
}

static void test_extimport() {
  auto pv = [](const std::string& id, const std::string& inh = "") { return parse_version_id(id, inh); };
  CHECK(pv("1.20.1").ok && pv("1.20.1").loader == Loader::Vanilla && pv("1.20.1").mc == "1.20.1");
  CHECK(pv("24w14a").ok && pv("24w14a").mc == "24w14a");
  CHECK(pv("1.21-pre2").ok);
  ExtVersion f = pv("fabric-loader-0.15.7-1.20.1");
  CHECK(f.ok && f.loader == Loader::Fabric && f.lv == "0.15.7" && f.mc == "1.20.1");
  ExtVersion q = pv("quilt-loader-0.26.0-1.21.1");
  CHECK(q.ok && q.loader == Loader::Quilt && q.lv == "0.26.0" && q.mc == "1.21.1");
  ExtVersion fo = pv("1.20.1-forge-47.2.0");
  CHECK(fo.ok && fo.loader == Loader::Forge && fo.lv == "47.2.0" && fo.mc == "1.20.1");
  ExtVersion tl = pv("1.12.2-forge1.12.2-14.23.5.2860");
  CHECK(tl.ok && tl.loader == Loader::Forge && tl.lv == "14.23.5.2860" && tl.mc == "1.12.2");
  ExtVersion nf = pv("neoforge-21.1.172");
  CHECK(nf.ok && nf.loader == Loader::NeoForge && nf.lv == "21.1.172" && nf.mc == "1.21.1");
  CHECK(!pv("OptiFine_HD_U_G9").ok);
  CHECK(pv("My Pack", "1.19.2").ok && pv("My Pack", "1.19.2").mc == "1.19.2");

  fs::path tmp = fs::temp_directory_path() / ("ftl-test-ext-" + random_hex(4));
  fs::path mc = tmp / ".minecraft";
  for (const char* id : {"1.20.1", "fabric-loader-0.15.7-1.20.1", "junk"}) {
    fs::create_directories(mc / "versions" / id);
    write_file(mc / "versions" / id / (std::string(id) + ".json"), "{}");
  }
  fs::create_directories(mc / "mods"); write_file(mc / "mods" / "a.jar", "x");
  fs::create_directories(mc / "saves" / "W1"); write_file(mc / "saves" / "W1" / "level.dat", "y");
  write_file(mc / "options.txt", "lang:ru_ru\n");
  auto cands = scan_minecraft_dir(mc);
  CHECK_EQ(cands.size(), (size_t)2);

  fs::path inst = tmp / "inst" / "Cool";
  fs::create_directories(inst / "minecraft" / "mods");
  write_file(inst / "minecraft" / "mods" / "b.jar", "z");
  write_file(inst / "instance.cfg", "InstanceType=OneSix\nname=Cool Pack\n");
  write_file(inst / "mmc-pack.json", R"({"components":[{"uid":"net.minecraft","version":"1.19.2"},{"uid":"net.minecraftforge","version":"43.2.0"}],"formatVersion":1})");
  auto m = scan_mmc_instances(tmp / "inst", "Prism Launcher");
  CHECK_EQ(m.size(), (size_t)1);
  if (m.size() == 1) CHECK(m[0].name == "Cool Pack" && m[0].loader == Loader::Forge && m[0].loaderVersion == "43.2.0" && m[0].mcVersion == "1.19.2");

  // vanilla entry of a shared root: no mods; modded entry: mods + saves
  fs::path d1 = tmp / "d1", d2 = tmp / "d2";
  for (auto& c : cands) {
    if (c.loader == Loader::Vanilla) copy_external(c, d1, ExtCopyOptions{true});
    else copy_external(c, d2, ExtCopyOptions{false});
  }
  CHECK(!fs::exists(d1 / "mods" / "a.jar"));
  CHECK(fs::exists(d1 / "saves" / "W1" / "level.dat") && fs::exists(d1 / "options.txt"));
  CHECK(fs::exists(d2 / "mods" / "a.jar") && !fs::exists(d2 / "saves"));
  if (m.size() == 1) { fs::path d3 = tmp / "d3"; copy_external(m[0], d3, ExtCopyOptions{true}); CHECK(fs::exists(d3 / "mods" / "b.jar")); }
  CHECK(!detect_external(tmp / ".minecraft").empty());   // user-chosen folder
  fs::remove_all(tmp);
}

static std::string hex_of(const std::string& s) {
  static const char* h = "0123456789abcdef";
  std::string o;
  for (unsigned char c : s) { o += h[c >> 4]; o += h[c & 15]; }
  return o;
}
static std::string unhex(const std::string& h) {
  std::string o;
  for (size_t i = 0; i + 1 < h.size(); i += 2) o.push_back((char)std::stoi(h.substr(i, 2), nullptr, 16));
  return o;
}

static void test_secrets() {
  // base64
  CHECK(base64_encode("") == "" && base64_encode("f") == "Zg==" && base64_encode("fo") == "Zm8=" && base64_encode("foo") == "Zm9v" && base64_encode("foobar") == "Zm9vYmFy");
  std::string d;
  CHECK(base64_decode("Zm9vYg==", d) && d == "foob");
  CHECK(!base64_decode("Zm9", d) && !base64_decode("Zm9v!A==", d) && !base64_decode("Zg==Zg==", d));
  // RFC 8439 section 2.8.2 test vector
  std::string key = unhex("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f");
  std::string nonce = unhex("070000004041424344454647");
  std::string aad = unhex("50515253c0c1c2c3c4c5c6c7");
  std::string pt = "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.";
  std::string sealed = chacha20poly1305_seal(key, nonce, aad, pt);
  CHECK(hex_of(sealed.substr(0, 16)) == "d31a8d34648e60db7b86afbc53ef7ec2");
  CHECK(hex_of(sealed.substr(sealed.size() - 16)) == "1ae10b594f09e26a7e902ecbd0600691");
  std::string back;
  CHECK(chacha20poly1305_open(key, nonce, aad, sealed, back) && back == pt);
  std::string bad = sealed; bad[3] ^= 1;
  CHECK(!chacha20poly1305_open(key, nonce, aad, bad, back) && back.empty());
  CHECK(!chacha20poly1305_open(key, nonce, "other", sealed, back));
  for (size_t n : {0, 1, 15, 16, 17, 63, 64, 65, 200}) {
    std::string p(n, 'q');
    std::string s = chacha20poly1305_seal(key, nonce, "", p);
    std::string r;
    CHECK(s.size() == n + 16 && chacha20poly1305_open(key, nonce, "", s, r) && r == p);
  }

  // protect / unprotect and the accounts file
  fs::path tmp = fs::temp_directory_path() / ("ftl-test-sec-" + random_hex(4));
  init_paths(tmp);
  CHECK(secret_protect("") == "");
  std::string enc = secret_protect("super-secret-token");
  CHECK(secret_is_protected(enc) && enc.find("super-secret-token") == std::string::npos);
  CHECK(secret_protect(enc) == enc);   // never double-encrypts
  std::string plain;
  CHECK(secret_unprotect(enc, plain) && plain == "super-secret-token");
  CHECK(secret_unprotect("legacy-plain", plain) && plain == "legacy-plain");
  CHECK(secret_unprotect("", plain) && plain.empty());
  CHECK(!secret_unprotect("enc1:key:@@@@", plain));
  CHECK(!secret_unprotect("enc1:nonsense", plain));
  CHECK(!secret_unprotect("enc1:future:AAAA", plain));
  Account acc; acc.id = "a1"; acc.type = "microsoft"; acc.name = "Steve"; acc.accessToken = "ACCESS-123"; acc.refreshToken = "REFRESH-456";
  accounts().all().clear();
  accounts().all().push_back(acc);
  accounts().save();
  std::string raw; read_file(paths().accounts(), raw);
  CHECK(raw.find("ACCESS-123") == std::string::npos && raw.find("REFRESH-456") == std::string::npos && raw.find("Steve") != std::string::npos);
  accounts().load();
  CHECK(accounts().all().size() == 1 && accounts().all()[0].accessToken == "ACCESS-123" && accounts().all()[0].refreshToken == "REFRESH-456");
  // an old file with plain tokens is read and then rewritten encrypted
  json legacy; legacy["accounts"] = json::array({{{"id", "a2"}, {"type", "microsoft"}, {"name", "Old"}, {"accessToken", "PLAIN-AT"}, {"refreshToken", "PLAIN-RT"}}});
  save_json(paths().accounts(), legacy);
  accounts().load();
  CHECK(accounts().all()[0].accessToken == "PLAIN-AT");
  read_file(paths().accounts(), raw);
  CHECK(raw.find("PLAIN-AT") == std::string::npos && raw.find("PLAIN-RT") == std::string::npos);
  // damaged token = signed out, not a crash
  json dmg; dmg["accounts"] = json::array({{{"id", "a3"}, {"type", "microsoft"}, {"name", "X"}, {"accessToken", "enc1:key:AAAA"}, {"refreshToken", "enc1:zzz"}}});
  save_json(paths().accounts(), dmg);
  accounts().load();
  CHECK(accounts().all().size() == 1 && accounts().all()[0].accessToken.empty() && accounts().all()[0].refreshToken.empty());
  fs::remove_all(tmp);
}

static void test_appimage_update() {
  fs::path tmp = fs::temp_directory_path() / ("ftl-test-ai-" + random_hex(4));
  fs::create_directories(tmp);
  fs::path img = tmp / "Lumex.AppImage", fresh = tmp / "dl" / "new.AppImage";
  write_file(img, std::string(2000, 'o'));
  write_file(fresh, std::string(3000, 'n'));
  std::string err;
  CHECK(apply_appimage_update(fresh, img, &err));
  std::string got; read_file(img, got);
  CHECK(got.size() == 3000 && got[0] == 'n');
  std::string old; read_file(fs::path(img.string() + ".old"), old);
  CHECK(old.size() == 2000);
#ifndef _WIN32
  CHECK((fs::status(img).permissions() & fs::perms::owner_exec) != fs::perms::none);
#endif
  CHECK(!fs::exists(fs::path(img.string() + ".new")));
  // a missing / tiny download changes nothing
  CHECK(!apply_appimage_update(tmp / "nope", img, &err));
  write_file(tmp / "tiny", "x");
  CHECK(!apply_appimage_update(tmp / "tiny", img, &err));
  read_file(img, got);
  CHECK(got.size() == 3000);
  fs::remove_all(tmp);
}

static void test_discord() {
  std::string f = discord_frame(1, "{\"a\":1}");
  CHECK(f.size() == 8 + 7 && f[0] == 1 && f[4] == 7);
  std::string buf = f + discord_frame(3, "x");
  uint32_t op = 0; std::string js; bool bad = false;
  CHECK(discord_take_frame(buf, op, js, &bad) && op == 1 && js == "{\"a\":1}" && !bad);
  CHECK(discord_take_frame(buf, op, js, &bad) && op == 3 && js == "x" && buf.empty());
  std::string part = f.substr(0, 10);
  CHECK(!discord_take_frame(part, op, js, &bad) && !bad && part.size() == 10);   // incomplete: kept
  std::string huge = discord_frame(1, "x"); huge[7] = 0x7f;                         // absurd length
  CHECK(!discord_take_frame(huge, op, js, &bad) && bad);

  DiscordActivity a; a.active = true; a.details = "Playing Fabulously"; a.state = "Minecraft 1.20.1"; a.startTime = 1700000000; a.largeImage = "logo"; a.largeText = "Lumex";
  json cmd = discord_set_activity(a, 42, "n1");
  CHECK(cmd["cmd"] == "SET_ACTIVITY" && cmd["nonce"] == "n1" && cmd["args"]["pid"] == 42);
  CHECK(cmd["args"]["activity"]["details"] == "Playing Fabulously" && cmd["args"]["activity"]["timestamps"]["start"] == 1700000000);
  CHECK(cmd["args"]["activity"]["assets"]["large_image"] == "logo");
  DiscordActivity off;
  CHECK(!discord_set_activity(off, 1, "n")["args"].contains("activity"));
  a.details = std::string(300, 'x');
  CHECK(discord_set_activity(a, 1, "n")["args"]["activity"]["details"].get<std::string>().size() == 120);
  CHECK(!discord_ipc_candidates().empty());

#ifndef _WIN32
  // fake Discord on a unix socket: READY after the handshake, then we expect SET_ACTIVITY frames
  fs::path dir = fs::temp_directory_path() / ("ftl-dc-" + random_hex(3));
  fs::create_directories(dir);
  std::string sockPath = (dir / "discord-ipc-0").string();
  int ls = socket(AF_UNIX, SOCK_STREAM, 0);
  sockaddr_un sa{}; sa.sun_family = AF_UNIX; strncpy(sa.sun_path, sockPath.c_str(), sizeof sa.sun_path - 1);
  CHECK(bind(ls, (sockaddr*)&sa, sizeof sa) == 0 && listen(ls, 1) == 0);
  std::vector<std::string> seen;
  std::mutex sm;
  std::thread srv([&] {
    int c = accept(ls, nullptr, nullptr);
    if (c < 0) return;
    std::string rx;
    bool ready = false;
    timeval tv{3, 0}; setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    for (;;) {
      char b[1024];
      ssize_t n = recv(c, b, sizeof b, 0);
      if (n <= 0) break;
      rx.append(b, (size_t)n);
      uint32_t o; std::string j;
      while (discord_take_frame(rx, o, j)) {
        { std::lock_guard<std::mutex> l(sm); seen.push_back(std::to_string(o) + ":" + j); }
        if (o == 0 && !ready) {
          ready = true;
          std::string r = discord_frame(1, R"({"cmd":"DISPATCH","evt":"READY","data":{"v":1}})");
          send(c, r.data(), r.size(), 0);
        }
      }
    }
    close(c);
  });
  DiscordRpc rpc;
  DiscordActivity act; act.active = true; act.details = "Playing X"; act.state = "1.20.1";
  rpc.set(act);
  rpc.start("123456789", sockPath);
  for (int i = 0; i < 100; i++) { { std::lock_guard<std::mutex> l(sm); if (seen.size() >= 2) break; } std::this_thread::sleep_for(std::chrono::milliseconds(50)); }
  CHECK(rpc.connected());
  act.details = "Playing Y";
  rpc.set(act);
  for (int i = 0; i < 100; i++) { { std::lock_guard<std::mutex> l(sm); if (seen.size() >= 3) break; } std::this_thread::sleep_for(std::chrono::milliseconds(50)); }
  rpc.stop();   // clears the status
  shutdown(ls, SHUT_RDWR);
  srv.join();
  close(ls);
  {
    std::lock_guard<std::mutex> l(sm);
    CHECK(seen.size() >= 4);
    if (seen.size() >= 4) {
      CHECK(seen[0].rfind("0:", 0) == 0 && seen[0].find("123456789") != std::string::npos);
      CHECK(seen[1].rfind("1:", 0) == 0 && seen[1].find("Playing X") != std::string::npos);
      CHECK(seen[2].find("Playing Y") != std::string::npos);
      CHECK(seen.back().find("activity") == std::string::npos && seen.back().find("SET_ACTIVITY") != std::string::npos);   // cleared on exit
    }
  }
  fs::remove_all(dir);
#endif
}

static void test_friendly_errors() {
  CHECK(friendly_network_error("network error for https://x/y: Could not resolve host: x").find("Could not find") == 0);
  CHECK(friendly_network_error("network error for https://x: Operation timed out after 10000 milliseconds").find("too long") != std::string::npos);
  CHECK(friendly_network_error("network error for https://x: SSL connect error").find("secure") != std::string::npos);
  CHECK(friendly_network_error("network error for https://x: Failure when receiving data from the peer").find("Could not reach") == 0);
  CHECK(friendly_network_error("HTTP 429 from https://x").find("limiting") != std::string::npos);
  CHECK(friendly_network_error("HTTP 503 from https://x").find("problem") != std::string::npos);
  CHECK(friendly_network_error("HTTP 404 from https://x") == "Not found on the site.");
  CHECK(friendly_network_error("HTTP 302 from https://x").empty());
  CHECK(friendly_network_error("download failed: disk full").empty());
  CHECK(friendly_network_error("").empty());
}

int main() {
#ifndef _WIN32
  setenv("LUMEX_NO_KEYSTORE", "1", 1);   // never touch a real keyring from tests
#endif
  test_strings_hash();
  test_rules_libs();
  test_launch_build();
  test_inherit_merge();
  test_archives();
  test_mods_helpers();
  test_skin();
  test_skin_overlay();
  test_images();
  test_icon_entries();
  test_modpack();
  test_updates();
  test_worlds();
  test_versions();
  test_skin_upload();
  test_quilt();
  test_java_parse();
  test_i18n();
  test_server_join();
  test_mod_filter();
  test_cf_updates();
  test_crash();
  test_updater();
  test_cf_pack();
  test_elyby();
  test_theme();
  test_headless();
  test_packs();
  test_pack_update();
  test_packfiles();
  test_servers();
  test_portable();
  test_extimport();
  test_secrets();
#ifndef _WIN32
  test_keystore();
#endif
  test_discord();
  test_friendly_errors();
  test_appimage_update();
  std::cout << (checks - failures) << "/" << checks << " checks passed\n";
  return failures ? 1 : 0;
}
