// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include <GLFW/glfw3.h>

#include <cstdio>
#include <chrono>
#include <cstring>
#include <thread>
#include <set>
#include <string>
#include <vector>

#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include "headless.hpp"
#include "i18n.hpp"
#include "image.hpp"
#include "settings.hpp"
#include "ui.hpp"
#include "updater.hpp"
#include "util.hpp"

#ifdef _WIN32
extern "C" __declspec(dllimport) unsigned int __stdcall timeBeginPeriod(unsigned int);   // winmm
#endif

using namespace ftl;

// Fonts the base font may lack (Chinese, Japanese, Korean, Indic, Thai). They are merged behind the base font; ImGui
// rasterises glyphs only when they are drawn, so a big system font costs nothing until it is needed.
struct FontCand { const char* path; int index; };

static std::vector<FontCand> fallback_fonts(const std::string& lang) {
  const bool ja = lang == "ja", ko = lang == "ko", zhTW = lang == "zh-tw" || lang == "zh-hant";
  std::vector<FontCand> v;
#ifdef _WIN32
  const FontCand jp[] = {{"C:\\Windows\\Fonts\\YuGothM.ttc", 0}, {"C:\\Windows\\Fonts\\meiryo.ttc", 0}};
  const FontCand kr[] = {{"C:\\Windows\\Fonts\\malgun.ttf", 0}};
  const FontCand sc[] = {{"C:\\Windows\\Fonts\\msyh.ttc", 0}, {"C:\\Windows\\Fonts\\simsun.ttc", 0}};
  const FontCand tc[] = {{"C:\\Windows\\Fonts\\msjh.ttc", 0}};
  const FontCand other[] = {{"C:\\Windows\\Fonts\\nirmala.ttf", 0}, {"C:\\Windows\\Fonts\\leelawui.ttf", 0}, {"C:\\Windows\\Fonts\\seguisym.ttf", 0}};
#elif defined(__APPLE__)
  const FontCand jp[] = {{"/System/Library/Fonts/\xE3\x83\x92\xE3\x83\xA9\xE3\x82\xAE\xE3\x83\x8E\xE8\xA7\x92\xE3\x82\xB4\xE3\x82\xB7\xE3\x83\x83\xE3\x82\xAF W3.ttc", 0}};
  const FontCand kr[] = {{"/System/Library/Fonts/AppleSDGothicNeo.ttc", 0}};
  const FontCand sc[] = {{"/System/Library/Fonts/PingFang.ttc", 0}, {"/System/Library/Fonts/STHeiti Light.ttc", 0}};
  const FontCand tc[] = {{"/System/Library/Fonts/PingFang.ttc", 0}};
  const FontCand other[] = {{"/System/Library/Fonts/Supplemental/Arial Unicode.ttf", 0}};
#else
  const char* noto[] = {"/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc", "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
                        "/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc", "/usr/share/fonts/google-noto-cjk/NotoSansCJK-Regular.ttc",
                        "/usr/share/fonts/noto/NotoSansCJK-Regular.ttc"};
  // Noto Sans CJK .ttc order: 0 JP, 1 KR, 2 SC, 3 TC
  std::vector<FontCand> jp, kr, sc, tc;
  for (const char* n : noto) { jp.push_back({n, 0}); kr.push_back({n, 1}); sc.push_back({n, 2}); tc.push_back({n, 3}); }
  const FontCand wqy[] = {{"/usr/share/fonts/truetype/wqy/wqy-microhei.ttc", 0}, {"/usr/share/fonts/wenquanyi/wqy-microhei/wqy-microhei.ttc", 0},
                          {"/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf", 0}, {"/usr/share/fonts/truetype/unifont/unifont.ttf", 0}};
  for (auto& c : wqy) { sc.push_back(c); jp.push_back(c); kr.push_back(c); tc.push_back(c); }
  const FontCand other[] = {{"/usr/share/fonts/truetype/noto/NotoSansDevanagari-Regular.ttf", 0}, {"/usr/share/fonts/truetype/noto/NotoSansThai-Regular.ttf", 0}};
#endif
  auto add = [&](const auto& list) { for (auto& c : list) v.push_back(c); };
  if (ja) { add(jp); add(sc); add(kr); }
  else if (ko) { add(kr); add(sc); add(jp); }
  else if (zhTW) { add(tc); add(sc); add(jp); add(kr); }
  else { add(sc); add(jp); add(kr); add(tc); }
  add(other);
  return v;
}

