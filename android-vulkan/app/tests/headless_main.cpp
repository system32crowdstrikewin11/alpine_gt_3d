#include "../src/main/cpp/engine/app/ApexApp.h"
#include "../src/main/cpp/engine/core/ThreadPool.h"
#include "../src/main/cpp/engine/vk/CustomDriverLoader.h"
#include "../src/main/cpp/engine/assets/AstcEncoder.h"
#include "../src/main/cpp/engine/assets/BcnEncoder.h"
#include "../src/main/cpp/engine/assets/Etc2Encoder.h"
#include "../src/main/cpp/engine/assets/ModelImporter.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>
#include <filesystem>
#include <fstream>

using namespace apex;

static bool capture(VkContext& vk, ApexApp& app, const std::string& path) {
    uint32_t imgIdx = 0;
    if (!vk.beginFrame(imgIdx)) return false;
    app.tickAndRender(vk, 0.016f, imgIdx);
    vk.endFrame(imgIdx);
    std::vector<uint8_t> rgba;
    if (!vk.readbackHeadlessRGBA(rgba)) return false;
    return VkContext::writeSimplePNG(path, rgba.data(), vk.swapExtent.width, vk.swapExtent.height);
}

static bool captureHeld(VkContext& vk, ApexApp& app, const std::string& path) {
    uint32_t imgIdx = 0;
    if (!vk.beginFrame(imgIdx)) return false;
    app.renderHeldFrame(vk, 0.016f, imgIdx);
    vk.endFrame(imgIdx);
    std::vector<uint8_t> rgba;
    if (!vk.readbackHeadlessRGBA(rgba)) return false;
    return VkContext::writeSimplePNG(path, rgba.data(), vk.swapExtent.width, vk.swapExtent.height);
}

static void logFrameStats(const ApexApp& app, const char* tag) {
    const auto& r = app.renderer();
    APEX_LOGI("[%s] res=%ux%u->%ux%u chunks=%u/%u rt=%d up=%d fg=%dx/%d wth=%d tex=%s brk=%d off=%d smoke=%zu",
              tag, r.renderW(), r.renderH(), r.lastSwapW(), r.lastSwapH(),
              r.lastCulledChunks(), r.lastDrawnChunks(),
              app.hudState().rtMode, app.hudState().upMode,
              app.hudState().fgMult, r.fgReady() ? 1 : 0,
              app.hudState().weatherIdx, app.hudState().texFormatLabel.c_str(),
              app.car().brokenBarrierCount, app.car().offRoad ? 1 : 0, app.smoke().size());
}

static std::vector<uint8_t> buildMiniGlbTriangle() {
    // Minimal spec-compliant uncompressed binary glTF 2.0 (1 triangle mesh)
    float verts[9] = { -1.0f, 0.0f, -1.0f,  1.0f, 0.0f, -1.0f,  0.0f, 1.5f, 2.0f };
    uint16_t idx[4] = { 0, 1, 2, 0 }; // padded to 4-byte boundary (8 bytes)
    std::vector<uint8_t> bin;
    bin.resize(sizeof(verts) + sizeof(idx));
    std::memcpy(bin.data(), verts, sizeof(verts));
    std::memcpy(bin.data() + sizeof(verts), idx, sizeof(idx));

    std::string json =
        R"({"asset":{"version":"2.0"},"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0,"name":"body"}],)"
        R"("meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1}]}],)"
        R"("buffers":[{"byteLength":44}],)"
        R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36,"target":34962},)"
        R"({"buffer":0,"byteOffset":36,"byteLength":6,"target":34963}],)"
        R"("accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[-1,0,-1],"max":[1,1.5,2]},)"
        R"({"bufferView":1,"componentType":5123,"count":3,"type":"SCALAR"}]})";
    while ((json.size() & 3u) != 0) json.push_back(' ');

    uint32_t totalLen = 12u + 8u + (uint32_t)json.size() + 8u + (uint32_t)bin.size();
    std::vector<uint8_t> glb(totalLen, 0);
    auto putU32 = [&](size_t off, uint32_t v) { std::memcpy(glb.data() + off, &v, 4); };
    putU32(0, 0x46546C67u); // 'glTF'
    putU32(4, 2u);
    putU32(8, totalLen);
    putU32(12, (uint32_t)json.size());
    putU32(16, 0x4E4F534Au); // 'JSON'
    std::memcpy(glb.data() + 20, json.data(), json.size());
    size_t binOff = 20 + json.size();
    putU32(binOff, (uint32_t)bin.size());
    putU32(binOff + 4, 0x004E4942u); // 'BIN\0'
    std::memcpy(glb.data() + binOff + 8, bin.data(), bin.size());
    return glb;
}

