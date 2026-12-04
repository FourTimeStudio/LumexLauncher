// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Offline unit tests for the pure/logic parts of the core (no network needed).
#include <cstdlib>
#include <iostream>

#include "archive.hpp"
#include "iconcache.hpp"
#include "java.hpp"
#include "i18n.hpp"
#include "image.hpp"
#include "launch.hpp"
#include "loaders.hpp"
#include "modpack.hpp"
#include "mods.hpp"
#include "mojang.hpp"
#include "skin.hpp"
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
  auto langs = i18n_available({dir});
  CHECK(langs.size() >= 2 && langs[0].code == "en");
  bool foundXx = false;
  for (auto& l : langs) if (l.code == "xx" && l.name == "Xish") foundXx = true;
  CHECK(foundXx);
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

int main() {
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
  std::cout << (checks - failures) << "/" << checks << " checks passed\n";
  return failures ? 1 : 0;
}
