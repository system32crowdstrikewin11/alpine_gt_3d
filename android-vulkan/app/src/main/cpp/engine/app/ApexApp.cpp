#include "ApexApp.h"
#include <cstdio>
#include <sstream>
#include <cmath>
#include <algorithm>
#include <ctime>

namespace apex {

bool ApexApp::init(const PlatformIO& io, VkContext& vk, bool enableAudio) {
    io_ = io;
    loadTuning();
    loadGfxSettings();
    const std::string pipeCachePath = io_.filesDir.empty() ? std::string() : (io_.filesDir + "/apex_vk_pipe.cache");
    if (!pipeCachePath.empty()) vk.loadPipelineCache(pipeCachePath);
    tex_ = buildProceduralTextures(vk);
    track_ = buildTrackData();
    world_ = buildWorldMeshes(vk, track_);
    forest_ = buildForestAndProps(vk, track_);
    carMeshes_ = buildVehicleMeshes(vk);
    traffic_ = createTrafficFleet(track_);
    resetCarToStart(car_, track_);
    camYaw_ = car_.yaw;
    forest_.updateGrassRing(vk, track_, car_.x, car_.z, hudSnap_.quality, 0.0, true);
    hud_.init(vk);
    if (!renderer_.init(vk, io_, track_, world_, forest_, carMeshes_, tex_)) return false;
    if (!pipeCachePath.empty()) vk.savePipelineCache(pipeCachePath);
    hudSnap_.rtSupported = renderer_.rtReady();
    hudSnap_.ptSupported = renderer_.ptReady();
    hudSnap_.computeSupported = renderer_.computeReady();
    hudSnap_.fsr3Supported = renderer_.fsr3Ready();
    hudSnap_.sgsr2Supported = renderer_.sgsr2Ready();
    hudSnap_.fgCapable = renderer_.fgCapable();
    hudSnap_.mfgCapable = renderer_.mfgCapable();
    if (!hudSnap_.fgCapable) hudSnap_.fgMult = 1;
    else if (hudSnap_.fgMult >= 3 && !hudSnap_.mfgCapable) hudSnap_.fgMult = 2;
    hudSnap_.frameGenOn = (hudSnap_.fgMult >= 2);
    hudSnap_.vrsSupported = renderer_.vrsReady();
    if (!hudSnap_.vrsSupported) hudSnap_.vrsOn = false;
    hudSnap_.vxgiReady = renderer_.vxgiReady();
    if (!hudSnap_.vxgiReady) hudSnap_.vxgiOn = false;
    hudSnap_.vrrTimingSupported = vk.displayTimingSupported;
    hudSnap_.astcActive = vk.astcLdrSupported;
    hudSnap_.texFormatLabel = vk.texFormatLabel();
    hudSnap_.renderW = renderer_.renderW();
    hudSnap_.renderH = renderer_.renderH();
    hudSnap_.aoW = renderer_.aoW();
    hudSnap_.aoH = renderer_.aoH();
    hudSnap_.reflW = renderer_.reflW();
    hudSnap_.reflH = renderer_.reflH();
    hudSnap_.outW = renderer_.lastSwapW();
    hudSnap_.outH = renderer_.lastSwapH();
    hudSnap_.rtMode = renderer_.rtReady() ? 1 : (renderer_.computeReady() ? 2 : 0);
    hudSnap_.rtOn = hudSnap_.rtMode > 0;
    if (!hudSnap_.halfResAoRefl) {
        upscalerDirty_ = true;
    }
    syncVrrHint(&vk);
    if (enableAudio) audio_.init();
    updateCamera(1.0f);
    APEX_LOGI("ApexEngine v1.7.0 initialized (%.0fm track, Vulkan %s [%s], TEX=%s R11=%d, HW-RT=%d PT=%d CS-RT=%d VXGI=%d, FSR3=%d SGSR2=%d FG=%d MFG=%d, VRS=%d DT=%d)",
              track_.totalLen, vk.gpuName.c_str(), vk.isMali ? "Mali" : (vk.isAdreno ? "Adreno" : "Other"),
              hudSnap_.texFormatLabel.c_str(), vk.b10g11r11Supported ? 1 : 0,
              hudSnap_.rtSupported ? 1 : 0, hudSnap_.ptSupported ? 1 : 0, hudSnap_.computeSupported ? 1 : 0,
              hudSnap_.vxgiReady ? 1 : 0,
              hudSnap_.fsr3Supported ? 1 : 0, hudSnap_.sgsr2Supported ? 1 : 0,
              hudSnap_.fgCapable ? 1 : 0, hudSnap_.mfgCapable ? 1 : 0,
              hudSnap_.vrsSupported ? 1 : 0, hudSnap_.vrrTimingSupported ? 1 : 0);
    return true;
}

void ApexApp::shutdown(VkContext& vk) {
    net_.stop();
    if (multicastHeld_) { io_.setMulticastLock(false); multicastHeld_ = false; }
    audio_.shutdown();
    if (customCar_) { customCar_->destroy(vk); customCar_.reset(); }
    renderer_.destroy(vk);
    hud_.destroy(vk);
    carMeshes_.destroy(vk);
    forest_.destroy(vk);
    world_.destroy(vk);
    tex_.destroy(vk);
}

void ApexApp::onResize(VkContext& /*vk*/, uint32_t w, uint32_t h) {
    pendingW_ = w; pendingH_ = h; resizeDirty_ = true;
}

void ApexApp::showToast(const std::string& msg, float dur) {
    hudSnap_.toast = msg;
    toastTimer_ = dur;
    hudSnap_.toastAlpha = 1.0f;
}

void ApexApp::saveTuning() {
    char buf[256];
    std::snprintf(buf, sizeof(buf), "%.2f %.2f %.2f %.2f %.2f %.2f %.2f %.2f %.4f %.2f %.2f",
        tune_.topSpeed, tune_.accel, tune_.nitroThrust, tune_.nitroRegen,
        tune_.brakeForce, tune_.steerAgility, tune_.grip, tune_.driftSlip,
        tune_.aeroDrag, tune_.suspScale, tune_.enginePitch);
    io_.saveSetting("apex_tuning_v1", buf);
}

void ApexApp::loadTuning() {
    std::string s = io_.loadSetting("apex_tuning_v1");
    if (s.empty()) return;
    std::istringstream iss(s);
    TuningParams t = kPresetStock;
    if (iss >> t.topSpeed >> t.accel >> t.nitroThrust >> t.nitroRegen
            >> t.brakeForce >> t.steerAgility >> t.grip >> t.driftSlip
            >> t.aeroDrag >> t.suspScale >> t.enginePitch) {
        tune_ = t;
    }
}

void ApexApp::saveGfxSettings() {
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%d %d %d %d %d %d %d",
                  hudSnap_.halfResAoRefl ? 1 : 0, hudSnap_.vrsOn ? 1 : 0, hudSnap_.vrrOn ? 1 : 0,
                  hudSnap_.fgMult, hudSnap_.drsOn ? 1 : 0,
                  hudSnap_.gradeMode, hudSnap_.vxgiOn ? 1 : 0);
    io_.saveSetting("apex_gfx_v1", buf);
}

