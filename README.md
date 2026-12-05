<p align="center">
  <img src="assets/logo.png" alt="Lumex Launcher" width="180">
</p>

<h1 align="center">Lumex Launcher</h1>

<p align="center">
  A fast, lightweight Minecraft: Java Edition launcher written in C++17. No Qt, no Electron.<br>
  Made by <a href="https://fourtimestudio.com">FourTimeStudio</a> · Licensed under <a href="LICENSE">GPL-3.0</a>
</p>

<p align="center">
  <img src="docs/instances.png" alt="Lumex Launcher: instances" width="760">
</p>

## Features

- **Instances**: groups, icons, notes, play time, copy, per-instance settings that override the global ones.
- **Mod loaders**: Fabric, Quilt, Forge and NeoForge, all Minecraft versions including snapshots and old releases.
- **Mods, resource packs and shaders**: browse Modrinth and CurseForge, choose the exact version, install required dependencies with one confirmation (or automatically, your choice), enable and disable mods, check Modrinth and CurseForge mods for updates, drag and drop `.jar` files.
- **Modpacks**: import Modrinth `.mrpack` and CurseForge `.zip` packs (CurseForge needs the API key), export `.mrpack`.
- **Java**: downloads the right Java for each Minecraft version, or detects the ones already installed and lets you pick; memory presets.
- **Accounts**: Microsoft sign-in (device code) and offline accounts. Upload a skin to your Microsoft account with a 3D preview. Sign in with Ely.by to see your Ely.by skin in the game itself (through authlib-injector, downloaded on first use), or use Ely.by skins for offline names in the viewer.
- **Worlds and screenshots**: world list with zip backups and restore, screenshot gallery.
- **Console**: live game output with filter, per-game tabs, copy and stop.
- **Crash analyzer**: recognises common causes (not enough memory, wrong Java, missing mod dependencies, duplicate mods, mixin errors, GPU driver) and can upload a cleaned log to mclo.gs.
- **Crash notice and launch hooks**: wrapper command (for example `gamemoderun`), pre-launch and post-exit commands, environment variables.
- **Self-update**: checks GitHub Releases on start, shows the release notes and updates itself in place after one click (can be turned off in Settings).
- **Looks**: dark and light themes, smooth animations that can be switched off, UI scale.
<<<<<<< HEAD
- **Languages**: English and other languages I will add it in the future
=======
- **Languages**: English and Russian built in; translations are plain JSON files in `lang/` (see TRANSLATING.md).
>>>>>>> 90b3d5b (Auto-update, CurseForge pack import, Ely.by login, crash analyzer and other features :))
- **Small and quick**: one native executable, software-rendered skin viewer, starts instantly.

Status: tested on Windows and Linux. macOS should build but has not been tested. The project is young, so expect rough edges and please report them.

## Download

Release builds will appear on the [Releases](../../releases) page. Until then, build it yourself (below).

## Build from source

You need a C++17 compiler, CMake 3.16 or newer, libcurl, zlib, GLFW 3.3+ and OpenGL. Dear ImGui, nlohmann/json and stb_image are included in `third_party/`; libwebp is optional (WebP mod icons).

```sh
# Debian / Ubuntu
sudo apt install build-essential cmake libcurl4-openssl-dev zlib1g-dev libglfw3-dev libwebp-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/ftlauncher              # the launcher
./build/ftl-cli                 # command-line tool: create, launch, search, ...
ctest --test-dir build          # offline unit tests (opt-in, see below)
```

Unit tests are not built by default, so a normal build contains only the launcher and the CLI. Configure with `-DLUMEX_BUILD_TESTS=ON` to build `lum-tests`, then run `ctest --test-dir build` (add `-C Debug` when using a multi-config generator such as Visual Studio).

On Windows use [vcpkg](https://vcpkg.io) (`curl zlib glfw3`) with Visual Studio or Ninja and the same CMake commands. The `lang/` and `assets/` folders are copied next to the executable by the build; keep them there when you move it.

Your data (instances, accounts, settings) lives in `~/.local/share/LumexLauncher` on Linux and `%APPDATA%\LumexLauncher` on Windows. Use `--root DIR` to put it somewhere else.

### Optional build settings

| Option | Meaning |
|---|---|
| `-DLUMEX_CURSEFORGE_KEY=...` | Bakes a default CurseForge API key into your own build. Without it, users paste a key in Settings. **Never commit a key.** |
| `-DLUMEX_BUILD_TESTS=ON` | Builds the offline unit tests (`lum-tests`). Off by default; developers only. |

## Setting up online features

- **Microsoft sign-in**: works out of the box with the Lumex application ID. If you fork the project, register your own app in the Azure portal (personal accounts, public client flow allowed), request Minecraft API access at <https://aka.ms/AppRegInfo>, and put its ID in *Settings, Services*.
- **CurseForge**: the CurseForge API needs a free key from <https://console.curseforge.com>. Paste it in *Settings, Services*. Modrinth needs no key.

<<<<<<< HEAD
=======
## Known limitations

- Offline accounts show Ely.by skins only in the launcher's viewer; for the skin to appear in the game, add an Ely.by account (Accounts page).

The full to-do list is tracked in the issues once the repository is public. Good first areas: more languages, Linux packaging.

## Releases and updates

The launcher looks at the latest [GitHub release](../../releases) when it starts. If it is newer than the running version and has a package for your system, a dialog offers *Update and restart*: the package is downloaded, checked against the SHA-256 digest GitHub publishes, and its files replace the old ones (the running executable is renamed to `.old` and removed on the next start). If the folder is not writable, the dialog only links to the release page.

For maintainers: bump `kAppVersion` in `src/util.hpp` and `VERSION` in `CMakeLists.txt`, then push a tag such as `v0.2.0`. The workflow refuses to publish when the tag and `kAppVersion` differ, and attaches `lumex-windows-x64.zip`, `lumex-linux-x86_64.tar.gz` and `lumex-macos.tar.gz`. These exact names are what the updater looks for. Pre-releases and drafts are never offered.

>>>>>>> 90b3d5b (Auto-update, CurseForge pack import, Ely.by login, crash analyzer and other features :))
## Contributing

Pull requests are welcome. Please keep changes focused, run `ctest` (configure with `-DLUMEX_BUILD_TESTS=ON`) before sending, and keep the interface text translatable: wrap visible strings in `tr("...")` and run `python3 tools/extract_strings.py` to refresh `lang/en.json`. Translations are plain JSON, see [TRANSLATING.md](TRANSLATING.md).

## Support the Project

Lumex Launcher is free and open-source software developed independently. If you find it useful and want to support further development, any contribution is greatly appreciated:

* **TON:** `UQBiGKMRU7AsEhwchcmRs9xvkaEnBNbIGXA3fS2EhtLQUiJ8`
* **Litecoin (LTC):** `ltc1qxmt9y0uyrj8tcyqjdanrzat0mtxsrranv7xzv6`

## License

Copyright (C) 2026 FourTimeStudio

Lumex Launcher is free software: you can redistribute it and modify it under the terms of the GNU General Public License version 3 (see [LICENSE](LICENSE)). It is distributed without any warranty. Bundled and linked third-party components are listed in [THIRD_PARTY.md](THIRD_PARTY.md).

Lumex Launcher is not an official Minecraft product. It is not approved by or associated with Mojang or Microsoft. "Minecraft" is a trademark of Mojang Synergies AB.