static void merge_fallback_fonts(float sizePx) {
  ImGuiIO& io = ImGui::GetIO();
  auto& gs = ftl::global_settings();
  std::string lang = gs.language.empty() ? ftl::system_language() : gs.language;
  int cjkAdded = 0;
  std::set<std::string> seen;
  for (auto& c : fallback_fonts(lower(lang))) {
    std::error_code ec;
    if (!fs::exists(fs::u8path(c.path), ec)) continue;
    bool isCjk = cjkAdded < 4 && (strstr(c.path, "CJK") || strstr(c.path, "msyh") || strstr(c.path, "YuGoth") || strstr(c.path, "meiryo") ||
                                  strstr(c.path, "malgun") || strstr(c.path, "simsun") || strstr(c.path, "msjh") || strstr(c.path, "PingFang") ||
                                  strstr(c.path, "Hiragino") || strstr(c.path, "AppleSDGothic") || strstr(c.path, "STHeiti") || strstr(c.path, "wqy") ||
                                  strstr(c.path, "Droid") || strstr(c.path, "unifont"));
    std::string key = std::string(c.path) + "#" + std::to_string(c.index);
    if (!seen.insert(key).second) continue;
    ImFontConfig cfg;
    cfg.MergeMode = true;
    cfg.FontNo = c.index;
    if (io.Fonts->AddFontFromFileTTF(c.path, sizePx, &cfg) && isCjk) cjkAdded++;
  }
}

static void load_font(float sizePx) {
  ImGuiIO& io = ImGui::GetIO();
  const char* candidates[] = {
#ifdef _WIN32
      "C:\\Windows\\Fonts\\segoeui.ttf", "C:\\Windows\\Fonts\\arial.ttf",
#elif defined(__APPLE__)
      "/System/Library/Fonts/Supplemental/Arial.ttf", "/Library/Fonts/Arial.ttf",
#else
      "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/usr/share/fonts/TTF/DejaVuSans.ttf",
      "/usr/share/fonts/dejavu/DejaVuSans.ttf", "/usr/share/fonts/noto/NotoSans-Regular.ttf",
      "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf", "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
#endif
  };
  // A real TTF gives Cyrillic/Latin-extended names; the built-in font is the fallback.
  for (const char* c : candidates) {
    if (fs::exists(c) && io.Fonts->AddFontFromFileTTF(c, sizePx)) { merge_fallback_fonts(sizePx); return; }
  }
  io.Fonts->AddFontDefault();
  merge_fallback_fonts(sizePx);
}

static ImFont* load_mono(float sizePx) {
  const char* candidates[] = {
#ifdef _WIN32
      "C:\\Windows\\Fonts\\consola.ttf", "C:\\Windows\\Fonts\\cour.ttf",
#elif defined(__APPLE__)
      "/System/Library/Fonts/Menlo.ttc", "/System/Library/Fonts/Monaco.ttf",
#else
      "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf", "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
      "/usr/share/fonts/dejavu/DejaVuSansMono.ttf", "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf",
#endif
  };
  for (const char* c : candidates)
    if (fs::exists(c)) if (ImFont* f = ImGui::GetIO().Fonts->AddFontFromFileTTF(c, sizePx)) { merge_fallback_fonts(sizePx); return f; }
  return nullptr;
}

