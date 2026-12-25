# APEX PASS — Alpine Highway GT (WebGL2 & Native Android Vulkan)

Two self-contained editions of **APEX PASS**, a 3D Alpine Highway GT driving game featuring SSAO, directional shadows, live cubemap reflections, planar water reflections, Worley caustics, 3D raymarched volumetric clouds, volumetric fog, HDR nitro exhaust fire, procedural audio/BGM, vehicle tuning, and custom 3D car importing with Manual Correction Mode.

## Downloads
- **[`releases/apex-pass-vulkan-arm64.apk`](releases/apex-pass-vulkan-arm64.apk)** — Signed `arm64-v8a` Android APK (1.3 MB, `minSdk 26`, `targetSdk 35`, 16 KB ELF page-aligned, Vulkan 1.1+)
- **[`releases/apex-pass-vulkan-source.zip`](releases/apex-pass-vulkan-source.zip)** — Standalone clean Android/Vulkan source ZIP (161 KB)
- **[`web/alpine_gt_3d_v2.html`](web/alpine_gt_3d_v2.html)** — Zero-dependency single-file WebGL2 browser build

## Repository Structure
- [`web/alpine_gt_3d_v2.html`](web/alpine_gt_3d_v2.html) — Self-contained WebGL2 edition (FBX/GLB/glTF/OBJ/STL car importer, Garage & Tuning, Manual Correction Mode, volumetric clouds, Web Audio SFX/BGM, Fullscreen `F`)
- [`android-vulkan/`](android-vulkan/) — Custom zero-dependency **ApexEngine** C++20 + Vulkan 1.1+ native Android port (24 GLSL 450 → SPIR-V shaders, AAudio real-time synth, hardware-accelerated Vulkan SDF HUD & multi-touch controls, `.obj`/`.stl` car import, 120 Hz vehicle physics, Linux Lavapipe headless validation runner)
- [`releases/`](releases/) — Ready-to-install signed APK and standalone source code archive
- [`docs/screenshots/`](docs/screenshots/) — Real 1280×720 frames captured from the custom Vulkan renderer (`VK_LAYER_KHRONOS_validation`: 0 errors)

## Quick Start
### Install Android APK
```bash
adb install releases/apex-pass-vulkan-arm64.apk
```
### Build Android APK from Source (NDK 27.3 + SDK build-tools 35.0.0)
```bash
cd android-vulkan
chmod +x app/scripts/compile_shaders.sh app/scripts/build_apk.sh
./app/scripts/build_apk.sh
```
### Run WebGL2 Edition
Open `web/alpine_gt_3d_v2.html` in any modern WebGL2 browser.

## Vulkan Engine Screenshots (0 Validation Errors)
![Title Screen Golden Hour](docs/screenshots/vk_title_golden.jpg)
![Driving HUD & HDR Nitro](docs/screenshots/vk_driving_hud.jpg)
![River Bridge Sunset](docs/screenshots/vk_river_sunset.jpg)
![Manual Correction Mode](docs/screenshots/vk_corr_mode.jpg)
