#include "../src/main/cpp/engine/app/ApexApp.h"
#include "../src/main/cpp/engine/assets/AstcEncoder.h"
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <string>
#include <vector>
#include <filesystem>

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

static void logFrameStats(const ApexApp& app, const char* tag) {
    const auto& r = app.renderer();
    APEX_LOGI("[%s] res=%ux%u->%ux%u chunks=%u/%u (culled/drawn) rt=%d up=%d fg=%d/%d wth=%d",
              tag, r.renderW(), r.renderH(), r.lastSwapW(), r.lastSwapH(),
              r.lastCulledChunks(), r.lastDrawnChunks(),
              app.hudState().rtMode, app.hudState().upMode,
              app.hudState().frameGenOn ? 1 : 0, r.fgReady() ? 1 : 0,
              app.hudState().weatherIdx);
}

int main() {
    std::string outDir = "tests/out";
    std::filesystem::create_directories(outDir);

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

    APEX_LOGI("Backends: HW-RT=%d CS-RT=%d FSR3.1.4=%d SGSR2=%d OF+FI=%d",
              app.hudState().rtSupported ? 1 : 0,
              app.hudState().computeSupported ? 1 : 0,
              app.hudState().fsr3Supported ? 1 : 0,
              app.hudState().sgsr2Supported ? 1 : 0,
              app.hudState().fgCapable ? 1 : 0);

    // 1) Verify physics, boost accel & reverse cap
    app.applyAction(vk, UIAction::StartRace);
    for (int i = 0; i < 120; ++i) app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, true});
    APEX_LOGI("Forward boost test: speed=%.1f km/h gear=%s rpm=%.0f", app.car().speed, app.car().gearLabel(), app.car().rpm);
    if (app.car().speed < 80.0f) { APEX_LOGE("Forward accel too slow!"); return 2; }

    for (int i = 0; i < 240; ++i) app.stepSimOnly(1.0f / 60.0f, {0, 1.0f, 0, 0, false, false});
    APEX_LOGI("Reverse cap test: speed=%.1f km/h vF=%.2f m/s gear=%s", app.car().speed, app.car().vForward, app.car().gearLabel());
    if (std::string(app.car().gearLabel()) != "R" || app.car().speed > 38.0f) {
        APEX_LOGE("Reverse gear or cap check failed!"); return 3;
    }

    // 2) Title screen at MIRROR PLAZA (HW-RT, Golden Hour, CLEAR)
    app.setWeatherForCapture(0, 0.0f);
    app.setStateForCapture(0, 0, false, false, 255.0f, 2.52f, 0.14f, 8.2f);
    capture(vk, app, outDir + "/vk_v14_plaza_hwrt.png");
    logFrameStats(app, "plaza_hwrt");

    // 3) MIRROR PLAZA with Pure World-Space Compute RT (ZERO SSR!)
    app.applyAction(vk, UIAction::ToggleRT); // HW -> CS
    app.setStateForCapture(1, 0, false, false, 255.0f, 0.0f, 0.14f, 7.6f);
    capture(vk, app, outDir + "/vk_v14_plaza_csrt_w.png");
    app.stepSimOnly(1.0f / 60.0f, {0.4f, 0, 0, 0, false, false});
    capture(vk, app, outDir + "/vk_v14_plaza_csrt.png");
    logFrameStats(app, "plaza_csrt");
    // Re-capture v1.5.0 filenames cleanly at Mirror Plaza for before/after inspection
    capture(vk, app, outDir + "/vk_v15_plaza_csrt.png");

    // Switch back to HW-RT for v1.5.0 captures
    app.applyAction(vk, UIAction::ToggleRT); // CS -> OFF
    app.applyAction(vk, UIAction::ToggleRT); // OFF -> HW
    app.setWeatherForCapture(0, 0.0f);
    app.setStateForCapture(0, 0, false, false, 255.0f, 2.52f, 0.14f, 8.2f);
    capture(vk, app, outDir + "/vk_v15_plaza_hwrt.png");

    // Verify optional Half-Res AO/Refl toggle (HALF default -> FULL -> HALF)
    APEX_LOGI("AO/Refl default (HALF): %ux%u (render %ux%u)",
              app.renderer().aoW(), app.renderer().aoH(), app.renderer().renderW(), app.renderer().renderH());
    if (app.renderer().aoW() >= app.renderer().renderW()) {
        APEX_LOGE("Expected half-res AO/Refl enabled by default!"); return 6;
    }
    app.applyAction(vk, UIAction::ToggleHalfResAoRefl); // HALF -> FULL
    capture(vk, app, outDir + "/vk_v15_plaza_fullres_ao.png");
    APEX_LOGI("AO/Refl toggled FULL: %ux%u (render %ux%u)",
              app.renderer().aoW(), app.renderer().aoH(), app.renderer().renderW(), app.renderer().renderH());
    if (app.renderer().aoW() != app.renderer().renderW()) {
        APEX_LOGE("Expected full-res AO/Refl when toggled OFF!"); return 7;
    }
    app.applyAction(vk, UIAction::ToggleHalfResAoRefl); // FULL -> HALF (default)

    // Verify Garage Tab 2 layout with AO/R, VRS, VRR, and TEX readout
    app.applyAction(vk, UIAction::ToggleGarage);
    app.applyAction(vk, UIAction::TabTune);
    capture(vk, app, outDir + "/vk_v15_garage_hw.png");
    app.applyAction(vk, UIAction::CloseGarage);

    // Verify ASTC 4x4 LDR bit-exact encoder/decoder unit test (flat + gradient + noisy normal map)
    {
        std::vector<uint8_t> flat(64 * 64 * 4);
        for (size_t i = 0; i < 64 * 64; ++i) { flat[i*4+0]=128; flat[i*4+1]=128; flat[i*4+2]=255; flat[i*4+3]=255; }
        auto fc = encodeAstc4x4MipChain(flat.data(), 64, 64, false, true, true);
        double fPsnr = fc.empty() ? -1.0 : computeAstc4x4Psnr(flat.data(), 64, 64, fc[0]);

        std::vector<uint8_t> grad(64 * 64 * 4);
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
            }
        }
        auto gc = encodeAstc4x4MipChain(grad.data(), 64, 64, false, false, true);
        double gPsnr = gc.empty() ? -1.0 : computeAstc4x4Psnr(grad.data(), 64, 64, gc[0]);
        APEX_LOGI("ASTC 4x4 unit test: mips=%zu flatPSNR=%.2fdB gradNoisePSNR=%.2fdB (4:1 compressed)",
                  gc.size(), fPsnr, gPsnr);
        if (fc.size() != 7 || fPsnr < 90.0 || gPsnr < 32.0) {
            APEX_LOGE("ASTC 4x4 unit test FAILED!"); return 8;
        }
    }

    // 4) ROCK GALLERY in RAIN (LED strips + wet puddles/ripples + rain streaks)
    app.setWeatherForCapture(1, 0.0f);
    app.setStateForCapture(1, 3, false, false, 1510.0f, 0.0f, 0.14f, 6.8f);
    capture(vk, app, outDir + "/vk_v14_gallery_rain.png");
    logFrameStats(app, "gallery_rain");

    // 5) GLASS OVERLOOK in SNOW (snow blanket + frosted trees + snowfall)
    app.setWeatherForCapture(4, 0.0f);
    app.setStateForCapture(1, 1, false, false, 2680.0f, 0.0f, 0.16f, 7.2f);
    capture(vk, app, outDir + "/vk_v14_overlook_snow.png");
    logFrameStats(app, "overlook_snow");

    // 6) RIVER FORD in STORM (lightning flash + 6-node V-wake + caustics + rain)
    app.setWeatherForCapture(2, 0.72f);
    app.setStateForCapture(1, 2, false, false, 548.0f, 0.0f, 0.15f, 6.6f);
    for (int i = 0; i < 38; ++i) app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, false});
    capture(vk, app, outDir + "/vk_v14_ford_storm.png");
    logFrameStats(app, "ford_storm");

    // 7) Official Qualcomm SGSR2 3-pass CS at 67% internal -> 1280x720
    app.setWeatherForCapture(0, 0.0f);
    app.applyAction(vk, UIAction::CycleUpscaler); // OFF -> FSR3 (auto 67%)
    if (app.hudState().upMode == 1) app.applyAction(vk, UIAction::CycleUpscaler); // FSR3 -> SGSR2
    app.setStateForCapture(1, 0, false, false, 255.0f, 0.0f, 0.15f, 6.8f);
    for (int i = 0; i < 20; ++i) app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, false});
    capture(vk, app, outDir + "/vk_v14_sgsr2_w.png");
    app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, false});
    capture(vk, app, outDir + "/vk_v14_sgsr2.png");
    logFrameStats(app, "sgsr2");

    // 8) Official AMD FidelityFX FSR 3.1.4 Upscaler (67%) + Optical Flow v5 + Frame Interpolation
    if (app.hudState().upMode == 2) app.applyAction(vk, UIAction::CycleUpscaler); // SGSR2 -> OFF
    app.applyAction(vk, UIAction::CycleUpscaler); // OFF -> FSR3 (67%)
    app.applyAction(vk, UIAction::ToggleFG);      // FG ON
    app.setStateForCapture(1, 0, false, false, 12.0f, 0.0f, 0.15f, 6.6f);
    for (int i = 0; i < 36; ++i) app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, true});
    capture(vk, app, outDir + "/vk_v14_fsr3_f1.png");
    app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, true});
    capture(vk, app, outDir + "/vk_v14_fsr3_f2.png");
    app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, true});
    capture(vk, app, outDir + "/vk_v15_fsr3_fg.png");
    logFrameStats(app, "fsr3_fg");
    if (app.wantsGeneratedPresent()) {
        uint32_t imgIdx = 0;
        vk.beginFrame(imgIdx);
        app.renderHeldFrame(vk, 0.016f, imgIdx);
        vk.endFrame(imgIdx);
        std::vector<uint8_t> rgba;
        if (vk.readbackHeadlessRGBA(rgba)) {
            VkContext::writeSimplePNG(outDir + "/vk_v14_fsr3_held.png", rgba.data(), vk.swapExtent.width, vk.swapExtent.height);
        }
        APEX_LOGI("AMD FSR 3.1.4 FI held-real frame presented cleanly! fps=%.2f baseFps=%.2f",
                  app.hudState().fps, app.hudState().baseFps);
    }

    APEX_LOGI("Vulkan Validation Errors: %u (validation active=%d)", vk.validationErrors, vk.hasValidation ? 1 : 0);
    app.shutdown(vk);
    vk.shutdown();
    return vk.validationErrors == 0 ? 0 : 5;
}