int main(int argc, char** argv) {
  fs::path root = default_data_root();
  if (fs::path p = portable_root(appimage_path().empty() ? self_exe().parent_path() : appimage_path().parent_path()); !p.empty()) root = p;   // portable.txt next to the exe
  for (int i = 1; i + 1 < argc; i++)
    if (!strcmp(argv[i], "--root")) root = argv[i + 1];
  init_paths(root);
  global_settings().load();

  {   // lumlauncher --launch <instance> [--account NAME]: run the game without opening the window
    ftl::HeadlessArgs ha = ftl::parse_headless_args(std::vector<std::string>(argv + 1, argv + argc));
    if (ha.launch) { int rc = ftl::run_headless_launch(ha); ftl::join_all_jobs(); return rc; }
  }

  if (!glfwInit()) { fprintf(stderr, "cannot initialise GLFW (no display?)\n"); return 1; }
  glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
  glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
  GLFWwindow* window = glfwCreateWindow(1180, 720, "Lumex Launcher - FourTimeStudio", nullptr, nullptr);
  if (!window) { fprintf(stderr, "cannot create window\n"); glfwTerminate(); return 1; }
  {   // window icon from assets/logo.png next to the executable (optional)
    auto dirs = ftl::i18n_dirs();
    std::string bytes; ftl::Image im;
    if (!dirs.empty() && ftl::read_file(dirs[0].parent_path() / "assets" / "logo.png", bytes) && ftl::decode_image(bytes, im) && im.w >= 64 && im.w == im.h) {
      int f = std::max(1, im.w / 128), n = im.w / f;
      std::vector<unsigned char> px((size_t)n * n * 4);
      for (int y = 0; y < n; y++) for (int x = 0; x < n; x++)
        for (int c = 0; c < 4; c++) {
          int sum = 0;
          for (int dy = 0; dy < f; dy++) for (int dx = 0; dx < f; dx++) sum += im.rgba[((size_t)(y * f + dy) * im.w + (x * f + dx)) * 4 + c];
          px[((size_t)y * n + x) * 4 + c] = (unsigned char)(sum / (f * f));
        }
      GLFWimage gi{n, n, px.data()};
      glfwSetWindowIcon(window, 1, &gi);
    }
  }
  glfwMakeContextCurrent(window);
  // Vsync off: on some Windows drivers (old Intel HD in particular) SwapBuffers with vsync spins the CPU.
  // The main loop below limits the frame rate itself and only renders when something changed.
  glfwSwapInterval(0);
#ifdef _WIN32
  timeBeginPeriod(1);   // 1 ms sleep granularity so the frame limiter is accurate (default is ~15.6 ms)
#endif

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;
  {
    auto& gs = ftl::global_settings();
    ftl::i18n_set(gs.language.empty() ? ftl::system_language() : gs.language, ftl::i18n_dirs());
  }
  load_font(17.0f);
  ImGui_ImplGlfw_InitForOpenGL(window, true);
  ImGui_ImplOpenGL3_Init("#version 130");
  ui::set_mono_font(load_mono(16.0f));
  ui::init(window);
  glfwSetDropCallback(window, [](GLFWwindow*, int n, const char** p) { ui::on_drop(n, p); });

  using Clock = std::chrono::steady_clock;
  auto lastFrame = Clock::now();
  while (!glfwWindowShouldClose(window)) {
    // Minimized: nothing is visible, so do not render at all.
    if (glfwGetWindowAttrib(window, GLFW_ICONIFIED)) {
      glfwWaitEventsTimeout(0.5);
      pump_jobs();
      continue;
    }
    const int fps = ui::redraw_fps();
    if (fps > 0) {
      // Do not rely on vsync alone: some drivers ignore it and the loop would spin at 100% of a core.
      auto next = lastFrame + std::chrono::microseconds(1000000 / fps);
      auto now = Clock::now();
      if (next > now) std::this_thread::sleep_for(next - now);
      glfwPollEvents();
    } else {
      glfwWaitEventsTimeout(0.5);
      // A fast mouse sends hundreds of events per second; never render more than ~60 frames from them.
      auto next = lastFrame + std::chrono::milliseconds(16);
      auto now = Clock::now();
      if (next > now) std::this_thread::sleep_for(next - now);
    }
    lastFrame = Clock::now();
    pump_jobs();
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();
    ui::frame();
    ImGui::Render();
    int w, h;
    glfwGetFramebufferSize(window, &w, &h);
    glViewport(0, 0, w, h);
    glClearColor(0.08f, 0.08f, 0.09f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    glfwSwapBuffers(window);
  }

  ui::shutdown();
  ImGui_ImplOpenGL3_Shutdown();
  ImGui_ImplGlfw_Shutdown();
  ImGui::DestroyContext();
  glfwDestroyWindow(window);
  glfwTerminate();
  return 0;
}