void ApexApp::loadGfxSettings() {
    std::string s = io_.loadSetting("apex_gfx_v1");
    if (s.empty()) return;
    std::istringstream iss(s);
    int hr = 1, vrs = 0, vrr = 0, fgM = 1, drs = 0, grd = 0, vx = 1;
    if (iss >> hr >> vrs >> vrr) {
        hudSnap_.halfResAoRefl = (hr != 0);
        hudSnap_.vrsOn = (vrs != 0);
        hudSnap_.vrrOn = (vrr != 0);
        if (iss >> fgM) {
            hudSnap_.fgMult = std::clamp(fgM, 1, 4);
            hudSnap_.frameGenOn = (hudSnap_.fgMult >= 2);
        }
        if (iss >> drs) hudSnap_.drsOn = (drs != 0);
        if (iss >> grd) hudSnap_.gradeMode = std::clamp(grd, 0, 3);
        if (iss >> vx)  hudSnap_.vxgiOn = (vx != 0);
    }
}

static uint64_t monotonicNowNs() {
#if defined(__ANDROID__) || defined(__linux__)
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#else
    return (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
#endif
}

void ApexApp::recordWallFrame(bool isRealFrame) {
    auto now = std::chrono::steady_clock::now();
    if (!hasWallTick_) {
        lastWallTick_ = now;
        hasWallTick_ = true;
        return;
    }
    double wdt = std::chrono::duration<double>(now - lastWallTick_).count();
    lastWallTick_ = now;
    // Reject only suspend/resume pauses (> 1.5s) or zero/negative deltas; NEVER clamp at 20 FPS!
    if (wdt <= 0.0 || wdt > 1.5) return;
    wallAccSec_ += wdt;
    presentCount_++;
    if (isRealFrame) {
        realCount_++;
        lastRealDt_ = clampf((float)wdt, 0.004f, 0.100f);
        lastRealFrameNs_ = (uint64_t)std::clamp(wdt * 1e9, 4.0e6, 1.0e8);
    }
    if (wallAccSec_ >= 0.50 && presentCount_ >= 1) {
        hudSnap_.fps = (float)((double)presentCount_ / wallAccSec_);
        hudSnap_.baseFps = (float)((double)realCount_ / wallAccSec_);
        wallAccSec_ = 0.0;
        presentCount_ = 0;
        realCount_ = 0;
    }
}

void ApexApp::syncVrrHint(VkContext* vkOpt) {
    bool wantHighHz = hudSnap_.vrrOn || (hudSnap_.frameGenOn && hudSnap_.fgCapable);
    if (vkOpt) {
        vkOpt->vrrEnabled = hudSnap_.vrrOn;
        if (vkOpt->displayTimingSupported && vkOpt->swapchain && vkOpt->fnGetRefreshCycle && vkOpt->refreshCycleNs == 0) {
            VkRefreshCycleDurationGOOGLE rc{};
            if (vkOpt->fnGetRefreshCycle(vkOpt->device, vkOpt->swapchain, &rc) == VK_SUCCESS && rc.refreshDuration > 0) {
                vkOpt->refreshCycleNs = rc.refreshDuration;
            }
        }
    }
    io_.setVrrTarget(wantHighHz, wantHighHz ? 120.0f : 60.0f);
}

void ApexApp::saveModelFix() {
    if (!rawModel_) return;
    char buf[256];
    std::snprintf(buf, sizeof(buf), "%d %d %d %.2f %.2f %.2f %.3f %.3f %.3f %.3f %d %d %d %d",
        fit_.yaw90Steps, fit_.pitch90Steps, fit_.roll90Steps,
        fit_.yawTrim, fit_.pitchTrim, fit_.rollTrim,
        fit_.offsetX, fit_.offsetY, fit_.offsetZ, fit_.scaleMul,
        fit_.invertWheelSpin?1:0, fit_.swapSteeringAxle?1:0, fit_.useSwatchPaint?1:0, fit_.wheelMode);
    io_.saveSetting("apex_model_fix_" + rawModel_->name, buf);
}

bool ApexApp::loadModelFix(const std::string& name) {
    std::string s = io_.loadSetting("apex_model_fix_" + name);
    if (s.empty()) return false;
    std::istringstream iss(s);
    int inv=0, sw=0, swp=0;
    if (iss >> fit_.yaw90Steps >> fit_.pitch90Steps >> fit_.roll90Steps
            >> fit_.yawTrim >> fit_.pitchTrim >> fit_.rollTrim
            >> fit_.offsetX >> fit_.offsetY >> fit_.offsetZ >> fit_.scaleMul
            >> inv >> sw >> swp >> fit_.wheelMode) {
        fit_.invertWheelSpin = inv != 0;
        fit_.swapSteeringAxle = sw != 0;
        fit_.useSwatchPaint = swp != 0;
        return true;
    }
    return false;
}

void ApexApp::rebuildCustomCar(VkContext& vk) {
    if (!rawModel_) return;
    vkDeviceWaitIdle(vk.device);
    if (customCar_) { customCar_->destroy(vk); customCar_.reset(); }
    customCar_ = adaptImportedCar(vk, *rawModel_, fit_);
    hudSnap_.modelName = customCar_->name;
    hudSnap_.modelTris = customCar_->triCount;
    hudSnap_.modelWheels = customCar_->usesStockWheels ? 4 : (int)customCar_->riggedWheels.size();
    hudSnap_.modelDims = customCar_->dims;
    pendingRebuild_ = false;
}

bool ApexApp::loadCustomModelBytes(VkContext& vk, const std::string& name, const uint8_t* data, size_t size, std::string& err) {
    RawModel rm;
    if (!parseModelBytes(name, data, size, rm, err)) return false;
    rawModel_ = std::move(rm);
    fit_ = FitOptions{};
    bool restored = loadModelFix(name);
    rebuildCustomCar(vk);
    showToast(restored ? "LOADED (SAVED FIX RESTORED)" : "CUSTOM 3D CAR LOADED");
    return true;
}

void ApexApp::onModelPicked(const std::string& fileName, std::vector<uint8_t> bytes) {
    std::lock_guard<std::mutex> lk(modelMtx_);
    pendingModelName_ = fileName;
    pendingModelBytes_ = std::move(bytes);
    hasPendingModel_ = true;
}

void ApexApp::onP2pConnected(const std::string& ip, bool isGroupOwner) {
    std::lock_guard<std::mutex> lk(netMtx_);
    pendingP2pIp_ = ip;
    pendingP2pHost_ = isGroupOwner;
    hasPendingP2p_ = true;
}

void ApexApp::onP2pStatus(const std::string& msg) {
    std::lock_guard<std::mutex> lk(netMtx_);
    pendingP2pStatus_ = msg;
    hasPendingP2pStatus_ = true;
}

void ApexApp::syncNetToHud() {
    hudSnap_.netMode = (int)net_.mode();
    hudSnap_.netPlayers = net_.totalPlayers();
    hudSnap_.netStatus = net_.statusText();
    hudSnap_.netInviteCode = net_.inviteCode();
    hudSnap_.netRooms.clear();
    for (const auto& r : net_.discoveredRooms()) {
        hudSnap_.netRooms.push_back({r.name, r.ip, r.players});
    }
    hudSnap_.netPeers.clear();
    for (const auto& p : net_.peers()) {
        if (!p.active) continue;
        hudSnap_.netPeers.push_back({p.name, p.rx, p.rz, p.boosting, p.lap});
    }
}

void ApexApp::applyAction(VkContext& vk, UIAction act, int param) {
    dispatchUIAction(&vk, act, param);
}

void ApexApp::dispatchUIAction(VkContext* vkOpt, UIAction act, int param) {
    switch (act) {
        case UIAction::StartRace:
            hudSnap_.timeTrial = true; hudSnap_.gameState = 1; hudSnap_.camMode = 0; hudSnap_.paused = false;
            resetCarToStart(car_, track_); camYaw_ = car_.yaw;
            forest_.invalidateGrass();
            showToast("GO! 3 LAPS");
            break;
        case UIAction::StartCruise:
            hudSnap_.timeTrial = false; hudSnap_.gameState = 1; hudSnap_.camMode = 0; hudSnap_.paused = false;
            resetCarToStart(car_, track_); camYaw_ = car_.yaw;
            forest_.invalidateGrass();
            showToast("SCENIC CRUISE");
            break;
        case UIAction::RetryRace:
            hudSnap_.gameState = 1; hudSnap_.paused = false; resetCarToStart(car_, track_); camYaw_ = car_.yaw;
            break;
        case UIAction::FreeCruise:
            hudSnap_.timeTrial = false; hudSnap_.gameState = 1; hudSnap_.paused = false; resetCarToStart(car_, track_); camYaw_ = car_.yaw;
            break;
        case UIAction::Menu:
            hudSnap_.gameState = 0; hudSnap_.garageOpen = false;
            break;
        case UIAction::TogglePause:
            hudSnap_.paused = !hudSnap_.paused; audio_.setPaused(hudSnap_.paused);
            showToast(hudSnap_.paused ? "PHOTO MODE" : "RESUMED");
            break;
        case UIAction::ToggleAO:
            hudSnap_.aoOn = !hudSnap_.aoOn; showToast(hudSnap_.aoOn ? "SSAO ON" : "SSAO OFF");
            break;
        case UIAction::CycleGrade: {
            hudSnap_.gradeMode = (hudSnap_.gradeMode + 1) % 4;
            saveGfxSettings();
            const char* gn[] = {"GRADE: CINEMA", "GRADE: VIVID", "GRADE: NOIR", "GRADE: CLEAN"};
            showToast(gn[hudSnap_.gradeMode]);
            break;
        }
        case UIAction::ToggleVxgi:
            if (!hudSnap_.vxgiReady) { showToast("VXGI UNAVAILABLE ON THIS GPU"); break; }
            hudSnap_.vxgiOn = !hudSnap_.vxgiOn;
            saveGfxSettings();
            showToast(hudSnap_.vxgiOn ? "VXGI 3D LIGHTING: ON" : "VXGI: OFF");
            break;
        case UIAction::CycleCam:
            hudSnap_.camMode = (hudSnap_.camMode + 1) % 3;
            showToast(hudSnap_.camMode == 0 ? "CHASE CAM" : (hudSnap_.camMode == 1 ? "HOOD CAM" : "ORBIT CAM"));
            break;
        case UIAction::CycleTod:
            hudSnap_.todIdx = (param >= 0 && param < 4 && hudSnap_.gameState == 0) ? param : ((hudSnap_.todIdx + 1) % 4);
            renderer_.markCubeDirty();
            showToast(kTodPresets[hudSnap_.todIdx].name);
            break;
        case UIAction::ToggleClouds:
            hudSnap_.cloudsOn = !hudSnap_.cloudsOn; showToast(hudSnap_.cloudsOn ? "3D CLOUDS ON" : "3D CLOUDS OFF");
            break;
        case UIAction::ToggleRT:
            if (hudSnap_.ptSupported) {
                // HW (1) -> PT (3) -> CS (2) -> OFF (0) -> HW (1)
                if (hudSnap_.rtMode == 1) hudSnap_.rtMode = 3;
                else if (hudSnap_.rtMode == 3) hudSnap_.rtMode = 2;
                else if (hudSnap_.rtMode == 2) hudSnap_.rtMode = 0;
                else hudSnap_.rtMode = 1;
            } else if (hudSnap_.rtSupported) {
                hudSnap_.rtMode = (hudSnap_.rtMode + 1) % 3; // HW -> CS -> OFF -> HW
            } else if (hudSnap_.computeSupported) {
                hudSnap_.rtMode = (hudSnap_.rtMode == 2) ? 0 : 2; // CS -> OFF -> CS
            } else {
                hudSnap_.rtMode = 0;
            }
            hudSnap_.rtOn = hudSnap_.rtMode > 0;
            showToast(hudSnap_.rtMode == 3 ? "RT: 2-BOUNCE PATH TRACING"
                    : (hudSnap_.rtMode == 1 ? "RT: HARDWARE RAY QUERY"
                    : (hudSnap_.rtMode == 2 ? "RT: WORLD-SPACE COMPUTE" : "RT: OFF")));
            break;
        case UIAction::CycleUpscaler: {
            if (!hudSnap_.fsr3Supported && !hudSnap_.sgsr2Supported) {
                showToast("UPSCALERS UNAVAILABLE ON THIS GPU");
                break;
            }
            int next = hudSnap_.upMode;
            for (int tries = 0; tries < 3; ++tries) {
                next = (next + 1) % 3;
                if (next == 0) break;
                if (next == 1 && hudSnap_.fsr3Supported) break;
                if (next == 2 && hudSnap_.sgsr2Supported) break;
            }
            int prev = hudSnap_.upMode;
            hudSnap_.upMode = next;
            if (prev == 0 && next != 0 && hudSnap_.resScale >= 0.99f) {
                hudSnap_.resScale = 0.67f;
            } else if (next == 0) {
                hudSnap_.resScale = 1.0f;
            }
            upscalerDirty_ = true;
            heldQueue_.clear();
            const char* msgs[] = {"UPSCALER: OFF (NATIVE)", "AMD FSR 3.1.4 (OFFICIAL)", "QUALCOMM SGSR2 3-PASS CS"};
            showToast(msgs[hudSnap_.upMode]);
            break;
        }
        case UIAction::CycleResScale: {
            static const float kScales[] = {1.0f, 0.85f, 0.75f, 0.67f, 0.50f};
            int curIdx = 0;
            float bestD = 9.0f;
            for (int i = 0; i < 5; ++i) {
                float d = std::fabs(hudSnap_.resScale - kScales[i]);
                if (d < bestD) { bestD = d; curIdx = i; }
            }
            hudSnap_.resScale = kScales[(curIdx + 1) % 5];
            upscalerDirty_ = true;
            char msg[64];
            std::snprintf(msg, sizeof(msg), "RENDER SCALE: %d%%", (int)std::round(hudSnap_.resScale * 100.0f));
            showToast(msg);
            break;
        }
        case UIAction::ToggleFG:
            if (!hudSnap_.fgCapable) { showToast("FSR 3.1.4 FG UNAVAILABLE ON GPU"); break; }
            if (hudSnap_.mfgCapable) {
                hudSnap_.fgMult = (hudSnap_.fgMult >= 4) ? 1 : (hudSnap_.fgMult + 1);
            } else {
                hudSnap_.fgMult = (hudSnap_.fgMult >= 2) ? 1 : 2;
            }
            hudSnap_.frameGenOn = (hudSnap_.fgMult >= 2);
            heldQueue_.clear();
            syncVrrHint(vkOpt);
            saveGfxSettings();
            if (hudSnap_.fgMult == 1) showToast("FRAME GEN OFF");
            else {
                char msg[64];
                std::snprintf(msg, sizeof(msg), hudSnap_.fgMult == 2 ? "FSR 3.1.4 FG 2X (OF V5)" : "FSR 3.1.4 MFG %dX (OF V5 + FRAC-T)", hudSnap_.fgMult);
                showToast(msg);
            }
            break;
        case UIAction::ToggleDrs:
            hudSnap_.drsOn = !hudSnap_.drsOn;
            drsTimer_ = 0.0f;
            saveGfxSettings();
            showToast(hudSnap_.drsOn ? "ADAPTIVE DRS: ON (50-100%)" : "ADAPTIVE DRS: OFF");
            break;
        case UIAction::ToggleHalfResAoRefl:
            hudSnap_.halfResAoRefl = !hudSnap_.halfResAoRefl;
            upscalerDirty_ = true;
            saveGfxSettings();
            showToast(hudSnap_.halfResAoRefl ? "AO & REFL: HALF-RES (FAST)" : "AO & REFL: FULL-RES (CRISP)");
            break;
        case UIAction::ToggleVrs:
            if (!hudSnap_.vrsSupported) {
                showToast("VRS UNAVAILABLE ON THIS GPU");
                break;
            }
            hudSnap_.vrsOn = !hudSnap_.vrsOn;
            saveGfxSettings();
            showToast(hudSnap_.vrsOn ? "VRS: FOVEATED SHADING ON" : "VRS: OFF");
            break;
        case UIAction::ToggleVrr:
            hudSnap_.vrrOn = !hudSnap_.vrrOn;
            syncVrrHint(vkOpt);
            saveGfxSettings();
            showToast(hudSnap_.vrrOn
                ? (hudSnap_.vrrTimingSupported ? "VRR: 120HZ + PACING ON" : "VRR: HIGH REFRESH HINT ON")
                : "VRR: OFF");
            break;
        case UIAction::CycleWeather: {
            hudSnap_.weatherIdx = (hudSnap_.weatherIdx + 1) % 5;
            lightningFlash_ = 0.0f;
            lightningTimer_ = 2.8f;
            renderer_.markCubeDirty();
            char msg[64];
            std::snprintf(msg, sizeof(msg), "WEATHER: %s", kWeatherPresets[hudSnap_.weatherIdx].name);
            showToast(msg);
            break;
        }
        case UIAction::CycleLocation: {
            hudSnap_.locIdx = (hudSnap_.locIdx + 1) % kShowcaseCount;
            const auto& spot = kShowcaseSpots[hudSnap_.locIdx];
            auto sp = track_.sampleAtS(spot.sPos);
            car_.x = sp.pos.x + sp.right.x * 1.9f;
            car_.y = sp.pos.y;
            car_.z = sp.pos.z + sp.right.z * 1.9f;
            car_.yaw = std::atan2(sp.tan.x, sp.tan.z);
            car_.pitch = std::asin(clampf(sp.tan.y, -0.4f, 0.4f));
            car_.vx = 0; car_.vz = 0; car_.speed = 0; car_.vForward = 0;
            car_.s = sp.s;
            car_.landmark = track_.getLandmarkName(sp.frac);
            camYaw_ = car_.yaw;
            forest_.invalidateGrass();
            renderer_.markCubeDirty();
            updateCamera(1.0f);
            char msg[64];
            std::snprintf(msg, sizeof(msg), "LOCATION: %s", spot.name);
            showToast(msg);
            break;
        }
        case UIAction::ToggleSSR:
            hudSnap_.ssrOn = !hudSnap_.ssrOn; showToast(hudSnap_.ssrOn ? "SSR ON" : "SSR OFF");
            break;
        case UIAction::ToggleSfx: {
            bool m = audio_.toggleSfxMute(); hudSnap_.sfxMuted = m; showToast(m ? "SFX MUTED" : "SFX ON"); break;
        }
        case UIAction::ToggleBgm: {
            bool m = audio_.toggleBgmMute(); hudSnap_.bgmMuted = m; showToast(m ? "MUSIC OFF" : "BGM ON"); break;
        }
        case UIAction::SelectPaint:
            hudSnap_.paintIdx = std::clamp(param, 0, 5);
            showToast(kCarPaints[hudSnap_.paintIdx].name);
            break;
        case UIAction::SelectQual:
            hudSnap_.quality = std::clamp(param, 0, 2); qualityDirty_ = true; forest_.invalidateGrass();
            break;
        case UIAction::ToggleGarage: hudSnap_.garageOpen = !hudSnap_.garageOpen; break;
        case UIAction::CloseGarage:  hudSnap_.garageOpen = false; break;
        case UIAction::TabModel:     hudSnap_.garageTab = 0; break;
        case UIAction::TabTune:      hudSnap_.garageTab = 1; break;
        case UIAction::TabMulti:     hudSnap_.garageTab = 2; break;
        case UIAction::OpenMulti:    hudSnap_.garageOpen = true; hudSnap_.garageTab = 2; break;
        case UIAction::HostLan:
            io_.setMulticastLock(true); multicastHeld_ = true;
            if (net_.startLanHost("APEX PASS ROOM")) showToast("LAN HOSTING (PORT 47211)");
            else showToast("LAN HOST FAILED");
            syncNetToHud();
            break;
        case UIAction::ScanLan:
            io_.setMulticastLock(true); multicastHeld_ = true;
            if (net_.startLanScan()) showToast("SCANNING LAN...");
            else showToast("LAN SCAN FAILED");
            syncNetToHud();
            break;
        case UIAction::JoinLanRoom:
            if (param >= 0 && param < (int)net_.discoveredRooms().size()) {
                if (net_.joinLanRoom(net_.discoveredRooms()[param])) showToast("JOINING LAN ROOM...");
                else showToast("LAN JOIN FAILED");
            }
            syncNetToHud();
            break;
        case UIAction::HostP2p:
            if (net_.startP2pHost()) {
                io_.copyText(net_.inviteCode());
                showToast("P2P CODE COPIED: " + net_.inviteCode(), 3.2f);
            } else {
                showToast("P2P HOST FAILED");
            }
            syncNetToHud();
            break;
        case UIAction::JoinP2pClip: {
            std::string clip = io_.readClipboard();
            if (clip.empty()) showToast("CLIPBOARD EMPTY - COPY APEX CODE");
            else if (net_.joinP2pCode(clip)) showToast("PUNCHING UDP P2P...");
            else showToast("INVALID P2P INVITE CODE");
            syncNetToHud();
            break;
        }
        case UIAction::StartWifiDirect:
            io_.startWifiDirect();
            showToast("OPENING WI-FI DIRECT...");
            break;
        case UIAction::NetDisconnect:
            net_.stop();
            if (multicastHeld_) { io_.setMulticastLock(false); multicastHeld_ = false; }
            syncNetToHud();
            showToast("MULTIPLAYER DISCONNECTED");
            break;
        case UIAction::Respawn:      respawnCarOnTrack(car_, track_); camYaw_ = car_.yaw; showToast("RESET TO HIGHWAY"); break;
        case UIAction::PickModel:    io_.requestOpenModelPicker(); break;
        case UIAction::ToggleCorrMode:
            hudSnap_.corrMode = !hudSnap_.corrMode;
            if (hudSnap_.corrMode && hudSnap_.gameState == 1) {
                hudSnap_.camMode = 2; orbitYaw_ = kPi + 0.62f; orbitPitch_ = 0.24f; orbitDist_ = 8.4f;
            }
            showToast(hudSnap_.corrMode ? "CORRECTION ON - ALIGN TO +Z ARROW" : "CORRECTION OFF");
            break;
        case UIAction::Flip180:
            fit_.yaw90Steps = (fit_.yaw90Steps + 2) % 4; pendingRebuild_ = true; saveModelFix();
            showToast("FLIPPED 180 DEG"); break;
        case UIAction::YawM90:
            fit_.yaw90Steps = (fit_.yaw90Steps + 3) % 4; pendingRebuild_ = true; saveModelFix(); break;
        case UIAction::YawP90:
            fit_.yaw90Steps = (fit_.yaw90Steps + 1) % 4; pendingRebuild_ = true; saveModelFix(); break;
        case UIAction::PitchP90:
            fit_.pitch90Steps = (fit_.pitch90Steps + 1) % 4; pendingRebuild_ = true; saveModelFix(); break;
        case UIAction::RollP90:
            fit_.roll90Steps = (fit_.roll90Steps + 1) % 4; pendingRebuild_ = true; saveModelFix(); break;
        case UIAction::AutoGround:
            fit_.offsetY = 0.0f; pendingRebuild_ = true; saveModelFix(); showToast("AUTO-GROUNDED MINY=0"); break;
        case UIAction::ResetAlign:
            fit_ = FitOptions{}; pendingRebuild_ = true; saveModelFix(); showToast("ALIGNMENT RESET"); break;
        case UIAction::RestoreStock:
            if (vkOpt && customCar_) { vkDeviceWaitIdle(vkOpt->device); customCar_->destroy(*vkOpt); customCar_.reset(); }
            rawModel_.reset(); fit_ = FitOptions{};
            hudSnap_.modelName = "STOCK APEX GT"; hudSnap_.modelTris = 0; hudSnap_.modelWheels = 4; hudSnap_.modelDims = {2.0f,1.2f,4.6f};
            showToast("RESTORED STOCK GT"); break;
        case UIAction::ToggleInvSpin: fit_.invertWheelSpin = !fit_.invertWheelSpin; saveModelFix(); break;
        case UIAction::ToggleSwapSteer: fit_.swapSteeringAxle = !fit_.swapSteeringAxle; saveModelFix(); break;
        case UIAction::CycleWheelMode: fit_.wheelMode = (fit_.wheelMode + 1) % 3; pendingRebuild_ = true; saveModelFix(); break;
        case UIAction::ToggleSwatchPaint: fit_.useSwatchPaint = !fit_.useSwatchPaint; saveModelFix(); break;
        case UIAction::PresetStock:   tune_ = kPresetStock;   saveTuning(); showToast("PRESET: STOCK GT"); break;
        case UIAction::PresetDrift:   tune_ = kPresetDrift;   saveTuning(); showToast("PRESET: DRIFT SPEC"); break;
        case UIAction::PresetHyper:   tune_ = kPresetHyper;   saveTuning(); showToast("PRESET: HYPERCAR"); break;
        case UIAction::PresetRally:   tune_ = kPresetRally;   saveTuning(); showToast("PRESET: RALLY"); break;
        case UIAction::PresetCruiser: tune_ = kPresetCruiser; saveTuning(); showToast("PRESET: CRUISER"); break;
        default: break;
    }
    if (vkOpt && pendingRebuild_) rebuildCustomCar(*vkOpt);
}

void ApexApp::onPointerDown(int32_t pid, float x, float y) {
    // 1) Multi-touch driving buttons first (exact pointerId tracking so sliding thumbs never drop throttle/steer!)
    for (const auto& tr : hud_.touchRects()) {
        if (x >= tr.x && x <= tr.x + tr.w && y >= tr.y && y <= tr.y + tr.h) {
            activeTouchBtns_[pid] = tr.param;
            return;
        }
    }
    // 2) Live sliders inside Garage
    for (auto& sl : const_cast<std::vector<UISliderState>&>(hud_.sliders())) {
        if (x >= sl.x && x <= sl.x + sl.w && y >= sl.y && y <= sl.y + sl.h) {
            float t = clampf((x - (sl.x + 8.0f)) / std::max(sl.w - 16.0f, 1.0f), 0.0f, 1.0f);
            *sl.target = lerpf(sl.minV, sl.maxV, t);
            if (sl.triggersRebuild) pendingRebuild_ = true;
            saveTuning(); saveModelFix();
            activeSliders_[pid] = &sl;
            return;
        }
    }
    // 3) UI Buttons
    for (const auto& hr : hud_.hitRects()) {
        if (x >= hr.x && x <= hr.x + hr.w && y >= hr.y && y <= hr.y + hr.h) {
            dispatchUIAction(nullptr, hr.action, hr.param);
            return;
        }
    }
    // 4) Otherwise start orbit drag
    orbitPointerId_ = pid;
    orbitLastX_ = x; orbitLastY_ = y;
}

void ApexApp::onPointerMove(int32_t pid, float x, float y) {
    auto sit = activeSliders_.find(pid);
    if (sit != activeSliders_.end() && sit->second) {
        auto* sl = sit->second;
        float t = clampf((x - (sl->x + 8.0f)) / std::max(sl->w - 16.0f, 1.0f), 0.0f, 1.0f);
        *sl->target = lerpf(sl->minV, sl->maxV, t);
        if (sl->triggersRebuild) pendingRebuild_ = true;
        return;
    }
    auto bit = activeTouchBtns_.find(pid);
    if (bit != activeTouchBtns_.end()) {
        // Keep active pointer locked unless moved wildly far, supporting seamless left<->right thumb roll
        for (const auto& tr : hud_.touchRects()) {
            if (x >= tr.x && x <= tr.x + tr.w && y >= tr.y && y <= tr.y + tr.h) {
                bit->second = tr.param;
                break;
            }
        }
        return;
    }
    if (pid == orbitPointerId_) {
        orbitYaw_ -= (x - orbitLastX_) * 0.0065f;
        orbitPitch_ = clampf(orbitPitch_ + (y - orbitLastY_) * 0.005f, 0.05f, 0.92f);
        orbitLastX_ = x; orbitLastY_ = y;
    }
}

void ApexApp::onPointerUp(int32_t pid, float /*x*/, float /*y*/) {
    activeTouchBtns_.erase(pid);
    activeSliders_.erase(pid);
    if (pid == orbitPointerId_) orbitPointerId_ = -1;
}

void ApexApp::onKey(int keyCode, bool down) {
    switch (keyCode) {
        case 'W': case 'w': keyW_ = down; break;
        case 'A': case 'a': keyA_ = down; break;
        case 'S': case 's': keyS_ = down; break;
        case 'D': case 'd': keyD_ = down; break;
        case ' ': keySpace_ = down; break;
        case 16:  keyShift_ = down; break;
        default: break;
    }
}

void ApexApp::updateCamera(float dt) {
    float targetFov = 54.0f * kDeg2Rad;
    Vec3 cf{std::sin(car_.yaw), 0.0f, std::cos(car_.yaw)};
    if (hudSnap_.gameState == 0) {
        if (orbitPointerId_ < 0 && !hudSnap_.corrMode) orbitYaw_ += dt * 0.14f;
        float dx = car_.x + std::sin(orbitYaw_) * std::cos(orbitPitch_) * orbitDist_;
        float dy = car_.y + 0.85f + std::sin(orbitPitch_) * orbitDist_;
        float dz = car_.z + std::cos(orbitYaw_) * std::cos(orbitPitch_) * orbitDist_;
        camPos_ = {expLerp(camPos_.x, dx, 8.0f, dt), expLerp(camPos_.y, dy, 8.0f, dt), expLerp(camPos_.z, dz, 8.0f, dt)};
        camTarget_ = {car_.x, car_.y + 1.15f, car_.z};
    } else if (hudSnap_.camMode == 0) {
        // Zero-lag car-relative chase cam: anchor directly to car position, smooth only heading/distance/height/swing!
        camYaw_ += wrapAngle(car_.yaw - camYaw_) * (1.0f - std::exp(-9.5f * dt));
        camBack_ = expLerp(camBack_, 6.2f + clampf(car_.speed / 280.0f, 0.0f, 1.0f) * 1.4f, 6.0f, dt);
        camH_ = expLerp(camH_, 2.15f + clampf(car_.speed / 300.0f, 0.0f, 1.0f) * 0.25f, 6.0f, dt);
        camSwing_ = expLerp(camSwing_, car_.steer * -0.85f, 7.5f, dt);
        float cfx = std::sin(camYaw_), cfz = std::cos(camYaw_);
        float crx = std::cos(camYaw_), crz = -std::sin(camYaw_);
        camPos_ = {car_.x - cfx*camBack_ + crx*camSwing_, car_.y + camH_, car_.z - cfz*camBack_ + crz*camSwing_};
        float th = track_.getTerrainHeight(camPos_.x, camPos_.z);
        if (camPos_.y < th + 0.7f) camPos_.y = th + 0.7f;
        camTarget_ = {car_.x + cfx * 4.5f, car_.y + 1.05f, car_.z + cfz * 4.5f};
        targetFov = (54.0f + clampf(car_.speed / 260.0f, 0.0f, 1.0f) * 14.0f + (car_.boosting ? 7.0f : 0.0f)) * kDeg2Rad;
    } else if (hudSnap_.camMode == 1) {
        camPos_ = {car_.x + cf.x * 0.55f, car_.y + 1.32f, car_.z + cf.z * 0.55f};
        camTarget_ = {car_.x + cf.x * 26.0f, car_.y + 1.02f - car_.pitch * 8.0f, car_.z + cf.z * 26.0f};
        targetFov = (60.0f + clampf(car_.speed / 250.0f, 0.0f, 1.0f) * 14.0f) * kDeg2Rad;
    } else {
        float y = car_.yaw + orbitYaw_;
        camPos_ = {car_.x + std::sin(y)*std::cos(orbitPitch_)*orbitDist_,
                   std::max(car_.y + 0.8f + std::sin(orbitPitch_)*orbitDist_, track_.getTerrainHeight(car_.x, car_.z) + 0.8f),
                   car_.z + std::cos(y)*std::cos(orbitPitch_)*orbitDist_};
        camTarget_ = {car_.x, car_.y + 0.85f, car_.z};
    }
    camFov_ = expLerp(camFov_, targetFov, 6.0f, dt);
}

void ApexApp::stepSimOnly(float dt, const VehicleInput& in) {
    bool finished = false; int chimeHz = 0;
    float hw = customCar_ ? customCar_->halfW : 1.08f;
    float hl = customCar_ ? customCar_->halfL : 2.28f;
    float ox = customCar_ ? fit_.offsetX : 0.0f;
    float oz = customCar_ ? fit_.offsetZ : 0.0f;
    float wr = customCar_ ? customCar_->wheelRadius : 0.355f;
    float wGrip = kWeatherPresets[std::clamp(hudSnap_.weatherIdx, 0, 4)].gripMul;
    stepVehiclePhysics(car_, traffic_, smoke_, track_, world_.checkpoints, tune_, in,
                       hw, hl, ox, oz, wr, hudSnap_.gameState == 1, hudSnap_.timeTrial, dt, finished, chimeHz, wGrip);
    if (finished) hudSnap_.gameState = 2;
    if (chimeHz > 0) audio_.chime((float)chimeHz);
    if (kWeatherPresets[std::clamp(hudSnap_.weatherIdx, 0, 4)].lightning) {
        lightningFlash_ = std::max(0.0f, lightningFlash_ - dt * 3.8f);
        lightningTimer_ -= dt;
        if (lightningTimer_ <= 0.0f) {
            lightningFlash_ = 1.0f;
            lightningTimer_ = 4.2f + std::fmod(timeSec_ * 1.73f, 5.5f);
            audio_.triggerThunder();
        }
    } else {
        lightningFlash_ = 0.0f;
    }
    timeSec_ += dt;
    updateCamera(dt);
}

void ApexApp::setWeatherForCapture(int weatherIdx, float lightningFlash) {
    hudSnap_.weatherIdx = std::clamp(weatherIdx, 0, 4);
    lightningFlash_ = lightningFlash;
    renderer_.markCubeDirty();
}

void ApexApp::setGradeForCapture(int gradeMode, bool vxgiOn) {
    hudSnap_.gradeMode = std::clamp(gradeMode, 0, 3);
    hudSnap_.vxgiOn = vxgiOn && hudSnap_.vxgiReady;
}

void ApexApp::setStateForCapture(int gameState, int todIdx, bool corrMode, bool garageOpen,
                                 float sOffset, float orbitYaw, float orbitPitch, float orbitDist) {
    hudSnap_.gameState = gameState;
    hudSnap_.todIdx = todIdx;
    hudSnap_.corrMode = corrMode;
    hudSnap_.garageOpen = garageOpen;
    hudSnap_.garageTab = 0;
    hudSnap_.toastAlpha = 0.0f; toastTimer_ = 0.0f;
    if (sOffset >= 0.0f) {
        auto sp = track_.sampleAtS(sOffset);
        car_.x = sp.pos.x + sp.right.x * 1.9f;
        car_.y = sp.pos.y;
        car_.z = sp.pos.z + sp.right.z * 1.9f;
        car_.yaw = std::atan2(sp.tan.x, sp.tan.z);
        car_.pitch = std::asin(clampf(sp.tan.y, -0.4f, 0.4f));
        car_.vx = 0; car_.vz = 0; car_.speed = 0; car_.vForward = 0; car_.rpm = 900.0f;
        camYaw_ = car_.yaw;
        car_.landmark = track_.getLandmarkName(sp.frac);
        for (int li = 0; li < kShowcaseCount; ++li) {
            if (std::fabs(kShowcaseSpots[li].sPos - sOffset) < 20.0f) hudSnap_.locIdx = li;
        }
    }
    orbitYaw_ = orbitYaw; orbitPitch_ = orbitPitch; orbitDist_ = orbitDist;
    renderer_.markCubeDirty();
    updateCamera(1.0f);
}

uint64_t ApexApp::renderHeldFrame(VkContext& vk, float /*rawDt*/, uint32_t swapImgIdx) {
    recordWallFrame(false);
    int slot = -1;
    if (!heldQueue_.empty()) {
        slot = heldQueue_.front();
        heldQueue_.erase(heldQueue_.begin());
    }
    // Rebuild crisp native HUD over the held frame (zero 3D rendering cost!)
    hud_.build((float)vk.swapExtent.width, (float)vk.swapExtent.height, hudSnap_, car_, track_, traffic_, fit_, tune_, hudSnap_.resScale);
    hud_.upload(vk);
    renderer_.renderGeneratedPresent(vk, swapImgIdx, slot, hud_);
    uint64_t desiredNs = nextHeldPresentNs_;
    if (nextHeldPresentNs_ > 0 && !heldQueue_.empty()) nextHeldPresentNs_ += heldStepNs_;
    else nextHeldPresentNs_ = 0;
    return desiredNs;
}

uint64_t ApexApp::tickAndRender(VkContext& vk, float rawDt, uint32_t swapImgIdx) {
    float dt = clampf(rawDt, 0.001f, 0.05f);
    if (hudSnap_.drsOn && !hudSnap_.paused && activeSliders_.empty()) {
        drsTimer_ += dt;
        if (drsTimer_ >= 0.90f && lastRealDt_ > 0.002f) {
            drsTimer_ = 0.0f;
            float realFps = 1.0f / lastRealDt_;
            float targetFps = 55.0f;
            if (realFps < targetFps * 0.88f && hudSnap_.resScale > 0.501f) {
                hudSnap_.resScale = std::max(0.50f, hudSnap_.resScale - 0.05f);
                upscalerDirty_ = true;
            } else if (realFps > targetFps * 1.15f && hudSnap_.resScale < 0.999f) {
                hudSnap_.resScale = std::min(1.00f, hudSnap_.resScale + 0.05f);
                upscalerDirty_ = true;
            }
        }
    }
    if (activeSliders_.empty() && std::fabs(hudSnap_.resScale - appliedResScale_) > 0.008f) {
        upscalerDirty_ = true;
    }
    if (resizeDirty_ || qualityDirty_ || upscalerDirty_) {
        renderer_.resizeTargets(vk, vk.swapExtent.width, vk.swapExtent.height, hudSnap_.quality,
                                hudSnap_.resScale, hudSnap_.upMode, hudSnap_.halfResAoRefl);
        appliedResScale_ = hudSnap_.resScale;
        hudSnap_.renderW = renderer_.renderW();
        hudSnap_.renderH = renderer_.renderH();
        hudSnap_.aoW = renderer_.aoW();
        hudSnap_.aoH = renderer_.aoH();
        hudSnap_.reflW = renderer_.reflW();
        hudSnap_.reflH = renderer_.reflH();
        hudSnap_.outW = renderer_.lastSwapW();
        hudSnap_.outH = renderer_.lastSwapH();
        resizeDirty_ = qualityDirty_ = upscalerDirty_ = false;
        heldQueue_.clear();
    }

    // Consume any SAF model import handed off from Android Java UI thread
    {
        std::lock_guard<std::mutex> lk(modelMtx_);
        if (hasPendingModel_) {
            std::string err;
            if (!loadCustomModelBytes(vk, pendingModelName_, pendingModelBytes_.data(), pendingModelBytes_.size(), err)) {
                showToast(err);
            }
            hasPendingModel_ = false;
            pendingModelBytes_.clear();
        }
    }
    if (pendingRebuild_ && rawModel_) rebuildCustomCar(vk);

    // Consume any Wi-Fi Direct / P2P events from Android Java UI thread
    {
        std::string p2pIp, p2pMsg;
        bool p2pHost = false, doConn = false, doMsg = false;
        {
            std::lock_guard<std::mutex> lk(netMtx_);
            if (hasPendingP2p_) {
                p2pIp = pendingP2pIp_; p2pHost = pendingP2pHost_;
                hasPendingP2p_ = false; doConn = true;
            }
            if (hasPendingP2pStatus_) {
                p2pMsg = pendingP2pStatus_;
                hasPendingP2pStatus_ = false; doMsg = true;
            }
        }
        if (doConn) {
            net_.connectDirect(p2pIp, NetSession::kDefaultGamePort, 0, p2pHost);
            showToast(p2pHost ? "WIFI DIRECT HOST READY" : ("WIFI DIRECT CONNECTED: " + p2pIp));
        }
        if (doMsg && !p2pMsg.empty()) showToast(p2pMsg, 2.5f);
    }

    // Sync active multi-touch controls
    hudSnap_.leftPressed = hudSnap_.rightPressed = hudSnap_.brkPressed = hudSnap_.nosPressed = hudSnap_.gasPressed = false;
    for (const auto& kv : activeTouchBtns_) {
        if (kv.second == 1) hudSnap_.leftPressed = true;
        else if (kv.second == 2) hudSnap_.rightPressed = true;
        else if (kv.second == 3) hudSnap_.brkPressed = true;
        else if (kv.second == 4) hudSnap_.nosPressed = true;
        else if (kv.second == 5) hudSnap_.gasPressed = true;
    }

    if (!hudSnap_.paused) {
        VehicleInput in;
        in.gas = (keyW_ || hudSnap_.gasPressed) ? 1.0f : 0.0f;
        in.brk = (keyS_ || hudSnap_.brkPressed) ? 1.0f : 0.0f;
        in.left = (keyA_ || hudSnap_.leftPressed) ? 1.0f : 0.0f;
        in.right = (keyD_ || hudSnap_.rightPressed) ? 1.0f : 0.0f;
        in.handbrake = keySpace_;
        in.boost = (keyShift_ || hudSnap_.nosPressed);
        stepSimOnly(dt, in);
        const auto& wp = kWeatherPresets[std::clamp(hudSnap_.weatherIdx, 0, 4)];
        float baseSplash = car_.inWater ? clampf(car_.waterDepth * 3.8f * (0.28f + car_.speed / 110.0f), 0.0f, 1.0f) : 0.0f;
        float wetHiss = (!car_.inWater && (car_.wetness > 0.12f || wp.roadWetness > 0.3f))
                      ? std::max(car_.wetness, wp.roadWetness * 0.65f) * clampf(car_.speed / 180.0f, 0.0f, 0.28f) : 0.0f;
        float splashSfx = clampf(baseSplash + car_.entrySplash * 0.55f + wetHiss, 0.0f, 1.0f);
        float rainAmb = wp.rainMode == 2 ? 1.0f : (wp.rainMode == 1 ? 0.58f : 0.0f);
        audio_.update(car_.rpm, car_.speed, in.gas > 0 ? in.gas : (in.brk > 0 && car_.vForward < -0.4f ? 0.5f : 0.0f),
                      car_.slip, hudSnap_.gameState == 1, tune_.enginePitch, splashSfx, rainAmb);
    }

    net_.tick(dt, car_, hudSnap_.paintIdx, playerName_);
    syncNetToHud();

    recordWallFrame(true);
    if (toastTimer_ > 0.0f) {
        toastTimer_ -= dt;
        hudSnap_.toastAlpha = clampf(toastTimer_ * 2.0f, 0.0f, 1.0f);
    } else hudSnap_.toastAlpha = 0.0f;

    forest_.updateGrassRing(vk, track_, car_.x, car_.z, hudSnap_.quality, timeSec_ * 1000.0);
    hud_.build((float)vk.swapExtent.width, (float)vk.swapExtent.height, hudSnap_, car_, track_, traffic_, fit_, tune_, hudSnap_.resScale);
    hud_.upload(vk);

    RenderState rs;
    rs.todIdx = hudSnap_.todIdx;
    rs.weatherIdx = hudSnap_.weatherIdx;
    rs.paintIdx = hudSnap_.paintIdx;
    rs.quality = hudSnap_.quality;
    rs.aoOn = hudSnap_.aoOn;
    rs.cloudsOn = hudSnap_.cloudsOn;
    rs.rtOn = hudSnap_.rtMode > 0;
    rs.rtMode = hudSnap_.rtMode;
    rs.ssrOn = hudSnap_.ssrOn;
    rs.upMode = hudSnap_.upMode;
    rs.resScale = hudSnap_.resScale;
    rs.drsOn = hudSnap_.drsOn;
    rs.fgMult = hudSnap_.fgMult;
    rs.frameGenOn = (hudSnap_.fgMult >= 2);
    rs.halfResAoRefl = hudSnap_.halfResAoRefl;
    rs.vrsOn = hudSnap_.vrsOn;
    rs.gradeMode = hudSnap_.gradeMode;
    rs.vxgiOn = hudSnap_.vxgiOn && hudSnap_.vxgiReady;
    rs.frameDtSec = lastRealDt_;
    rs.lightningFlash = lightningFlash_;
    rs.corrMode = hudSnap_.corrMode;
    rs.timeTrial = hudSnap_.timeTrial;
    rs.racing = (hudSnap_.gameState == 1);
    rs.timeSec = timeSec_;
    rs.camFov = camFov_;
    rs.camPos = camPos_;
    rs.camTarget = camTarget_;

    renderer_.renderFrame(vk, swapImgIdx, rs, car_, fit_, customCar_ ? &(*customCar_) : nullptr,
                          traffic_, smoke_, world_, forest_, carMeshes_, tex_, hud_, &net_.peers());
    hudSnap_.renderW = renderer_.renderW();
    hudSnap_.renderH = renderer_.renderH();

    heldQueue_.clear();
    uint64_t desiredPresentNs = 0;
    nextHeldPresentNs_ = 0;
    if (hudSnap_.fgMult >= 2 && renderer_.fgReady() && !hudSnap_.paused) {
        int activeMult = (hudSnap_.fgMult >= 3 && renderer_.mfgCapable()) ? std::clamp(hudSnap_.fgMult, 2, 4) : 2;
        int numInterps = activeMult - 1;
        // renderFrame already presented fgMid_[0]; queue remaining interpolated frames then real frame (-1)
        for (int k = 1; k < numInterps; ++k) heldQueue_.push_back(k);
        heldQueue_.push_back(-1);

        if (hudSnap_.vrrOn && vk.displayTimingSupported) {
            uint64_t refNs = (vk.refreshCycleNs > 0) ? vk.refreshCycleNs : 8333333ull;
            heldStepNs_ = std::max<uint64_t>(lastRealFrameNs_ / (uint64_t)activeMult, refNs);
            uint64_t nowNs = monotonicNowNs();
            desiredPresentNs = nowNs + heldStepNs_;
            nextHeldPresentNs_ = desiredPresentNs + heldStepNs_;
        }
    }
    return desiredPresentNs;
}

} // namespace apex
