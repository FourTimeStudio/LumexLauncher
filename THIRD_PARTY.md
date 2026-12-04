# Third-party software

Lumex Launcher is released under the GNU GPL v3 (see `LICENSE`). It uses the following components, all under licences compatible with GPL-3.

| Component | Use | Licence |
|---|---|---|
| [Dear ImGui](https://github.com/ocornut/imgui) (vendored, `third_party/imgui`) | GUI | MIT |
| [nlohmann/json](https://github.com/nlohmann/json) (vendored, `third_party/nlohmann`) | JSON | MIT |
| [stb_image](https://github.com/nothings/stb) (vendored, `third_party/stb`) | PNG/JPEG decoding | MIT / public domain |
| [GLFW](https://www.glfw.org/) (system library) | windowing, input | zlib |
| [libcurl](https://curl.se/) (system library) | HTTP | curl licence (MIT-style) |
| [zlib](https://zlib.net/) (system library) | archives | zlib |
| [libwebp](https://developers.google.com/speed/webp) (optional, system library) | WebP mod icons | BSD-3-Clause |

Services the launcher talks to, each under its own terms: Mojang / Microsoft (game files, sign-in), Modrinth, CurseForge, Adoptium (Java runtimes), Ely.by (skins), Fabric, Quilt, Forge and NeoForge (loader metadata and installers).

Lumex Launcher is not an official Minecraft product and is not approved by or associated with Mojang or Microsoft. "Minecraft" is a trademark of Mojang Synergies AB.
