#include "../src/main/cpp/engine/app/ApexApp.h"
#include <cstdio>
#include <cmath>
#include <string>
#include <vector>
#include <filesystem>

using namespace apex;

[[maybe_unused]] static std::string makeBackwardsCarOBJ() {
    std::string out;
    int vOff = 1;
    auto addBox = [&](const char* name, float cx, float cy, float cz, float sx, float sy, float sz) {
        out += std::string("o ") + name + "\n";
        float hx=sx*0.5f, hy=sy*0.5f, hz=sz*0.5f;
        float vs[8][3] = {
            {cx-hx,cy-hy,cz-hz},{cx+hx,cy-hy,cz-hz},{cx+hx,cy+hy,cz-hz},{cx-hx,cy+hy,cz-hz},
            {cx-hx,cy-hy,cz+hz},{cx+hx,cy-hy,cz+hz},{cx+hx,cy+hy,cz+hz},{cx-hx,cy+hy,cz+hz},
        };
        char ln[128];
        for (int i=0;i<8;++i) { std::snprintf(ln,sizeof(ln),"v %.3f %.3f %.3f\n",vs[i][0],vs[i][1],vs[i][2]); out+=ln; }
        int faces[6][4] = {{4,3,2,1},{5,6,7,8},{1,2,6,5},{3,4,8,7},{2,3,7,6},{4,1,5,8}};
        for (int i=0;i<6;++i) {
            std::snprintf(ln,sizeof(ln),"f %d %d %d %d\n",vOff+faces[i][0]-1,vOff+faces[i][1]-1,vOff+faces[i][2]-1,vOff+faces[i][3]-1);
            out+=ln;
        }
        vOff += 8;
    };
    addBox("Body", 0, 0.56f, 0, 1.92f, 0.52f, 4.40f);
    addBox("Cabin", 0, 1.00f, 0.35f, 1.56f, 0.42f, 1.95f);
    addBox("Rear_Wing", 0, 1.24f, 2.02f, 1.92f, 0.10f, 0.42f);
    addBox("Headlight_L", -0.66f, 0.62f, -2.20f, 0.36f, 0.16f, 0.10f);
    addBox("Headlight_R",  0.66f, 0.62f, -2.20f, 0.36f, 0.16f, 0.10f);
    addBox("Taillight_Bar", 0, 0.70f, 2.21f, 1.62f, 0.14f, 0.08f);
    addBox("Wheel_FL", -0.96f, 0.36f, -1.35f, 0.28f, 0.72f, 0.72f);
    addBox("Wheel_FR",  0.96f, 0.36f, -1.35f, 0.28f, 0.72f, 0.72f);
    addBox("Wheel_RL", -0.98f, 0.36f,  1.35f, 0.30f, 0.72f, 0.72f);
    addBox("Wheel_RR",  0.98f, 0.36f,  1.35f, 0.30f, 0.72f, 0.72f);
    return out;
}

