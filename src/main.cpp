// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
#include <GLFW/glfw3.h>

#include <cstdio>
#include <cstring>

#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include "i18n.hpp"
#include "image.hpp"
#include "settings.hpp"
#include "ui.hpp"
#include "util.hpp"

using namespace ftl;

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
    if (fs::exists(c) && io.Fonts->AddFontFromFileTTF(c, sizePx)) return;
  }
  io.Fonts->AddFontDefault();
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
    if (fs::exists(c)) if (ImFont* f = ImGui::GetIO().Fonts->AddFontFromFileTTF(c, sizePx)) return f;
  return nullptr;
}

int main(int argc, char** argv) {
  fs::path root = default_data_root();
  for (int i = 1; i + 1 < argc; i++)
    if (!strcmp(argv[i], "--root")) root = argv[i + 1];
  init_paths(root);
  global_settings().load();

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
  glfwSwapInterval(1);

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

  while (!glfwWindowShouldClose(window)) {
    if (ui::wants_redraw()) glfwPollEvents();
    else glfwWaitEventsTimeout(0.25);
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
