# APEX PASS — Native Android C++20 / Vulkan Game Engine (`ApexEngine`)

A custom, zero-dependency C++20 + Vulkan 1.1+ Android game engine (`arm64-v8a`, `minSdk 26`, `targetSdk 35`) running the **APEX PASS** 3D alpine highway GT game.

## Prebuilt APK
- `apex-pass-vulkan-arm64.apk` — 1.3 MB, 16 KB ELF page-aligned (`0x4000`), signed with APK Signature Scheme v2 & v3 (debug key).
- Install via ADB:
  ```bash
  adb install apex-pass-vulkan-arm64.apk
  ```

## Build from Source
### Option 1 — Direct CLI Build (NDK 27.3 + SDK build-tools 35.0.0)
```bash
chmod +x app/scripts/compile_shaders.sh app/scripts/build_apk.sh
./app/scripts/build_apk.sh
# Output: build/apk/apex-pass-vulkan-arm64.apk
```

### Option 2 — Android Studio
Open the root `apex-engine-android/` folder in Android Studio (uses `ndkVersion = "27.3.13750724"`, `cmake 3.22.1`, `compileSdk 35`).

### Option 3 — Headless Linux Vulkan Validation Build
Requires `libvulkan-dev`, `glslc`, `mesa-vulkan-drivers` (Lavapipe), and `vulkan-validationlayers`:
```bash
./app/scripts/compile_shaders.sh
cmake -S app/src/main/cpp -B build/linux-headless -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/linux-headless -j
(cd app && ../build/linux-headless/apex_headless)
```

## Key Engine Modules (`app/src/main/cpp/engine/`)
- `vk/VkContext.*` — Vulkan 1.1+ RHI (swapchain, staging uploads, mipmaps, 128B push constants, validation layers, headless PNG readback)
- `renderer/ApexRenderer.*` — Shadow map, live 6-face cubemap IBL, G-Buffer, dual-radius SSAO, bilateral blur, planar water reflections, 3D raymarched volumetric clouds, volumetric fog, HDR nitro FX, bloom, ACES tonemap
- `assets/ProceduralTextures.*` — Asphalt/concrete/rock/bark/guardrail Sobel normal & roughness maps, `noise256`, ASCII font atlas
- `assets/ModelImporter.*` — Zero-dep `.obj` / `.stl` importer, auto-adaptation, Manual Correction Mode & persistence
- `scene/Track.*`, `Forest.*`, `VehicleMeshes.*` — 3.2 km spline, river bridge, viaduct, rock gallery, 192×192 terrain, instanced forest & throttled grass ring, sculpted GT coupe
- `physics/VehiclePhysics.*` — 120 Hz substepping, 4-corner guardrail containment, dual-axle traffic collision, true ground-relative speedo, 35 km/h reverse cap, 5 presets
- `audio/AudioEngine.*` — Native AAudio real-time synth (engine RPM, tire scrub, chimes, procedural synthwave BGM)
- `ui/HudRenderer.*` — Hardware-accelerated Vulkan SDF UI, gauges, minimap, multi-touch controls, Garage & Correction Mode drawer
- `app/ApexApp.*` & `platform/android_main.cpp` — Cross-platform game loop, multi-touch pointer ID routing, JNI SAF file-picker bridge