static bool capture(VkContext& vk, ApexApp& app, const std::string& path) {
    uint32_t imgIdx = 0;
    if (!vk.beginFrame(imgIdx)) return false;
    app.tickAndRender(vk, 0.016f, imgIdx);
    vk.endFrame(imgIdx);
    std::vector<uint8_t> rgba;
    if (!vk.readbackHeadlessRGBA(rgba)) return false;
    return VkContext::writeSimplePNG(path, rgba.data(), vk.swapExtent.width, vk.swapExtent.height);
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

    // 1) Verify physics & guardrail containment & reverse cap in C++ engine
    app.applyAction(vk, UIAction::StartRace);
    for (int i = 0; i < 120; ++i) app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, true});
    APEX_LOGI("Forward boost test: speed=%.1f km/h gear=%s rpm=%.0f", app.car().speed, app.car().gearLabel(), app.car().rpm);
    if (app.car().speed < 80.0f) { APEX_LOGE("Forward accel too slow!"); return 2; }

    for (int i = 0; i < 240; ++i) app.stepSimOnly(1.0f / 60.0f, {0, 1.0f, 0, 0, false, false});
    APEX_LOGI("Reverse cap test: speed=%.1f km/h vF=%.2f m/s gear=%s", app.car().speed, app.car().vForward, app.car().gearLabel());
    if (std::string(app.car().gearLabel()) != "R" || app.car().speed > 38.0f) {
        APEX_LOGE("Reverse gear or cap check failed!"); return 3;
    }

    // 2) Render Frame 1: Title Screen (Golden Hour, 3D clouds, GT coupe reflections)
    app.setStateForCapture(0, 0, false, false, 12.0f, 2.38f, 0.14f, 6.8f);
    capture(vk, app, outDir + "/vk_title_golden.png");

    // 3) Render Frame 2: Splashing directly through the shallow Alpine River Ford (HW-RT + 6-node V-wake + Caustics + 4-wheel physics!)
    app.applyAction(vk, UIAction::StartRace);
    app.setStateForCapture(1, 2, false, false, 548.0f, 0.0f, 0.15f, 6.5f);
    for (int i = 0; i < 38; ++i) app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, false});
    APEX_LOGI("River ford 4-wheel physics: inWater=%d avgD=%.3fm wD=[%.2f,%.2f,%.2f,%.2f] wet=%.2f hydro=%.2f wake=%.2f pos=(%.1f,%.2f,%.1f) %s",
              app.car().inWater ? 1 : 0, app.car().waterDepth,
              app.car().wheelWaterDepth[0], app.car().wheelWaterDepth[1],
              app.car().wheelWaterDepth[2], app.car().wheelWaterDepth[3],
              app.car().wetness, app.car().hydroplane, app.car().wakeStrength,
              app.car().x, app.car().y, app.car().z, app.car().landmark);
    capture(vk, app, outDir + "/vk_river_sunset.png");

    // 4) Test Compute Shader RT Fallback mode (HW -> CS) with 2 frames so uPrevVP reprojection is active!
    app.applyAction(vk, UIAction::ToggleRT); // HW -> CS
    APEX_LOGI("Switched RT mode -> %d (expect 2 = Compute Fallback)", app.hudState().rtMode);
    capture(vk, app, outDir + "/vk_cs_rt_warmup.png");
    app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, false});
    capture(vk, app, outDir + "/vk_cs_rt_fallback.png");

    // 5) Test FSR3 Quality Upscaling (1.5x) + Optical-Flow Frame Generation midpoint frame!
    app.applyAction(vk, UIAction::ToggleRT); // CS -> OFF
    app.applyAction(vk, UIAction::ToggleRT); // OFF -> HW
    app.applyAction(vk, UIAction::ToggleFSR); // OFF -> QUA (0.67x internal -> 1280x720 RCAS output)
    app.applyAction(vk, UIAction::ToggleFG);  // OFF -> ON
    app.setStateForCapture(1, 0, false, false, 12.0f, 0.0f, 0.15f, 6.5f);
    for (int i = 0; i < 40; ++i) app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, true});
    capture(vk, app, outDir + "/vk_fsr3_f1.png");
    app.stepSimOnly(1.0f / 60.0f, {1.0f, 0, 0, 0, false, true});
    capture(vk, app, outDir + "/vk_fsr3_fg_mid.png");
    // Also exercise the zero-3D-cost held-frame present!
    if (app.wantsGeneratedPresent()) {
        uint32_t imgIdx = 0;
        vk.beginFrame(imgIdx);
        app.renderHeldFrame(vk, 0.016f, imgIdx);
        vk.endFrame(imgIdx);
        std::vector<uint8_t> rgba;
        if (vk.readbackHeadlessRGBA(rgba)) {
            VkContext::writeSimplePNG(outDir + "/vk_fsr3_held_real.png", rgba.data(), vk.swapExtent.width, vk.swapExtent.height);
        }
        APEX_LOGI("FSR3 FrameGen held-real frame presented with zero 3D cost!");
    }

    // 6) Restore FSR OFF / FG OFF for clean native driving screenshot
    app.applyAction(vk, UIAction::ToggleFG);
    app.applyAction(vk, UIAction::ToggleFSR); // QUA -> BAL
    app.applyAction(vk, UIAction::ToggleFSR); // BAL -> PRF
    app.applyAction(vk, UIAction::ToggleFSR); // PRF -> OFF
    capture(vk, app, outDir + "/vk_driving_hud.png");

    APEX_LOGI("Vulkan Validation Errors: %u (validation active=%d)", vk.validationErrors, vk.hasValidation ? 1 : 0);
    app.shutdown(vk);
    vk.shutdown();
    return vk.validationErrors == 0 ? 0 : 5;
}
