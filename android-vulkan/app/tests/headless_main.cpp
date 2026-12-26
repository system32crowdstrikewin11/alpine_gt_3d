#include "../src/main/cpp/engine/app/ApexApp.h"
#include "../src/main/cpp/engine/assets/AstcEncoder.h"
#include "../src/main/cpp/engine/assets/BcnEncoder.h"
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
    APEX_LOGI("[%s] res=%ux%u->%ux%u chunks=%u/%u (culled/drawn) rt=%d up=%d fg=%dx/%d wth=%d tex=%s",
              tag, r.renderW(), r.renderH(), r.lastSwapW(), r.lastSwapH(),
              r.lastCulledChunks(), r.lastDrawnChunks(),
              app.hudState().rtMode, app.hudState().upMode,
              app.hudState().fgMult, r.fgReady() ? 1 : 0,
              app.hudState().weatherIdx, app.hudState().texFormatLabel.c_str());
}

int main() {
    std::string outDir = "tests/out";
    std::filesystem::create_directories(outDir);
    std::filesystem::remove(outDir + "/apex_gfx_v1.cfg");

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

    APEX_LOGI("Backends: HW-RT=%d PT=%d CS-RT=%d FSR3.1.4=%d SGSR2=%d FG=%d MFG=%d R11=%d TEX=%s",
              app.hudState().rtSupported ? 1 : 0,
              app.hudState().ptSupported ? 1 : 0,
              app.hudState().computeSupported ? 1 : 0,
              app.hudState().fsr3Supported ? 1 : 0,
              app.hudState().sgsr2Supported ? 1 : 0,
              app.hudState().fgCapable ? 1 : 0,
              app.hudState().mfgCapable ? 1 : 0,
              vk.b10g11r11Supported ? 1 : 0,
              app.hudState().texFormatLabel.c_str());

    // Log actual track length & district flags for all 8 showcase spots
    {
        TrackData td = buildTrackData();
        APEX_LOGI("Track totalLen=%.1fm (%d showcase spots):", td.totalLen, kShowcaseCount);
        for (int i = 0; i < kShowcaseCount; ++i) {
            auto sp = td.sampleAtS(kShowcaseSpots[i].sPos);
            APEX_LOGI("  Spot[%d] %-9s s=%6.1f frac=%.3f pos=(%.1f,%.1f,%.1f) J=%d A=%d C=%d",
                      i, kShowcaseSpots[i].name, kShowcaseSpots[i].sPos, sp.frac,
                      sp.pos.x, sp.pos.y, sp.pos.z,
                      sp.isJungle ? 1 : 0, sp.isAirport ? 1 : 0, sp.isCity ? 1 : 0);
        }
    }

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

    // 2) ASTC 4x4 + BC1/BC5 unit tests
    {
        std::vector<uint8_t> flat(64 * 64 * 4);
        for (size_t i = 0; i < 64 * 64; ++i) { flat[i*4+0]=128; flat[i*4+1]=128; flat[i*4+2]=255; flat[i*4+3]=255; }
        auto fc = encodeAstc4x4MipChain(flat.data(), 64, 64, false, true, true);
        double fPsnr = fc.empty() ? -1.0 : computeAstc4x4Psnr(flat.data(), 64, 64, fc[0]);

        std::vector<uint8_t> grad(64 * 64 * 4);
        std::vector<uint8_t> nrm(64 * 64 * 4);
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
        auto gc = encodeAstc4x4MipChain(grad.data(), 64, 64, false, false, true);
        double gPsnr = gc.empty() ? -1.0 : computeAstc4x4Psnr(grad.data(), 64, 64, gc[0]);
        APEX_LOGI("ASTC 4x4 unit test: mips=%zu flatPSNR=%.2fdB gradNoisePSNR=%.2fdB (4:1)",
                  gc.size(), fPsnr, gPsnr);
        if (fc.size() != 7 || fPsnr < 90.0 || gPsnr < 32.0) {
            APEX_LOGE("ASTC 4x4 unit test FAILED!"); return 8;
        }

        auto bc1Flat = encodeBc1MipChain(flat.data(), 64, 64, false, true);
        auto bc1Grad = encodeBc1MipChain(grad.data(), 64, 64, false, true);
        auto bc3Grad = encodeBc3MipChain(grad.data(), 64, 64, false, true);
        auto bc5Nrm  = encodeBc5MipChain(nrm.data(), 64, 64, true, true);
        double bc1F = bc1Flat.empty() ? -1.0 : computeBc1Psnr(flat.data(), 64, 64, bc1Flat[0]);
        double bc1G = bc1Grad.empty() ? -1.0 : computeBc1Psnr(grad.data(), 64, 64, bc1Grad[0]);
        double bc5P = bc5Nrm.empty() ? -1.0 : computeBc5NormalPsnr(nrm.data(), 64, 64, bc5Nrm[0]);
        APEX_LOGI("BCn unit test: BC1 mips=%zu flatPSNR=%.2fdB gradPSNR=%.2fdB (8:1) | BC3 mips=%zu | BC5 nrmPSNR=%.2fdB (4:1)",
                  bc1Grad.size(), bc1F, bc1G, bc3Grad.size(), bc5P);
        // Note: (128,128,255) rounds to RGB565 (132,129,255) = 39.89 dB theoretical ceiling!
        if (bc1Flat.size() != 7 || bc1F < 39.0 || bc1G < 30.0 || bc3Grad.size() != 7 || bc5P < 40.0) {
            APEX_LOGE("BCn unit test FAILED!"); return 9;
        }
    }

    // 3) Check HW -> PT (rtMode = 3) cycling
    if (app.hudState().ptSupported) {
        app.applyAction(vk, UIAction::ToggleRT); // HW (1) -> PT (3)
        if (app.hudState().rtMode != 3) {
            APEX_LOGE("Expected rtMode == 3 (PT) after toggling from HW, got %d", app.hudState().rtMode);
            return 10;
        }
    }

    // 4) APEX CITY in SUNSET — 2-Bounce Temporal Hybrid Path Tracing (warm up 4 frames for EMA convergence!)
    app.setWeatherForCapture(1, 0.0f); // RAIN = glossy wet city asphalt reflecting lit skyscrapers!
    app.setStateForCapture(1, 2, false, false, kShowcaseSpots[6].sPos, 0.0f, 0.16f, 7.6f);
    for (int i = 0; i < 4; ++i) capture(vk, app, outDir + "/vk_v16_city_pt.png");
    logFrameStats(app, "city_pt_sunset_rain");

    // 5) OFF-ROAD JUNGLE in GOLDEN — 2-Bounce PT (palms, mossy ruin arches, muddy rally trail!)
    app.setWeatherForCapture(0, 0.0f);
    app.setStateForCapture(1, 0, false, false, kShowcaseSpots[3].sPos, 0.0f, 0.14f, 7.2f);
    for (int i = 0; i < 4; ++i) capture(vk, app, outDir + "/vk_v16_jungle_pt.png");
    logFrameStats(app, "jungle_pt_golden");

    // 6) Switch PT -> CS -> OFF -> HW for remaining crisp district captures
    if (app.hudState().ptSupported) {
        app.applyAction(vk, UIAction::ToggleRT); // PT -> CS
        app.applyAction(vk, UIAction::ToggleRT); // CS -> OFF
        app.applyAction(vk, UIAction::ToggleRT); // OFF -> HW
    }

    // 7) APEX CITY in BLUE HOUR — HW-RT (glowing office windows + wet neon mirror street!)
    app.setWeatherForCapture(1, 0.0f);
    app.setStateForCapture(0, 3, false, false, kShowcaseSpots[6].sPos, 2.75f, 0.14f, 8.6f);
    capture(vk, app, outDir + "/vk_v16_city_hwrt.png");
    logFrameStats(app, "city_hwrt_blue");

    // 8) ALPINE AIRPORT in ALPINE DAY — HW-RT (runway 09/27, glass terminal, ATC tower, hangar, 2 twin-jet airliners!)
    app.setWeatherForCapture(0, 0.0f);
    app.setStateForCapture(1, 1, false, false, kShowcaseSpots[4].sPos, 0.0f, 0.18f, 8.2f);
    capture(vk, app, outDir + "/vk_v16_airport_hwrt.png");
    logFrameStats(app, "airport_hwrt_day");

    app.setStateForCapture(0, 1, false, false, kShowcaseSpots[4].sPos, -0.85f, 0.30f, 11.2f);
    capture(vk, app, outDir + "/vk_v16_airport_apron.png");
    logFrameStats(app, "airport_apron_day");

    // 9) Realistic Alpine Terrain Overview (face across alpine lake & snow peaks above the glass parapet!)
    app.setWeatherForCapture(0, 0.0f);
    app.setStateForCapture(0, 0, false, false, kShowcaseSpots[7].sPos, -0.70f, 0.38f, 9.0f);
    capture(vk, app, outDir + "/vk_v16_terrain_overlook.png");
    logFrameStats(app, "terrain_overlook");

    // 10) Multi-Frame Gen 4X (AMD FSR 3.1.4 OF v5 + stock t=0.50 + fractional t=0.25/0.75!) + Garage Tab 2
    app.applyAction(vk, UIAction::CycleUpscaler); // OFF -> FSR3 (67%)
    app.applyAction(vk, UIAction::ToggleFG);      // OFF -> 2X
    if (app.hudState().mfgCapable) {
        app.applyAction(vk, UIAction::ToggleFG);  // 2X -> 3X
        app.applyAction(vk, UIAction::ToggleFG);  // 3X -> 4X
    }
    app.setStateForCapture(1, 0, false, false, 12.0f, 0.0f, 0.15f, 6.6f);
    for (int i = 0; i < 18; ++i) app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, true});
    capture(vk, app, outDir + "/vk_v16_mfg_w1.png");
    app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, true});
    capture(vk, app, outDir + "/vk_v16_mfg_w2.png");
    app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, true});
    capture(vk, app, outDir + "/vk_v16_mfg_4x_f1.png"); // t = 0.25
    logFrameStats(app, "mfg_4x");
    int heldCount = 0;
    while (app.wantsGeneratedPresent() && heldCount < 4) {
        heldCount++;
        std::string nm = outDir + "/vk_v16_mfg_4x_q" + std::to_string(heldCount) + ".png";
        captureHeld(vk, app, nm);
    }
    APEX_LOGI("MFG heldQueue drained %d frames cleanly (expected 3 for 4X, 1 for 2X)!", heldCount);
    int expectHeld = (app.hudState().fgMult >= 3 && app.hudState().mfgCapable) ? (app.hudState().fgMult - 1) : 1;
    if (heldCount != expectHeld) {
        APEX_LOGE("MFG heldQueue count mismatch: got %d expected %d", heldCount, expectHeld);
        return 11;
    }

    // Garage Tab 2 showing v1.6.0 controls (AO/R:H, VRS, VRR, DRS, TEX format, FG: FSR3 4X)
    app.applyAction(vk, UIAction::ToggleGarage);
    app.applyAction(vk, UIAction::TabTune);
    capture(vk, app, outDir + "/vk_v16_garage.png");
    app.applyAction(vk, UIAction::CloseGarage);

    APEX_LOGI("Vulkan Validation Errors: %u (validation active=%d)", vk.validationErrors, vk.hasValidation ? 1 : 0);
    app.shutdown(vk);
    vk.shutdown();
    return vk.validationErrors == 0 ? 0 : 5;
}
