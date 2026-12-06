// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 FourTimeStudio
// Dear ImGui front-end.
#pragma once
struct GLFWwindow;

namespace ftl::ui {
void init(GLFWwindow* window);
void set_mono_font(void* imfont);  // ImFont* used by the console (optional)
void frame();
void shutdown();   // stops running games, joins workers
bool wants_redraw();
// Target frame rate while continuous redraw is needed: 60 for animations, 30 for progress/console/skin.
int redraw_fps();
void on_drop(int count, const char** paths);  // files dropped on the window
}  // namespace ftl::ui