int main() {
    std::string outDir = "tests/out";
    std::filesystem::create_directories(outDir);
    std::filesystem::remove(outDir + "/apex_gfx_v1.cfg");
    std::filesystem::remove(outDir + "/apex_gfx_v2.cfg");

    // 0) ThreadPool, CustomDriverLoader & native GLB unit tests (CPU-only)
    {
        std::atomic<uint64_t> sum{0};
        ThreadPool::global().parallelFor(1024, 64, [&](size_t a, size_t b) {
            uint64_t local = 0;
            for (size_t i = a; i < b; ++i) local += i;
            sum.fetch_add(local, std::memory_order_relaxed);
        });
        const uint64_t expect = 1023ull * 1024ull / 2ull;
        APEX_LOGI("ThreadPool unit test: threads=%u sum=%llu expect=%llu",
                  ThreadPool::global().workerCount(), (unsigned long long)sum.load(), (unsigned long long)expect);
        if (sum.load() != expect) { APEX_LOGE("ThreadPool test FAILED!"); return 20; }

        // CustomDriverLoader sentinel rollback & listing test
        std::string drvRoot = CustomDriverLoader::driversRootDir(outDir) + "/fake_turnip";
        std::filesystem::create_directories(drvRoot);
        {
            std::ofstream mf(drvRoot + "/meta.json");
            mf << R"({"name":"Turnip Test ICD","libraryName":"libvulkan_freedreno.so","driverVersion":"25.0"})";
            std::ofstream sf(drvRoot + "/libvulkan_freedreno.so");
            sf << "stub";
        }
        auto list = CustomDriverLoader::listInstalled(outDir);
        CustomDriverLoader::setActive(outDir, "fake_turnip");
        CustomDriverInfo actInfo;
        bool activeOk = CustomDriverLoader::getActive(outDir, actInfo) && (actInfo.id == "fake_turnip");
        // Simulate crash before clearBootSentinel() and verify tryOpenActive() auto-reverts to SYSTEM VULKAN
        CustomDriverLoader::armBootSentinel(outDir);
        CustomDriverLoader loader;
        bool opened = loader.tryOpenActive(outDir);
        CustomDriverInfo afterInfo;
        bool clearOk = !opened && !CustomDriverLoader::getActive(outDir, afterInfo);
        APEX_LOGI("CustomDriverLoader unit test: count=%zu activeOk=%d cleared=%d status='%s'",
                  list.size(), activeOk ? 1 : 0, clearOk ? 1 : 0, loader.status().c_str());
        if (list.empty() || !activeOk || !clearOk) {
            APEX_LOGE("CustomDriverLoader test FAILED!"); return 21;
        }
        std::filesystem::remove_all(CustomDriverLoader::driversRootDir(outDir));

        // Native uncompressed GLB binary importer test
        auto glb = buildMiniGlbTriangle();
        RawModel rm; std::string err;
        bool glbOk = parseModelBytes("mini_test.glb", glb.data(), glb.size(), rm, err);
        APEX_LOGI("Native GLB importer test: ok=%d parts=%zu verts=%zu tris=%zu err='%s'",
                  glbOk ? 1 : 0, rm.parts.size(),
                  rm.parts.empty() ? 0 : rm.parts[0].mesh.verts.size(),
                  rm.parts.empty() ? 0 : rm.parts[0].mesh.indices.size() / 3, err.c_str());
        if (!glbOk || rm.parts.empty() || rm.parts[0].mesh.indices.size() != 3) {
            APEX_LOGE("GLB importer test FAILED!"); return 22;
        }
    }

    PlatformIO io;
    io.shaderDir = "src/main/assets/shaders";
    io.filesDir = outDir;

    VkContext vk;
    if (!vk.initHeadless(1280, 720, true)) {
        APEX_LOGE("Headless Vulkan initialization failed!");
        return 1;
    }

    ApexApp app;
    if (!app.init(io, vk, false)) {
        APEX_LOGE("ApexApp initialization failed!");
        vk.shutdown();
        return 1;
    }

    APEX_LOGI("Backends: HW-RT=%d PT=%d CS-RT=%d FSR3.1.4=%d SGSR2=%d FG=%d MFG=%d R11=%d UMA=%d LAZY=%d ASTC=%d BC=%d ETC2=%d TEX=%s",
              app.hudState().rtSupported ? 1 : 0,
              app.hudState().ptSupported ? 1 : 0,
              app.hudState().computeSupported ? 1 : 0,
              app.hudState().fsr3Supported ? 1 : 0,
              app.hudState().sgsr2Supported ? 1 : 0,
              app.hudState().fgCapable ? 1 : 0,
              app.hudState().mfgCapable ? 1 : 0,
              vk.b10g11r11Supported ? 1 : 0,
              vk.umaZeroCopy ? 1 : 0,
              vk.lazyTransientSupported ? 1 : 0,
              vk.astcLdrSupported ? 1 : 0,
              vk.bcSupported ? 1 : 0,
              vk.etc2Supported ? 1 : 0,
              app.hudState().texFormatLabel.c_str());

    // 1) Forward boost accel & reverse cap
    app.applyAction(vk, UIAction::StartRace);
    for (int i = 0; i < 120; ++i) app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, true});
    APEX_LOGI("Forward boost test: speed=%.1f km/h gear=%s rpm=%.0f", app.car().speed, app.car().gearLabel(), app.car().rpm);
    if (app.car().speed < 80.0f) { APEX_LOGE("Forward accel too slow!"); return 2; }

    for (int i = 0; i < 240; ++i) app.stepSimOnly(1.0f / 60.0f, {0, 1.0f, 0, 0, false, false});
    APEX_LOGI("Reverse cap test: speed=%.1f km/h vF=%.2f m/s gear=%s", app.car().speed, app.car().vForward, app.car().gearLabel());
    if (std::string(app.car().gearLabel()) != "R" || app.car().speed > 38.0f) {
        APEX_LOGE("Reverse gear or cap check failed!"); return 3;
    }

    // 2) ASTC 4x4 + BC1/BC3/BC5 + ETC2 RGB8 / EAC RG11 unit tests
    {
        std::vector<uint8_t> flat(64 * 64 * 4);
        for (size_t i = 0; i < 64 * 64; ++i) { flat[i*4+0]=128; flat[i*4+1]=128; flat[i*4+2]=255; flat[i*4+3]=255; }
        std::vector<uint8_t> grad(64 * 64 * 4), nrm(64 * 64 * 4);
        uint32_t rng = 424242u;
        for (uint32_t y = 0; y < 64; ++y) {
            for (uint32_t x = 0; x < 64; ++x) {
                rng = rng * 1664525u + 1013904223u;
                int n = (int)((rng >> 24) & 31) - 16;
                size_t i = (y * 64 + x) * 4;
                grad[i+0] = (uint8_t)std::clamp((int)(x * 4) + n, 0, 255);
                grad[i+1] = (uint8_t)std::clamp((int)(y * 4) - n, 0, 255);
                grad[i+2] = (uint8_t)std::clamp(200 - (int)(x + y) + n, 0, 255);
                grad[i+3] = 255;

                float nx = std::sin((float)x * 0.25f) * 0.45f;
                float ny = std::cos((float)y * 0.22f) * 0.45f;
                float nz = std::sqrt(std::max(0.0f, 1.0f - nx*nx - ny*ny));
                nrm[i+0] = (uint8_t)std::clamp((int)std::round((nx * 0.5f + 0.5f) * 255.0f), 0, 255);
                nrm[i+1] = (uint8_t)std::clamp((int)std::round((ny * 0.5f + 0.5f) * 255.0f), 0, 255);
                nrm[i+2] = (uint8_t)std::clamp((int)std::round((nz * 0.5f + 0.5f) * 255.0f), 0, 255);
                nrm[i+3] = 255;
            }
        }
        auto fc = encodeAstc4x4MipChain(flat.data(), 64, 64, false, true, true);
        auto gc = encodeAstc4x4MipChain(grad.data(), 64, 64, false, false, true);
        double fPsnr = fc.empty() ? -1.0 : computeAstc4x4Psnr(flat.data(), 64, 64, fc[0]);
        double gPsnr = gc.empty() ? -1.0 : computeAstc4x4Psnr(grad.data(), 64, 64, gc[0]);
        APEX_LOGI("ASTC 4x4 unit test: mips=%zu flatPSNR=%.2fdB gradPSNR=%.2fdB", gc.size(), fPsnr, gPsnr);
        if (fc.size() != 7 || fPsnr < 90.0 || gPsnr < 32.0) { APEX_LOGE("ASTC FAILED!"); return 8; }

        auto bc1Flat = encodeBc1MipChain(flat.data(), 64, 64, false, true);
        auto bc1Grad = encodeBc1MipChain(grad.data(), 64, 64, false, true);
        auto bc3Grad = encodeBc3MipChain(grad.data(), 64, 64, false, true);
        auto bc5Nrm  = encodeBc5MipChain(nrm.data(), 64, 64, true, true);
        double bc1F = bc1Flat.empty() ? -1.0 : computeBc1Psnr(flat.data(), 64, 64, bc1Flat[0]);
        double bc1G = bc1Grad.empty() ? -1.0 : computeBc1Psnr(grad.data(), 64, 64, bc1Grad[0]);
        double bc5P = bc5Nrm.empty() ? -1.0 : computeBc5NormalPsnr(nrm.data(), 64, 64, bc5Nrm[0]);
        APEX_LOGI("BCn unit test: BC1 mips=%zu flat=%.2fdB grad=%.2fdB | BC3=%zu | BC5 nrm=%.2fdB",
                  bc1Grad.size(), bc1F, bc1G, bc3Grad.size(), bc5P);
        if (bc1Flat.size() != 7 || bc1F < 39.0 || bc1G < 30.0 || bc3Grad.size() != 7 || bc5P < 40.0) {
            APEX_LOGE("BCn FAILED!"); return 9;
        }

        auto etcFlat = encodeEtc2RgbMipChain(flat.data(), 64, 64, false, true);
        auto etcGrad = encodeEtc2RgbMipChain(grad.data(), 64, 64, false, true);
        auto eacNrm  = encodeEacRg11MipChain(nrm.data(), 64, 64, true, true);
        double eF = etcFlat.empty() ? -1.0 : computeEtc2RgbPsnr(flat.data(), 64, 64, etcFlat[0]);
        double eG = etcGrad.empty() ? -1.0 : computeEtc2RgbPsnr(grad.data(), 64, 64, etcGrad[0]);
        double eN = eacNrm.empty() ? -1.0 : computeEacRg11NormalPsnr(nrm.data(), 64, 64, eacNrm[0]);
        APEX_LOGI("ETC2/EAC unit test: ETC2 mips=%zu flat=%.2fdB grad=%.2fdB (8:1) | EAC_RG11 nrm=%.2fdB (4:1)",
                  etcGrad.size(), eF, eG, eN);
        if (etcFlat.size() != 7 || eF < 35.0 || eG < 26.0 || eacNrm.size() != 7 || eN < 36.0) {
            APEX_LOGE("ETC2/EAC FAILED!"); return 23;
        }
    }

    // 3) Breakable barrier + off-road + debris + brake lockup smoke test
    app.applyAction(vk, UIAction::StartCruise);
    app.setStateForCapture(1, 0, false, false, 65.0f, 0.0f, 0.16f, 6.8f);
    for (int i = 0; i < 45; ++i) app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, true});
    for (int i = 0; i < 65; ++i) app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 1.0f, false, false}); // smash right guardrail!
    for (int i = 0; i < 20; ++i) app.stepSimOnly(1.0f / 60.0f, {0, 1.0f, 0, 0, true, false});   // lockup brake/drift smoke!
    int nSparks = 0, nLock = 0, nDust = 0;
    for (const auto& s : app.smoke()) {
        if (s.kind == 5) nSparks++;
        else if (s.kind == 3) nLock++;
        else if (s.kind == 4) nDust++;
    }
    APEX_LOGI("Break barrier / off-road / smoke test: broken=%d debris=%zu offRoad=%d smoke=%zu (sparks=%d lock=%d dust=%d)",
              app.car().brokenBarrierCount, app.car().debris.size(), app.car().offRoad ? 1 : 0,
              app.smoke().size(), nSparks, nLock, nDust);
    if (app.car().brokenBarrierCount < 1) { APEX_LOGE("Barrier failed to break!"); return 24; }
    capture(vk, app, outDir + "/vk_v18_break_barrier_smoke.png");
    logFrameStats(app, "v18_break_barrier_smoke");

    // 4) Close-up High-Poly GT Supercar + Clearcoat + Interior + Concave Wheels
    app.setGradeForCapture(0, true);
    app.setWeatherForCapture(0, 0.0f);
    app.setStateForCapture(0, 0, false, false, 16.0f, 2.38f, 0.17f, 4.9f);
    capture(vk, app, outDir + "/vk_v18_highpoly_gt_coat.png");
    logFrameStats(app, "v18_highpoly_gt_coat");

    // 5) Godrays & Soft RT/PT Shadows (Golden Hour / Sunset facing sun across peaks/trees/car!)
    {
        auto sunD = kTodPresets[2].sunDir.normalized(); // Sunset low sun!
        float yawToSun = std::atan2(-sunD.x, -sunD.z); // orbit camera opposite sun so camera looks toward sun past car & mountains!
        app.setWeatherForCapture(0, 0.0f);
        app.setGradeForCapture(0, true);
        if (app.hudState().ptSupported) {
            app.setStateForCapture(1, 2, false, false, kShowcaseSpots[0].sPos + 12.0f, yawToSun, 0.06f, 8.2f);
            app.applyAction(vk, UIAction::CycleCam); // chase -> hood
            app.applyAction(vk, UIAction::CycleCam); // hood -> orbit
            app.setStateForCapture(1, 2, false, false, kShowcaseSpots[0].sPos + 12.0f, yawToSun - app.car().yaw, 0.06f, 8.2f);
        } else {
            app.setStateForCapture(1, 2, false, false, kShowcaseSpots[0].sPos + 12.0f, 0.0f, 0.08f, 8.2f);
        }
        capture(vk, app, outDir + "/vk_v18_godrays_softshadow.png");
        logFrameStats(app, "v18_godrays_softshadow");
    }

    // 6) Realistic Water + Lake-Wide Splash Physics (drive into lake!)
    {
        app.setWeatherForCapture(0, 0.0f);
        app.applyAction(vk, UIAction::StartCruise);
        app.carMut().x = kLakeCX + 18.0f;
        app.carMut().z = kLakeCZ + 12.0f;
        app.carMut().y = kLakeY - 0.10f;
        app.carMut().yaw = 0.65f;
        app.carMut().vx = std::sin(0.65f) * 26.0f;
        app.carMut().vz = std::cos(0.65f) * 26.0f;
        app.carMut().speed = 93.0f;
        app.carMut().vForward = 26.0f;
        for (int i = 0; i < 20; ++i) app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, false});
        APEX_LOGI("Lake splash test: inWater=%d depth=%.2fm smoke=%zu",
                  app.car().inWater ? 1 : 0, app.car().waterDepth, app.smoke().size());
        if (!app.car().inWater) { APEX_LOGE("Expected car in lake water!"); return 25; }
        app.setStateForCapture(1, 1, false, false, -1.0f, 0.0f, 0.18f, 7.6f);
        capture(vk, app, outDir + "/vk_v18_water_splash.png");
        logFrameStats(app, "v18_water_splash");
    }

    // 7) Exit Car -> On-Foot Free Explore Mode (3rd person helmeted driver walking near parked GT)
    app.setWeatherForCapture(0, 0.0f);
    app.setStateForCapture(1, 0, false, false, 18.0f, 0.0f, 0.16f, 6.8f);
    app.setOnFootForCapture(true, false);
    for (int i = 0; i < 35; ++i) app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0.15f, false, false});
    APEX_LOGI("On-foot test: active=%d pos=(%.1f,%.1f,%.1f)",
              app.player().active ? 1 : 0, app.player().x, app.player().y, app.player().z);
    if (!app.player().active) { APEX_LOGE("On-foot failed!"); return 26; }
    capture(vk, app, outDir + "/vk_v18_onfoot.png");
    logFrameStats(app, "v18_onfoot");
    app.setOnFootForCapture(false, false);

    // 8) High-Speed Motion Blur Chase Cam
    app.setStateForCapture(1, 0, false, false, 40.0f, 0.0f, 0.16f, 6.8f);
    app.applyAction(vk, UIAction::StartRace);
    for (int i = 0; i < 80; ++i) app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, true});
    capture(vk, app, outDir + "/vk_v18_motionblur_w.png");
    app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, true});
    capture(vk, app, outDir + "/vk_v18_motionblur.png");
    logFrameStats(app, "v18_motionblur");

    // 9) POTATO Mode (low-spec FPS preset)
    app.setPotatoForCapture(true);
    app.setStateForCapture(1, 1, false, false, 24.0f, 0.0f, 0.16f, 6.8f);
    capture(vk, app, outDir + "/vk_v18_potato.png");
    logFrameStats(app, "v18_potato");
    app.setPotatoForCapture(false);

    // 10) Garage Tab 2 (GFX/DRV) UI showing ALL custom graphics sliders, Potato, Barrier Mode & Driver Loader
    app.setStateForCapture(0, 3, false, true, kShowcaseSpots[6].sPos, 2.75f, 0.18f, 10.2f);
    app.setGarageTabForCapture(2);
    capture(vk, app, outDir + "/vk_v18_gfx_driver_ui.png");
    logFrameStats(app, "v18_gfx_driver_ui");
    app.applyAction(vk, UIAction::CloseGarage);

    // 11) Photo Mode: SNAP PNG + Multi-Sample Halton PT Render
    app.setStateForCapture(1, 2, false, false, kShowcaseSpots[6].sPos, 2.55f, 0.14f, 6.2f);
    app.setPhotoModeForCapture(true, 46.0f, -3.5f, 4);
    std::string snapPath = outDir + "/vk_v18_snap_photo.png";
    std::string ptPath   = outDir + "/vk_v18_pt_photo.png";
    app.triggerPhotoSnapForCapture(false, snapPath);
    capture(vk, app, outDir + "/vk_v18_photo_hud.png");
    app.triggerPhotoSnapForCapture(true, ptPath);
    for (int i = 0; i < 4; ++i) capture(vk, app, outDir + "/vk_v18_pt_prog.png");
    bool snapOk = std::filesystem::exists(snapPath) && std::filesystem::file_size(snapPath) > 4096;
    bool ptOk   = std::filesystem::exists(ptPath) && std::filesystem::file_size(ptPath) > 4096;
    APEX_LOGI("Photo Mode test: SNAP=%d (%llu B) PT_4SPP=%d (%llu B)",
              snapOk ? 1 : 0, snapOk ? (unsigned long long)std::filesystem::file_size(snapPath) : 0ull,
              ptOk ? 1 : 0, ptOk ? (unsigned long long)std::filesystem::file_size(ptPath) : 0ull);
    if (!snapOk || !ptOk) { APEX_LOGE("Photo Mode PNG export FAILED!"); return 27; }
    app.setPhotoModeForCapture(false);

    // 12) Quick regression: MFG held queue check
    app.applyAction(vk, UIAction::CycleUpscaler);
    app.applyAction(vk, UIAction::ToggleFG);
    if (app.hudState().mfgCapable) {
        app.applyAction(vk, UIAction::ToggleFG);
        app.applyAction(vk, UIAction::ToggleFG);
    }
    app.setStateForCapture(1, 0, false, false, 12.0f, 0.0f, 0.15f, 6.6f);
    for (int i = 0; i < 8; ++i) app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, true});
    capture(vk, app, outDir + "/vk_v18_mfg_w1.png");
    app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, true});
    capture(vk, app, outDir + "/vk_v18_mfg_w2.png");
    app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, true});
    capture(vk, app, outDir + "/vk_v18_mfg_f1.png");
    int heldCount = 0;
    while (app.wantsGeneratedPresent() && heldCount < 4) {
        heldCount++;
        captureHeld(vk, app, outDir + "/vk_v18_mfg_q" + std::to_string(heldCount) + ".png");
    }
    int expectHeld = (app.hudState().fgMult >= 3 && app.hudState().mfgCapable) ? (app.hudState().fgMult - 1) : 1;
    APEX_LOGI("MFG heldQueue drained %d/%d frames cleanly!", heldCount, expectHeld);
    if (heldCount != expectHeld) return 11;

    APEX_LOGI("Vulkan Validation Errors: %u (validation active=%d)", vk.validationErrors, vk.hasValidation ? 1 : 0);
    app.shutdown(vk);
    vk.shutdown();
    return vk.validationErrors == 0 ? 0 : 5;
}
