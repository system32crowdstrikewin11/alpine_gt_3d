# APEX PASS — Native Android Vulkan Engine (`ApexEngine` v1.10.0)

Pure native C++20 / Vulkan `arm64-v8a` edition of **APEX PASS** — a zero-external-runtime-dependency 3D driving & supersonic flight engine featuring `VK_KHR_ray_query` HW-RT & 2-bounce Path Tracing, CS-RT fallback, conservative CPU occlusion culling, frustum culling, forest draw-call batching, 256×256 baked world lightmap, 512×512 8-band PBR trim sheet, 24-byte quantized GPU vertices (-45.5% vertex VRAM/BW), `ObjectPool` swap-pop pooling, multi-tier LOD0/1/2 cross-card impostors, compiler/linker tree shaking, full multi-footprint ASTC (`4x4`/`6x6`/`8x8` + `decode_mode`) / BCn / ETC2+EAC texture compression, GPU compute indirect particle system, flyable stealth Fighter Jet, Sun/Moon & volumetric clouds, VXGI 3D radiance lighting, vendored AMD FSR 3.1.4 + MFG 2x/3x/4x (MIT), vendored Qualcomm SGSR2 (BSD-3-Clause), universal custom Vulkan driver loader (`.zip`), true `ThreadPool` multi-threading, breakable guardrails, water splash physics, On-Foot mode, Photo/PT Screenshot Mode, and zero-server LAN/P2P/Wi-Fi Direct multiplayer.

> **Legacy WebGL2 Edition:** Moved out of `main` to keep `main` 100% pure native C++20/Vulkan. Find the archived single-file WebGL2 build on the [`legacy-web`](https://github.com/system32crowdstrikewin11/alpine_gt_3d/tree/legacy-web/web) branch.

## Downloads
Download signed `arm64-v8a` APKs and standalone source archives from **[GitHub Releases](https://github.com/system32crowdstrikewin11/alpine_gt_3d/releases)** (built & signed automatically via GitHub Actions with a persistent signing key so upgrades install seamlessly in-place).

## Repository Structure
- [`android-vulkan/`](android-vulkan/) — Custom zero-dependency **ApexEngine** C++20 + Vulkan 1.1/1.2+ native Android engine (`minSdk 26`, `targetSdk 35`, 16 KB ELF page-aligned)
- [`docs/screenshots/`](docs/screenshots/) — Real 1280×720 frames captured from the custom Vulkan renderer (`VK_LAYER_KHRONOS_validation`: 0 errors)
- [`.github/workflows/build-android.yml`](.github/workflows/build-android.yml) — Automated CI shader compilation, APK signing, and GitHub Release publishing

## Build from Source
```bash
cd android-vulkan
chmod +x app/scripts/compile_shaders.sh app/scripts/build_apk.sh
./app/scripts/build_apk.sh
```

## v1.10.0 Optimization Showcase (0 Validation Errors on `llvmpipe`)
![Alpine Viaduct Trim Sheet](docs/screenshots/vk_v20_viaduct_trim.png)
![Apex City Trim Sheet & Occlusion](docs/screenshots/vk_v20_city_trim_occ.png)
![Forest LOD0/LOD1/LOD2 Cross-Cards](docs/screenshots/vk_v20_forest_lod.png)
![POTATO Mode Baked World Lightmap](docs/screenshots/vk_v20_potato_baked_lm.png)

## v1.9.0 Vulkan Highlights (0 Validation Errors on `llvmpipe`)
![Supersonic Stealth Fighter Jet](docs/screenshots/vk_v19_jet_flight_afterburner.png)
![Path Traced 4-SPP Photo Mode](docs/screenshots/vk_v19_pt_photo.png)
![Blue Hour Moon & Stars](docs/screenshots/vk_v19_moon_clouds.png)
![Golden Hour Sun & Volumetric Clouds](docs/screenshots/vk_v19_sun_clouds.png)
![On-Foot Driver RT Reflections](docs/screenshots/vk_v19_driver_rt_reflection.png)
![GPU Compute Particles](docs/screenshots/vk_v19_gpu_particles.png)
![GFX, ASTC Codec & Driver UI](docs/screenshots/vk_v19_astc_gfx_ui.png)

## Third-Party Credits
- **AMD FidelityFX SDK v1.1.4** (`FSR3` upscaler + Optical Flow v5 + Frame Interpolation): MIT License
- **Qualcomm Snapdragon Game Super Resolution 2 (SGSR2)**: BSD-3-Clause License
