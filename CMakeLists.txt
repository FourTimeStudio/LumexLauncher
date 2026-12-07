cmake_minimum_required(VERSION 3.16)
project(LumexLauncher VERSION 0.1.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(MSVC)
  add_compile_options(/utf-8 /EHsc /W3)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX)
endif()
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(CURL REQUIRED)
find_package(ZLIB REQUIRED)
find_package(glfw3 3.3 REQUIRED)
find_package(OpenGL REQUIRED)
find_package(Threads REQUIRED)

find_package(WebP QUIET)
if(NOT WebP_FOUND)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(WEBP_PC QUIET IMPORTED_TARGET libwebp)
  endif()
endif()

# ---- core library (no GUI, no Qt) ----
add_library(lumcore STATIC
  src/util.cpp src/http.cpp src/archive.cpp src/settings.cpp src/instance.cpp
  src/java.cpp src/mojang.cpp src/loaders.cpp src/process.cpp src/launch.cpp
  src/auth.cpp src/skin.cpp src/mods.cpp src/image.cpp src/iconcache.cpp src/modpack.cpp src/worlds.cpp src/i18n.cpp src/crash.cpp src/updater.cpp src/theme.cpp src/headless.cpp src/packs.cpp src/packfiles.cpp src/servers.cpp src/secrets.cpp src/discord.cpp src/extimport.cpp)
target_include_directories(lumcore PUBLIC src third_party third_party/nlohmann)
target_link_libraries(lumcore PUBLIC CURL::libcurl ZLIB::ZLIB Threads::Threads)
if(WIN32)
  target_link_libraries(lumcore PUBLIC shell32 ole32 uuid ws2_32 crypt32)
endif()

if(TARGET WebP::webp)
  target_link_libraries(lumcore PUBLIC WebP::webp)
  target_compile_definitions(lumcore PUBLIC FTL_HAVE_WEBP)
  message(STATUS "WebP: enabled (CMake config)")
elseif(TARGET PkgConfig::WEBP_PC)
  target_link_libraries(lumcore PUBLIC PkgConfig::WEBP_PC)
  target_compile_definitions(lumcore PUBLIC FTL_HAVE_WEBP)
  message(STATUS "WebP: enabled (pkg-config)")
else()
  message(FATAL_ERROR "libwebp not found! Install libwebp-dev (Linux), webp via brew (macOS), or libwebp via vcpkg (Windows).")
endif()

target_compile_options(lumcore PRIVATE $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra -Wno-unused-parameter>)

# ---- headless CLI (handy for testing / scripting) ----
add_executable(lum-cli src/cli.cpp)
target_link_libraries(lum-cli PRIVATE lumcore)

# ---- GUI: Dear ImGui + GLFW + OpenGL ----
add_library(imgui STATIC
  third_party/imgui/imgui.cpp third_party/imgui/imgui_draw.cpp
  third_party/imgui/imgui_tables.cpp third_party/imgui/imgui_widgets.cpp third_party/imgui/misc/imgui_stdlib.cpp
  third_party/imgui/backends/imgui_impl_glfw.cpp
  third_party/imgui/backends/imgui_impl_opengl3.cpp)
target_include_directories(imgui PUBLIC third_party/imgui third_party/imgui/backends third_party/imgui/misc)
target_link_libraries(imgui PUBLIC glfw OpenGL::GL ${CMAKE_DL_LIBS})

add_executable(lumlauncher src/main.cpp src/ui.cpp)
if(WIN32)
  set_target_properties(lumlauncher PROPERTIES WIN32_EXECUTABLE TRUE)
  if(MSVC)
    set_target_properties(lumlauncher PROPERTIES LINK_FLAGS "/ENTRY:mainCRTStartup")
  endif()
endif()
if(WIN32)
  # Executable icon + version info (shown in Explorer, taskbar and the file properties).
  enable_language(RC)
  set(LUMEX_VER_MAJOR ${PROJECT_VERSION_MAJOR})
  set(LUMEX_VER_MINOR ${PROJECT_VERSION_MINOR})
  set(LUMEX_VER_PATCH ${PROJECT_VERSION_PATCH})
  configure_file(windows/lumex.rc.in ${CMAKE_CURRENT_BINARY_DIR}/lumex.rc @ONLY)
  target_sources(lumlauncher PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/lumex.rc)
endif()
if(MSVC)
  target_sources(lumlauncher PRIVATE windows/lumex.manifest)   # UTF-8 code page + long paths
  target_sources(lum-cli PRIVATE windows/lumex.manifest)
endif()
target_link_libraries(lumlauncher PRIVATE lumcore imgui)
if(WIN32)
  target_link_libraries(lumlauncher PRIVATE winmm)
endif()

# ---- tests (opt-in: they are developer tools, not shipped to users) ----
option(LUMEX_BUILD_TESTS "Build the offline unit tests (lum-tests)" OFF)
if(LUMEX_BUILD_TESTS)
  enable_testing()
  add_executable(lum-tests tests/tests.cpp)
  target_link_libraries(lum-tests PRIVATE lumcore)
  add_test(NAME core COMMAND lum-tests)
endif()

# Optional built-in CurseForge API key (kept out of the source tree):  cmake -DLUMEX_CURSEFORGE_KEY=... ..
set(LUMEX_CURSEFORGE_KEY "" CACHE STRING "CurseForge API key baked into this build")
if(LUMEX_CURSEFORGE_KEY)
  target_compile_definitions(lumcore PUBLIC LUMEX_CF_KEY="${LUMEX_CURSEFORGE_KEY}")
endif()

# Optional Discord application id for Rich Presence (not secret):  cmake -DLUMEX_DISCORD_CLIENT_ID=123... ..
set(LUMEX_DISCORD_CLIENT_ID "" CACHE STRING "Discord application id for Rich Presence")
if(LUMEX_DISCORD_CLIENT_ID)
  target_compile_definitions(lumcore PUBLIC LUMEX_DISCORD_ID="${LUMEX_DISCORD_CLIENT_ID}")
endif()

# Translation files travel next to the executable (lang/*.json hold the translations).
add_custom_target(lumex_lang ALL
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/lang $<TARGET_FILE_DIR:lumlauncher>/lang
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/assets $<TARGET_FILE_DIR:lumlauncher>/assets
  COMMENT "Copying translations and assets")
add_dependencies(lumex_lang lumlauncher)
install(DIRECTORY lang/ DESTINATION lang)
install(DIRECTORY assets/ DESTINATION assets)