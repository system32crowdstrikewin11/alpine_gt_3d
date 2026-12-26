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

    // 3) Check real zero-server UDP P2P invite-code loopback test (127.0.0.1)
    NetSession peerClient;
    CarState peerCar{};
    {
        auto citySp = app.track().sampleAtS(kShowcaseSpots[6].sPos + 14.0f);
        peerCar.x = citySp.pos.x - citySp.right.x * 2.4f;
        peerCar.y = citySp.pos.y;
        peerCar.z = citySp.pos.z - citySp.right.z * 2.4f;
        peerCar.yaw = std::atan2(citySp.tan.x, citySp.tan.z);
        peerCar.boosting = true;
        peerCar.lap = 2;

        NetSession& host = app.netSession();
        if (!host.startP2pHost(47291)) {
            APEX_LOGE("P2P loopback host failed to bind!");
            return 12;
        }
        std::string hostIp; uint16_t hostPort = 0, hostTok = 0;
        if (!NetSession::decodeInviteCode(host.inviteCode(), hostIp, hostPort, hostTok)) {
            APEX_LOGE("Invite code decode failed for '%s'", host.inviteCode().c_str());
            return 13;
        }
        std::string loopCode = NetSession::encodeInviteCode("127.0.0.1", hostPort, hostTok);
        if (!peerClient.joinP2pCode(loopCode)) {
            APEX_LOGE("P2P loopback client failed to parse '%s'", loopCode.c_str());
            return 14;
        }
        for (int i = 0; i < 45; ++i) {
            peerClient.tick(0.033f, peerCar, 4, "VORTEX");
            host.tick(0.033f, app.car(), 0, "APEX");
        }
        if (host.peers().empty() || !host.peers()[0].active || !host.peers()[0].boosting) {
            APEX_LOGE("P2P loopback peer exchange failed (peers=%zu)!", host.peers().size());
            return 15;
        }
        APEX_LOGI("P2P loopback PASS: code=%s -> peer='%s' pos=(%.1f,%.1f,%.1f) boost=%d lap=%d ping=%.1fms (total=%d/8)",
                  loopCode.c_str(), host.peers()[0].name.c_str(),
                  host.peers()[0].rx, host.peers()[0].ry, host.peers()[0].rz,
                  host.peers()[0].boosting ? 1 : 0, host.peers()[0].lap,
                  host.peers()[0].pingMs, host.totalPlayers());
    }

    // 4) Verify HW -> PT (rtMode = 3) cycling
    if (app.hudState().ptSupported) {
        app.applyAction(vk, UIAction::ToggleRT); // HW (1) -> PT (3)
        if (app.hudState().rtMode != 3) {
            APEX_LOGE("Expected rtMode == 3 (PT) after toggling from HW, got %d", app.hudState().rtMode);
            return 10;
        }
    }

    // 5) APEX CITY in SUNSET + RAIN — 2-Bounce Temporal Hybrid PT + VXGI + Bloom + CINEMA grading
    app.setGradeForCapture(0, true); // CINEMA + VXGI ON
    app.setWeatherForCapture(1, 0.0f); // RAIN
    app.setStateForCapture(1, 2, false, false, kShowcaseSpots[6].sPos, 0.0f, 0.16f, 7.8f);
    for (int i = 0; i < 4; ++i) capture(vk, app, outDir + "/vk_v17_city_sunset_pt.png");
    logFrameStats(app, "v17_city_sunset_pt");

    // 6) Switch PT -> CS -> OFF -> HW
    if (app.hudState().ptSupported) {
        app.applyAction(vk, UIAction::ToggleRT); // PT -> CS
        app.applyAction(vk, UIAction::ToggleRT); // CS -> OFF
        app.applyAction(vk, UIAction::ToggleRT); // OFF -> HW
    }

    // 7) APEX CITY in BLUE HOUR + RAIN — Alive parallax windows, video billboards, skybridge, sidewalks, VXGI, dual-tier bloom!
    app.setGradeForCapture(0, true);
    app.setWeatherForCapture(1, 0.0f);
    app.setStateForCapture(0, 3, false, false, kShowcaseSpots[6].sPos, 2.75f, 0.15f, 9.2f);
    capture(vk, app, outDir + "/vk_v17_city_blue_vxgi.png");
    logFrameStats(app, "v17_city_blue_vxgi");

    // 8) Same City Blue Hour view with VIVID grading (proving live preset grading!)
    app.setGradeForCapture(1, true); // VIVID
    capture(vk, app, outDir + "/vk_v17_grade_vivid.png");
    logFrameStats(app, "v17_grade_vivid");

    // 9) Close-up GT Supercar Rear/Side & Front/Side detail captures
    app.setGradeForCapture(0, true);
    app.setWeatherForCapture(0, 0.0f);
    app.setStateForCapture(0, 0, false, false, 16.0f, 2.38f, 0.17f, 4.9f); // 3/4 rear
    capture(vk, app, outDir + "/vk_v17_car_detail.png");
    logFrameStats(app, "v17_car_detail_rear");

    app.setStateForCapture(0, 0, false, false, 16.0f, 0.72f, 0.17f, 4.9f); // 3/4 front
    capture(vk, app, outDir + "/vk_v17_car_front.png");
    logFrameStats(app, "v17_car_front");

    // 10) Alive Vegetation (Jungle / Golden Hour: 8-tier spruce, 7-blade grass + wildflowers, fireflies/pollen!)
    app.setWeatherForCapture(0, 0.0f);
    app.setStateForCapture(1, 0, false, false, kShowcaseSpots[3].sPos, 0.0f, 0.14f, 7.2f);
    capture(vk, app, outDir + "/vk_v17_vegetation_golden.png");
    logFrameStats(app, "v17_vegetation_golden");

    // 11) Live Zero-Server Multiplayer Showcase (Garage Tab 2 MULTI + live boosting remote peer car beside player!)
    app.setWeatherForCapture(1, 0.0f);
    app.setStateForCapture(0, 3, false, true, kShowcaseSpots[6].sPos, 2.75f, 0.18f, 10.6f);
    app.applyAction(vk, UIAction::TabMulti);
    capture(vk, app, outDir + "/vk_v17_mp_multi.png");
    logFrameStats(app, "v17_mp_multi");
    app.applyAction(vk, UIAction::CloseGarage);

    // 12) Quick regression check: Multi-Frame Gen 4X queue draining
    app.applyAction(vk, UIAction::CycleUpscaler); // OFF -> FSR3 (67%)
    app.applyAction(vk, UIAction::ToggleFG);      // OFF -> 2X
    if (app.hudState().mfgCapable) {
        app.applyAction(vk, UIAction::ToggleFG);  // 2X -> 3X
        app.applyAction(vk, UIAction::ToggleFG);  // 3X -> 4X
    }
    app.setStateForCapture(1, 0, false, false, 12.0f, 0.0f, 0.15f, 6.6f);
    for (int i = 0; i < 12; ++i) app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, true});
    capture(vk, app, outDir + "/vk_v17_mfg_w1.png");
    app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, true});
    capture(vk, app, outDir + "/vk_v17_mfg_w2.png");
    app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, true});
    capture(vk, app, outDir + "/vk_v17_mfg_4x_f1.png");
    int heldCount = 0;
    while (app.wantsGeneratedPresent() && heldCount < 4) {
        heldCount++;
        captureHeld(vk, app, outDir + "/vk_v17_mfg_4x_q" + std::to_string(heldCount) + ".png");
    }
    int expectHeld = (app.hudState().fgMult >= 3 && app.hudState().mfgCapable) ? (app.hudState().fgMult - 1) : 1;
    APEX_LOGI("MFG heldQueue drained %d/%d frames cleanly!", heldCount, expectHeld);
    if (heldCount != expectHeld) return 11;

    APEX_LOGI("Vulkan Validation Errors: %u (validation active=%d)", vk.validationErrors, vk.hasValidation ? 1 : 0);
    app.shutdown(vk);
    vk.shutdown();
    return vk.validationErrors == 0 ? 0 : 5;
}
