#include <chrono>
#include "../scene/AlpineTrain.h"
#include "ApexApp.h"
#include "../core/ThreadPool.h"
#include "../vk/CustomDriverLoader.h"
#include <cstdio>
#include <sstream>
#include <cmath>
#include <algorithm>
#include <ctime>
#include <fstream>

namespace apex {

bool ApexApp::init(const PlatformIO& io, VkContext& vk, bool enableAudio) {
    io_ = io;
    loadTuning();
    loadGfxSettings();
    vk.texCodecPref = std::clamp(pendingTexCodecPref_, 0, 4);
    const std::string pipeCachePath = io_.filesDir.empty() ? std::string() : (io_.filesDir + "/apex_vk_pipe.cache");
    if (!pipeCachePath.empty()) vk.loadPipelineCache(pipeCachePath);
    tex_ = buildProceduralTextures(vk, hudSnap_.potatoMode, &io_);
    track_ = buildTrackData();
    tex_.lightmapTex = bakeWorldLightmap(vk, track_, hudSnap_.potatoMode);
    (vk).destroyImage(tex_.satMap);
    tex_.satMap = buildSatelliteMap(vk, track_);
    smoke_.reserve(384);
    car_.debris.reserve(96);
    world_ = buildWorldMeshes(vk, track_, &io_);
    forest_ = buildForestAndProps(vk, track_, &io_);
    carMeshes_ = buildVehicleMeshes(vk, &io_);
    jetMeshes_ = buildJetMeshes(vk, &io_);
    traffic_ = createTrafficFleet(track_);
    resetCarToStart(car_, track_);
    spawnJetAtAirport(jet_, track_);
    camYaw_ = car_.yaw;
    forest_.updateGrassRing(vk, track_, car_.x, car_.z, hudSnap_.quality, 0.0, true);
    hud_.init(vk);
    if (!renderer_.init(vk, io_, track_, world_, forest_, carMeshes_, jetMeshes_, tex_)) return false;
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
    hudSnap_.texCodecPref = vk.texCodecPref;
    hudSnap_.texCodecPrefLabel = vk.texCodecPrefLabel();
    hudSnap_.gpuTiming = renderer_.gpuTimingSummary();
    hudSnap_.cpuMs = cpuFrameMs_;
    hudSnap_.waitMs = waitFrameMs_;
    hudSnap_.presMs = presFrameMs_;
    hudSnap_.renderW = renderer_.renderW();
    hudSnap_.renderH = renderer_.renderH();
    hudSnap_.aoW = renderer_.aoW();
    hudSnap_.aoH = renderer_.aoH();
    hudSnap_.reflW = renderer_.reflW();
    hudSnap_.reflH = renderer_.reflH();
    hudSnap_.outW = renderer_.lastSwapW();
    hudSnap_.outH = renderer_.lastSwapH();
    hudSnap_.rtMode = hudSnap_.potatoMode ? 0 : (renderer_.rtReady() ? 1 : (renderer_.computeReady() ? 2 : 0));
    hudSnap_.rtOn = hudSnap_.rtMode > 0;
    if (!hudSnap_.halfResAoRefl || hudSnap_.potatoMode) {
        upscalerDirty_ = true;
    }
    hudSnap_.vkCapsLine = vk.driverCapSummary();
    syncDriversToHud(&vk);
    syncVrrHint(&vk);
    if (enableAudio) audio_.init();
    updateCamera(1.0f);
    APEX_LOGI("ApexEngine v1.10.3 initialized (%.0fm track, threads=%u, Vulkan %s [%s], DRV=%s, TEX=%s [%s], QVERT=-%.2fMB, GPU-PART=%d, HW-RT=%d PT=%d CS-RT=%d VXGI=%d, FSR3=%d SGSR2=%d MFG=%d)",
              track_.totalLen, ThreadPool::global().workerCount(),
              vk.gpuName.c_str(), vk.isMali ? "Mali" : (vk.isAdreno ? "Adreno" : "Other"),
              hudSnap_.activeDriverStatus.c_str(),
              hudSnap_.texFormatLabel.c_str(), hudSnap_.texCodecPrefLabel.c_str(),
              (double)vk.quantizedVertBytesSaved / (1024.0 * 1024.0),
              renderer_.gpuParticlesReady() ? 1 : 0,
              hudSnap_.rtSupported ? 1 : 0, hudSnap_.ptSupported ? 1 : 0, hudSnap_.computeSupported ? 1 : 0,
              hudSnap_.vxgiReady ? 1 : 0,
              hudSnap_.fsr3Supported ? 1 : 0, hudSnap_.sgsr2Supported ? 1 : 0,
              hudSnap_.mfgCapable ? 1 : 0);
    return true;
}

void ApexApp::shutdown(VkContext& vk) {
    net_.stop();
    if (multicastHeld_) { io_.setMulticastLock(false); multicastHeld_ = false; }
    audio_.shutdown();
    if (customCar_) { customCar_->destroy(vk); customCar_.reset(); }
    renderer_.destroy(vk);
    hud_.destroy(vk);
    jetMeshes_.destroy(vk);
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
    char buf[280];
    std::snprintf(buf, sizeof(buf), "%d %d %d %d %d %d %d %d %d %d %d %d %d %.2f %.2f %.2f %.2f %.2f %.2f %.2f %.2f %d",
                  hudSnap_.halfResAoRefl ? 1 : 0, hudSnap_.vrsOn ? 1 : 0, hudSnap_.vrrOn ? 1 : 0,
                  hudSnap_.fgMult, hudSnap_.drsOn ? 1 : 0,
                  hudSnap_.gradeMode, hudSnap_.vxgiOn ? 1 : 0,
                  hudSnap_.potatoMode ? 1 : 0, hudSnap_.shadowOn ? 1 : 0, hudSnap_.bloomOn ? 1 : 0,
                  hudSnap_.volFogOn ? 1 : 0, hudSnap_.waterReflOn ? 1 : 0, hudSnap_.barrierMode,
                  hudSnap_.motionBlur, hudSnap_.clearcoatBoost, hudSnap_.waterDetail,
                  hudSnap_.drawDistScale, hudSnap_.grassDensity, hudSnap_.smokeDensity,
                  hudSnap_.bloomStrength, hudSnap_.exposureMul, hudSnap_.texCodecPref);
    io_.saveSetting("apex_gfx_v2", buf);
}

void ApexApp::loadGfxSettings() {
    std::string s = io_.loadSetting("apex_gfx_v2");
    if (!s.empty()) {
        std::istringstream iss(s);
        int hr=1, vrs=0, vrr=0, fgM=1, drs=0, grd=0, vx=1, pot=0, sh=1, bl=1, vf=1, wr=1, bm=0;
        if (iss >> hr >> vrs >> vrr >> fgM >> drs >> grd >> vx >> pot >> sh >> bl >> vf >> wr >> bm
                >> hudSnap_.motionBlur >> hudSnap_.clearcoatBoost >> hudSnap_.waterDetail
                >> hudSnap_.drawDistScale >> hudSnap_.grassDensity >> hudSnap_.smokeDensity
                >> hudSnap_.bloomStrength >> hudSnap_.exposureMul) {
            hudSnap_.halfResAoRefl = (hr != 0);
            hudSnap_.vrsOn = (vrs != 0);
            hudSnap_.vrrOn = (vrr != 0);
            hudSnap_.fgMult = std::clamp(fgM, 1, 4);
            hudSnap_.frameGenOn = (hudSnap_.fgMult >= 2);
            hudSnap_.drsOn = (drs != 0);
            hudSnap_.gradeMode = std::clamp(grd, 0, 3);
            hudSnap_.vxgiOn = (vx != 0);
            hudSnap_.potatoMode = (pot != 0);
            hudSnap_.shadowOn = (sh != 0);
            hudSnap_.bloomOn = (bl != 0);
            hudSnap_.volFogOn = (vf != 0);
            hudSnap_.waterReflOn = (wr != 0);
            hudSnap_.barrierMode = std::clamp(bm, 0, 2);
            int tcp = 0;
            if (iss >> tcp) {
                pendingTexCodecPref_ = std::clamp(tcp, 0, 4);
                hudSnap_.texCodecPref = pendingTexCodecPref_;
            }
            return;
        }
    }
    std::string s1 = io_.loadSetting("apex_gfx_v1");
    if (s1.empty()) return;
    std::istringstream iss(s1);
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

void ApexApp::syncDriversToHud(const VkContext* vkOpt) {
    hudSnap_.installedDrivers.clear();
    auto list = CustomDriverLoader::listInstalled(io_.filesDir);
    CustomDriverInfo act;
    bool hasAct = CustomDriverLoader::getActive(io_.filesDir, act);
    for (const auto& d : list) {
        hudSnap_.installedDrivers.push_back({d.id, d.name, d.author, hasAct && d.id == act.id});
    }
    if (vkOpt && vkOpt->customDriverActive) {
        hudSnap_.customDriverActive = true;
        hudSnap_.activeDriverStatus = vkOpt->customDriverStatus;
    } else if (hasAct) {
        hudSnap_.customDriverActive = false;
        hudSnap_.activeDriverStatus = "SELECTED: " + act.name + " (RESTART)";
    } else {
        hudSnap_.customDriverActive = false;
        hudSnap_.activeDriverStatus = "SYSTEM VULKAN (DEFAULT)";
    }
}

void ApexApp::applyPotatoPreset(bool on) {
    hudSnap_.potatoMode = on;
    if (on) {
        hudSnap_.quality = 0;
        hudSnap_.shadowOn = false;
        hudSnap_.bloomOn = false;
        hudSnap_.volFogOn = false;
        hudSnap_.waterReflOn = false;
        hudSnap_.aoOn = false;
        hudSnap_.cloudsOn = false;
        hudSnap_.vxgiOn = false;
        hudSnap_.rtMode = 0; hudSnap_.rtOn = false;
        hudSnap_.motionBlur = 0.0f;
        hudSnap_.waterDetail = 0.25f;
        hudSnap_.drawDistScale = 0.45f;
        hudSnap_.grassDensity = 0.0f;
        hudSnap_.smokeDensity = 0.35f;
        hudSnap_.resScale = 0.60f;
        hudSnap_.halfResAoRefl = true;
    } else {
        hudSnap_.shadowOn = true;
        hudSnap_.bloomOn = true;
        hudSnap_.volFogOn = true;
        hudSnap_.waterReflOn = true;
        hudSnap_.aoOn = true;
        hudSnap_.cloudsOn = true;
        hudSnap_.vxgiOn = hudSnap_.vxgiReady;
        hudSnap_.rtMode = hudSnap_.rtSupported ? 1 : (hudSnap_.computeSupported ? 2 : 0);
        hudSnap_.rtOn = hudSnap_.rtMode > 0;
        hudSnap_.motionBlur = 0.45f;
        hudSnap_.waterDetail = 1.0f;
        hudSnap_.drawDistScale = 1.0f;
        hudSnap_.grassDensity = 1.0f;
        hudSnap_.smokeDensity = 1.0f;
        hudSnap_.resScale = 1.0f;
    }
    qualityDirty_ = true;
    upscalerDirty_ = true;
    forest_.invalidateGrass();
    saveGfxSettings();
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
    showToast("PARSING 3D MODEL...");
    ThreadPool::global().enqueue([this, fileName, buf = std::move(bytes)]() mutable {
        RawModel rm;
        std::string err;
        bool ok = parseModelBytes(fileName, buf.data(), buf.size(), rm, err);
        std::lock_guard<std::mutex> lk(modelMtx_);
        pendingModelName_ = fileName;
        if (ok) {
            pendingParsedModel_ = std::move(rm);
            pendingModelErr_.clear();
        } else {
            pendingParsedModel_.reset();
            pendingModelErr_ = err.empty() ? "MODEL IMPORT FAILED" : err;
        }
        hasPendingParsedModel_ = true;
    });
}

void ApexApp::onDriverImported(const std::string& driverId) {
    std::lock_guard<std::mutex> lk(modelMtx_);
    pendingDriverId_ = driverId;
    hasPendingDriver_ = true;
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
        if (!p.active || !p.hasState) continue;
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
            hudSnap_.onFoot = false;
            hudSnap_.radarX = (player_.active ? player_.x : (car_.x));
            hudSnap_.radarZ = (player_.active ? player_.z : (car_.z));
            hudSnap_.radarYaw = std::atan2(camTarget_.x - camPos_.x, camTarget_.z - camPos_.z);
            hudSnap_.navScrVis = false;
            if (hudSnap_.navIdx >= 0 && hudSnap_.navIdx < kShowcaseCount) {
                float dstS = kShowcaseSpots[hudSnap_.navIdx].sPos;
                TrackSample dstSp = track_.sampleAtS(dstS);
                TrackQuery pq = track_.queryNearest(hudSnap_.radarX, hudSnap_.radarZ);
                float curS = pq.sample.s;
                float fwdD = std::fmod(dstS - curS + track_.totalLen, track_.totalLen);
                float revD = track_.totalLen - fwdD;
                bool goFwd = (fwdD <= revD);
                float routeD = goFwd ? fwdD : revD;
                float straightD = std::hypot(dstSp.pos.x - hudSnap_.radarX, dstSp.pos.z - hudSnap_.radarZ);
                hudSnap_.navDestX = dstSp.pos.x;
                hudSnap_.navDestZ = dstSp.pos.z;
                hudSnap_.navDestS = dstS;
                hudSnap_.navPlayerS = curS;
                hudSnap_.navDir = goFwd ? 1 : -1;
                bool offMainLoop = (pq.dist > kRoadHalfW + 22.0f);
            hudSnap_.navDistM = offMainLoop ? straightD : routeD;
                if (straightD < 30.0f) {
                    showToast(std::string("ARRIVED AT ") + kShowcaseSpots[hudSnap_.navIdx].name + "!", 3.2f);
                    hudSnap_.navIdx = -1;
                } else {
                    float lookS = std::fmod(curS + (goFwd ? 48.0f : -48.0f) + track_.totalLen, track_.totalLen);
                    TrackSample aSp = track_.sampleAtS(lookS);
                    Vec3 t0 = pq.sample.tan * (goFwd ? 1.0f : -1.0f);
                    Vec3 t1 = aSp.tan * (goFwd ? 1.0f : -1.0f);
                    float crossY = t0.z * t1.x - t0.x * t1.z;
                    if (std::fabs(crossY) > 0.44f) hudSnap_.navTurn = (crossY > 0.0f) ? 2 : -2;
                    else if (std::fabs(crossY) > 0.17f) hudSnap_.navTurn = (crossY > 0.0f) ? 1 : -1;
                    else hudSnap_.navTurn = 0;
                    Vec3 wp = dstSp.pos + Vec3{0.0f, 11.0f, 0.0f};
                    Vec3 cFwd = (camTarget_ - camPos_).normalized();
                    Vec3 cRgt = Vec3::cross(cFwd, Vec3{0.0f, 1.0f, 0.0f}).normalized();
                    Vec3 cUp  = Vec3::cross(cRgt, cFwd).normalized();
                    Vec3 rel = wp - camPos_;
                    float zc = Vec3::dot(rel, cFwd);
                    if (zc > 2.0f) {
                        float xc = Vec3::dot(rel, cRgt);
                        float yc = Vec3::dot(rel, cUp);
                        float aspect = 16.0f / 9.0f;
                        float tanHalf = std::tan(clampf(camFov_, 0.35f, 1.9f) * 0.5f);
                        float ndcX = xc / (zc * tanHalf * aspect);
                        float ndcY = -yc / (zc * tanHalf);
                        if (std::fabs(ndcX) < 0.96f && std::fabs(ndcY) < 0.92f) {
                            hudSnap_.navScrX = ndcX * 0.5f + 0.5f;
                            hudSnap_.navScrY = ndcY * 0.5f + 0.5f;
                            hudSnap_.navScrVis = true;
                        }
                    }
                }
            } player_.active = false; hudSnap_.photoMode = false;
            jet_.active = false; hudSnap_.jetActive = false;
            resetBarriers(car_); resetCarToStart(car_, track_); camYaw_ = car_.yaw;
            forest_.invalidateGrass();
            showToast("GO! 3 LAPS");
            break;
        case UIAction::StartCruise:
            hudSnap_.timeTrial = false; hudSnap_.gameState = 1; hudSnap_.camMode = 0; hudSnap_.paused = false;
            hudSnap_.onFoot = false; player_.active = false; hudSnap_.photoMode = false;
            jet_.active = false; hudSnap_.jetActive = false;
            resetBarriers(car_); resetCarToStart(car_, track_); camYaw_ = car_.yaw;
            forest_.invalidateGrass();
            showToast("SCENIC CRUISE");
            break;
        case UIAction::RetryRace:
            hudSnap_.gameState = 1; hudSnap_.paused = false; hudSnap_.onFoot = false; player_.active = false;
            jet_.active = false; hudSnap_.jetActive = false;
            resetBarriers(car_); resetCarToStart(car_, track_); camYaw_ = car_.yaw;
            break;
        case UIAction::FreeCruise:
            hudSnap_.timeTrial = false; hudSnap_.gameState = 1; hudSnap_.paused = false; hudSnap_.onFoot = false; player_.active = false;
            jet_.active = false; hudSnap_.jetActive = false;
            resetBarriers(car_); resetCarToStart(car_, track_); camYaw_ = car_.yaw;
            break;
        case UIAction::Menu:
            hudSnap_.gameState = 0; hudSnap_.garageOpen = false; hudSnap_.photoMode = false;
            hudSnap_.onFoot = false; player_.active = false;
            jet_.active = false; hudSnap_.jetActive = false;
            break;
        case UIAction::TogglePause:
            hudSnap_.paused = !hudSnap_.paused; audio_.setPaused(hudSnap_.paused);
            showToast(hudSnap_.paused ? "PAUSED" : "RESUMED");
            break;
        case UIAction::OpenPhotoMode:
            hudSnap_.photoMode = true; hudSnap_.photoHideUi = false;
            hudSnap_.garageOpen = false; hudSnap_.paused = true; audio_.setPaused(true);
            hudSnap_.photoFovDeg = clampf(camFov_ / kDeg2Rad, 25.0f, 90.0f);
            showToast("PHOTO MODE * DRAG TO ORBIT");
            break;
        case UIAction::ExitPhotoMode:
            hudSnap_.photoMode = false; hudSnap_.photoHideUi = false;
            hudSnap_.photoPtRunning = false; photoPtPending_ = false;
            hudSnap_.photoRollDeg = 0.0f;
            hudSnap_.paused = false; audio_.setPaused(false);
            break;
        case UIAction::PhotoToggleHideUi:
            hudSnap_.photoHideUi = !hudSnap_.photoHideUi;
            break;
        case UIAction::PhotoCyclePtSamples: {
            static const int kSmps[] = {4, 8, 16, 32};
            int cur = 0;
            for (int i = 0; i < 4; ++i) if (kSmps[i] == hudSnap_.photoPtSamples) cur = i;
            hudSnap_.photoPtSamples = kSmps[(cur + 1) % 4];
            showToast("PT SAMPLES: " + std::to_string(hudSnap_.photoPtSamples));
            break;
        }
        case UIAction::PhotoSnapPng:
            photoSnapPending_ = true;
            showToast("CAPTURING PNG...");
            break;
        case UIAction::PhotoStartPt:
            if (!photoPtPending_) {
                photoPtPending_ = true;
                hudSnap_.photoPtRunning = true;
                hudSnap_.photoPtProgress = 0;
                photoAccumRgb_.clear();
                photoPtPrevRtMode_ = hudSnap_.rtMode;
                if (hudSnap_.ptSupported) hudSnap_.rtMode = 3;
                else if (hudSnap_.rtSupported) hudSnap_.rtMode = 1;
                else if (hudSnap_.computeSupported) hudSnap_.rtMode = 2;
                showToast("RENDERING PT PHOTO...");
            }
            break;
        case UIAction::ToggleOnFoot:
            if (hudSnap_.gameState != 1) break;
            if (jet_.active) {
                jet_.active = false;
                hudSnap_.jetActive = false;
                camYaw_ = car_.yaw;
                showToast("RETURNED TO GT");
                break;
            }
            if (!player_.active) {
                enterOnFoot(player_, car_, track_);
                hudSnap_.onFoot = true;
                showToast("ON FOOT * E OR CAR TO ENTER");
            } else {
                float d = std::hypot(player_.x - car_.x, player_.z - car_.z);
                if (d > 7.5f) {
                    // Teleport gracefully into the car from anywhere so players never get stuck far away!
                    showToast("RETURNED TO GT");
                } else {
                    showToast("ENTERED GT");
                }
                player_.active = false;
                hudSnap_.onFoot = false;
                camYaw_ = car_.yaw;
            }
            break;
        case UIAction::ToggleJetMode:
            if (hudSnap_.gameState == 0) hudSnap_.gameState = 1;
            if (!jet_.spawned) spawnJetAtAirport(jet_, track_);
            if (!jet_.active) {
                player_.active = false;
                hudSnap_.onFoot = false;
                jet_.active = true;
                hudSnap_.jetActive = true;
                hudSnap_.garageOpen = false;
                camYaw_ = jet_.yaw;
                showToast("FIGHTER JET * J FOR CAR");
            } else {
                jet_.active = false;
                hudSnap_.jetActive = false;
                camYaw_ = car_.yaw;
                showToast("ENTERED GT");
            }
            break;
        case UIAction::ToggleJetGear:
            gearTogglePending_ = true;
            showToast(jet_.gearDown ? "GEAR UP" : "GEAR DOWN");
            break;
        case UIAction::CycleTexCodec:
            hudSnap_.texCodecPref = (hudSnap_.texCodecPref + 1) % 5;
            pendingTexCodecPref_ = hudSnap_.texCodecPref;
            texRefreshPending_ = true;
            saveGfxSettings();
            if (vkOpt) {
                vkOpt->texCodecPref = hudSnap_.texCodecPref;
                vkDeviceWaitIdle(vkOpt->device);
                tex_.destroy(*vkOpt);
                tex_ = buildProceduralTextures(*vkOpt, hudSnap_.potatoMode, &io_);
                tex_.lightmapTex = bakeWorldLightmap(*vkOpt, track_, hudSnap_.potatoMode);
                renderer_.refreshTextures(*vkOpt, tex_, world_);
                hudSnap_.texCodecPrefLabel = vkOpt->texCodecPrefLabel();
                hudSnap_.texFormatLabel = vkOpt->texFormatLabel();
                hudSnap_.astcActive = vkOpt->astcLdrSupported;
                texRefreshPending_ = false;
                showToast("TEX: " + hudSnap_.texCodecPrefLabel + " (" + hudSnap_.texFormatLabel + ")");
            } else {
                static const char* kPrefNames[] = {"AUTO", "ASTC", "BCN", "ETC2", "RGBA8"};
                hudSnap_.texCodecPrefLabel = kPrefNames[hudSnap_.texCodecPref];
                showToast("REBUILDING TEX: " + hudSnap_.texCodecPrefLabel + "...");
            }
            break;
        case UIAction::CycleTraffic: {
            hudSnap_.trafficLevel = (hudSnap_.trafficLevel + 1) % 4;
            static const int kTrfCounts[4] = {0, 6, 12, 24};
            static const char* kTrfNames[4] = {"TRAFFIC: NONE", "TRAFFIC: LOW (6)", "TRAFFIC: MED (12)", "TRAFFIC: HIGH (24)"};
            traffic_ = createTrafficFleet(track_, kTrfCounts[hudSnap_.trafficLevel]);
            showToast(kTrfNames[hudSnap_.trafficLevel]);
            break;
        }
        case UIAction::ToggleProfiler:
            hudSnap_.profilerOpen = !hudSnap_.profilerOpen;
            profPointerId_ = -1;
            break;
        case UIAction::ToggleFullMap:
            hudSnap_.fullMapOpen = !hudSnap_.fullMapOpen;
            joyPointerId_ = -1;
            hudSnap_.joyX = 0.0f; hudSnap_.joyY = 0.0f;
            break;
        case UIAction::SelectNavSpot: {
            int idx = param;
            if (idx >= 0 && idx < kShowcaseCount) {
                hudSnap_.navIdx = idx;
                hudSnap_.fullMapOpen = false;
                showToast(std::string("GPS -> ") + kShowcaseSpots[idx].name, 2.5f);
            } else {
                hudSnap_.navIdx = -1;
                hudSnap_.fullMapOpen = false;
                showToast("GPS NAVIGATION: OFF", 1.8f);
            }
            break;
        }
        case UIAction::CycleNav:
            hudSnap_.navIdx++;
            if (hudSnap_.navIdx >= kShowcaseCount) hudSnap_.navIdx = -1;
            if (hudSnap_.navIdx >= 0) {
                showToast(std::string("GPS -> ") + kShowcaseSpots[hudSnap_.navIdx].name, 2.4f);
            } else {
                showToast("GPS NAVIGATION: OFF", 1.8f);
            }
            break;
        case UIAction::ExportVkInfo:
            exportVkPending_ = true;
            showToast("EXPORTING VULKAN PROFILE JSON...");
            break;
        case UIAction::CycleCharacter:
            hudSnap_.charIdx = (hudSnap_.charIdx + 1) % kCharCount;
            charSwitchPending_ = true;
            showToast(std::string("CHARACTER: ") + kCharLabels[hudSnap_.charIdx]);
            break;
        case UIAction::ToggleFirstPerson:
            player_.firstPerson = !player_.firstPerson;
            hudSnap_.firstPerson = player_.firstPerson;
            showToast(player_.firstPerson ? "1ST PERSON VIEW" : "3RD PERSON VIEW");
            break;
        case UIAction::ToggleAO:
            hudSnap_.aoOn = !hudSnap_.aoOn; saveGfxSettings(); showToast(hudSnap_.aoOn ? "SSAO ON" : "SSAO OFF");
            break;
        case UIAction::ToggleShadow:
            hudSnap_.shadowOn = !hudSnap_.shadowOn; saveGfxSettings(); showToast(hudSnap_.shadowOn ? "SHADOWS ON" : "SHADOWS OFF");
            break;
        case UIAction::ToggleBloom:
            hudSnap_.bloomOn = !hudSnap_.bloomOn; saveGfxSettings(); showToast(hudSnap_.bloomOn ? "BLOOM ON" : "BLOOM OFF");
            break;
        case UIAction::ToggleVolFog:
            hudSnap_.volFogOn = !hudSnap_.volFogOn; saveGfxSettings(); showToast(hudSnap_.volFogOn ? "VOL FOG ON" : "VOL FOG OFF");
            break;
        case UIAction::ToggleWaterRefl:
            hudSnap_.waterReflOn = !hudSnap_.waterReflOn; saveGfxSettings(); showToast(hudSnap_.waterReflOn ? "WATER REFL ON" : "WATER REFL OFF");
            break;
        case UIAction::CycleBarrierMode: {
            hudSnap_.barrierMode = (hudSnap_.barrierMode + 1) % 3;
            saveGfxSettings();
            const char* bm[] = {"BARRIERS: BREAKABLE", "BARRIERS: SOLID", "BARRIERS: OFF (FREE ROAM)"};
            showToast(bm[hudSnap_.barrierMode]);
            break;
        }
        case UIAction::ResetBarriers:
            resetBarriers(car_);
            hudSnap_.brokenBarriers = 0;
            showToast("GUARDRAILS RESTORED");
            break;
        case UIAction::ResetGfxDefaults:
            applyPotatoPreset(false);
            hudSnap_.quality = 1;
            hudSnap_.bloomStrength = 1.0f;
            hudSnap_.exposureMul = 1.0f;
            hudSnap_.clearcoatBoost = 1.0f;
            hudSnap_.gradeMode = 0;
            saveGfxSettings();
            showToast("GRAPHICS DEFAULTS RESTORED");
            break;
        case UIAction::PickDriver:
            io_.requestOpenDriverPicker();
            break;
        case UIAction::UseSystemDriver:
            CustomDriverLoader::setActive(io_.filesDir, "");
            syncDriversToHud(vkOpt);
            showToast("SYSTEM VK SET * RESTART APP");
            break;
        case UIAction::ActivateDriver:
            if (param >= 0 && param < (int)hudSnap_.installedDrivers.size()) {
                CustomDriverLoader::setActive(io_.filesDir, hudSnap_.installedDrivers[param].id);
                syncDriversToHud(vkOpt);
                showToast("DRIVER SELECTED * RESTART APP");
            }
            break;
        case UIAction::RemoveDriver:
            if (param >= 0 && param < (int)hudSnap_.installedDrivers.size()) {
                CustomDriverLoader::removeDriver(io_.filesDir, hudSnap_.installedDrivers[param].id);
                syncDriversToHud(vkOpt);
                showToast("CUSTOM DRIVER REMOVED");
            }
            break;
        case UIAction::SelectPotato:
            applyPotatoPreset(!hudSnap_.potatoMode);
            showToast(hudSnap_.potatoMode ? "POTATO MODE (MAX FPS)" : "STANDARD GRAPHICS RESTORED");
            break;
        case UIAction::SelectLowQual:
            hudSnap_.potatoMode = false;
            hudSnap_.quality = 0;
            hudSnap_.shadowOn = true; hudSnap_.bloomOn = false; hudSnap_.volFogOn = false;
            hudSnap_.waterReflOn = false; hudSnap_.aoOn = false; hudSnap_.cloudsOn = true;
            hudSnap_.vxgiOn = false; hudSnap_.rtMode = 0; hudSnap_.rtOn = false;
            hudSnap_.motionBlur = 0.0f; hudSnap_.waterDetail = 0.5f; hudSnap_.drawDistScale = 0.65f;
            hudSnap_.grassDensity = 0.25f; hudSnap_.smokeDensity = 0.6f; hudSnap_.resScale = 0.75f;
            qualityDirty_ = true; upscalerDirty_ = true; forest_.invalidateGrass(); saveGfxSettings();
            showToast("PRESET: LOW");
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
            hudSnap_.cloudsOn = !hudSnap_.cloudsOn; saveGfxSettings(); showToast(hudSnap_.cloudsOn ? "3D CLOUDS ON" : "3D CLOUDS OFF");
            break;
        case UIAction::ToggleRT:
            hudSnap_.potatoMode = false;
            if (hudSnap_.ptSupported) {
                if (hudSnap_.rtMode == 1) hudSnap_.rtMode = 3;
                else if (hudSnap_.rtMode == 3) hudSnap_.rtMode = 2;
                else if (hudSnap_.rtMode == 2) hudSnap_.rtMode = 0;
                else hudSnap_.rtMode = 1;
            } else if (hudSnap_.rtSupported) {
                hudSnap_.rtMode = (hudSnap_.rtMode + 1) % 3;
            } else if (hudSnap_.computeSupported) {
                hudSnap_.rtMode = (hudSnap_.rtMode == 2) ? 0 : 2;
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
            car_.roll = 0; car_.vx = 0; car_.vz = 0; car_.speed = 0; car_.vForward = 0;
            car_.s = sp.s;
            car_.landmark = track_.getLandmarkName(sp.frac);
            if (player_.active) enterOnFoot(player_, car_, track_);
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
            hudSnap_.potatoMode = false;
            hudSnap_.quality = std::clamp(param, 0, 2);
            hudSnap_.shadowOn = true; hudSnap_.bloomOn = true; hudSnap_.volFogOn = (hudSnap_.quality >= 1);
            hudSnap_.waterReflOn = true; hudSnap_.aoOn = true; hudSnap_.cloudsOn = true;
            hudSnap_.vxgiOn = hudSnap_.vxgiReady && (hudSnap_.quality >= 1);
            hudSnap_.drawDistScale = hudSnap_.quality == 2 ? 1.25f : (hudSnap_.quality == 1 ? 1.0f : 0.78f);
            hudSnap_.grassDensity = hudSnap_.quality == 2 ? 1.0f : (hudSnap_.quality == 1 ? 0.85f : 0.45f);
            hudSnap_.waterDetail = hudSnap_.quality == 2 ? 1.35f : (hudSnap_.quality == 1 ? 1.0f : 0.65f);
            qualityDirty_ = true; forest_.invalidateGrass(); saveGfxSettings();
            break;
        case UIAction::ToggleGarage: hudSnap_.garageOpen = !hudSnap_.garageOpen; if (hudSnap_.garageOpen) syncDriversToHud(vkOpt); break;
        case UIAction::CloseGarage:  hudSnap_.garageOpen = false; break;
        case UIAction::TabModel:     hudSnap_.garageTab = 0; break;
        case UIAction::TabTune:      hudSnap_.garageTab = 1; break;
        case UIAction::TabGfx:       hudSnap_.garageTab = 2; syncDriversToHud(vkOpt); break;
        case UIAction::TabMulti:     hudSnap_.garageTab = 3; break;
        case UIAction::OpenMulti:    hudSnap_.garageOpen = true; hudSnap_.garageTab = 3; break;
        case UIAction::HostLan:
            io_.setMulticastLock(true); multicastHeld_ = true;
            if (net_.startLanHost("APEX PASS ROOM", NetSession::kDefaultGamePort, io_.getLocalIpv4())) showToast("LAN HOSTING (" + std::to_string(net_.localPort()) + ")");
            else {
                bool blocked = (net_.lastSockErrno() == 13 || net_.lastSockErrno() == 1);
                showToast(net_.statusText().empty() ? "LAN HOST FAILED" : (net_.statusText() + (blocked ? " - ALLOW NET/REINSTALL" : "")), 3.6f);
                if (blocked) io_.requestNetworkPermission(true);
            }
            syncNetToHud();
            break;
        case UIAction::ScanLan:
            io_.setMulticastLock(true); multicastHeld_ = true;
            if (net_.startLanScan()) showToast("SCANNING LAN...");
            else {
                bool blocked = (net_.lastSockErrno() == 13 || net_.lastSockErrno() == 1);
                showToast(net_.statusText().empty() ? "LAN SCAN FAILED" : net_.statusText(), 3.2f);
                if (blocked) io_.requestNetworkPermission(true);
            }
            syncNetToHud();
            break;
        case UIAction::JoinLanRoom:
            if (param >= 0 && param < (int)net_.discoveredRooms().size()) {
                if (net_.joinLanRoom(net_.discoveredRooms()[param])) showToast("JOINING LAN ROOM...");
                else {
                    bool blocked = (net_.lastSockErrno() == 13 || net_.lastSockErrno() == 1);
                    showToast(net_.statusText().empty() ? "LAN JOIN FAILED" : net_.statusText(), 3.2f);
                    if (blocked) io_.requestNetworkPermission(true);
                }
            }
            syncNetToHud();
            break;
        case UIAction::HostP2p:
            if (net_.startP2pHost(NetSession::kDefaultGamePort, io_.getLocalIpv4())) {
                io_.copyText(net_.inviteCode());
                showToast("P2P CODE COPIED: " + net_.inviteCode(), 3.2f);
            } else {
                bool blocked = (net_.lastSockErrno() == 13 || net_.lastSockErrno() == 1);
                showToast(net_.statusText().empty() ? "P2P HOST FAILED" : (net_.statusText() + (blocked ? " - ALLOW NET/REINSTALL" : "")), 3.8f);
                if (blocked) io_.requestNetworkPermission(true);
            }
            syncNetToHud();
            break;
        case UIAction::JoinP2pClip: {
            std::string clip = io_.readClipboard();
            if (clip.empty()) showToast("CLIPBOARD EMPTY - COPY APEX CODE");
            else if (net_.joinP2pCode(clip)) showToast("CONNECTING UDP P2P...");
            else {
                bool blocked = (net_.lastSockErrno() == 13 || net_.lastSockErrno() == 1);
                showToast(net_.statusText().empty() ? "INVALID P2P INVITE CODE" : net_.statusText(), 3.2f);
                if (blocked) io_.requestNetworkPermission(true);
            }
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
        case UIAction::Respawn:
            respawnCarOnTrack(car_, track_);
            if (player_.active) enterOnFoot(player_, car_, track_);
            camYaw_ = car_.yaw; showToast("RESET TO HIGHWAY"); break;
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
    if (!hudSnap_.fullMapOpen && !hudSnap_.garageOpen && hud_.joyRect().active && joyPointerId_ < 0) {
        const auto& jr = hud_.joyRect();
        float dx = x - jr.cx, dy = y - jr.cy;
        if (std::hypot(dx, dy) <= jr.rad * 1.35f) {
            joyPointerId_ = pid;
            float inv = 1.0f / std::max(jr.rad, 1.0f);
            float lx = dx * inv, ly = dy * inv;
            float l = std::hypot(lx, ly);
            if (l > 1.0f) { lx /= l; ly /= l; }
            hudSnap_.joyX = lx; hudSnap_.joyY = ly;
            return;
        }
    }
    for (const auto& tr : hud_.touchRects()) {
        if (x >= tr.x && x <= tr.x + tr.w && y >= tr.y && y <= tr.y + tr.h) {
            activeTouchBtns_[pid] = tr.param;
            return;
        }
    }
    for (auto& sl : const_cast<std::vector<UISliderState>&>(hud_.sliders())) {
        if (x >= sl.x && x <= sl.x + sl.w && y >= sl.y && y <= sl.y + sl.h) {
            float t = clampf((x - (sl.x + 8.0f)) / std::max(sl.w - 16.0f, 1.0f), 0.0f, 1.0f);
            *sl.target = lerpf(sl.minV, sl.maxV, t);
            if (sl.triggersRebuild) pendingRebuild_ = true;
            saveTuning(); saveModelFix(); saveGfxSettings();
            activeSliders_[pid] = &sl;
            return;
        }
    }
    for (const auto& hr : hud_.hitRects()) {
        if (x >= hr.x && x <= hr.x + hr.w && y >= hr.y && y <= hr.y + hr.h) {
            dispatchUIAction(nullptr, hr.action, hr.param);
            return;
        }
    }
    if (orbitPointerId_ < 0) {
        orbitPointerId_ = pid;
        orbitLastX_ = x; orbitLastY_ = y;
    } else if (pinchPointerId_ < 0 && pid != orbitPointerId_) {
        pinchPointerId_ = pid;
        pinchLastX_ = x; pinchLastY_ = y;
        pinchLastDist_ = std::hypot(pinchLastX_ - orbitLastX_, pinchLastY_ - orbitLastY_);
    }
}

void ApexApp::onPointerMove(int32_t pid, float x, float y) {
    if (pid == joyPointerId_ && hud_.joyRect().active) {
        const auto& jr = hud_.joyRect();
        float inv = 1.0f / std::max(jr.rad, 1.0f);
        float lx = (x - jr.cx) * inv, ly = (y - jr.cy) * inv;
        float l = std::hypot(lx, ly);
        if (l > 1.0f) { lx /= l; ly /= l; }
        hudSnap_.joyX = lx; hudSnap_.joyY = ly;
        return;
    }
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
    if (pid == orbitPointerId_ || pid == pinchPointerId_) {
        if (orbitPointerId_ >= 0 && pinchPointerId_ >= 0) {
            if (pid == orbitPointerId_) { orbitLastX_ = x; orbitLastY_ = y; }
            else { pinchLastX_ = x; pinchLastY_ = y; }
            float curDist = std::hypot(pinchLastX_ - orbitLastX_, pinchLastY_ - orbitLastY_);
            if (pinchLastDist_ > 8.0f && curDist > 8.0f) {
                float delta = curDist - pinchLastDist_;
                float minD = player_.active ? 1.5f : 3.2f;
                float maxD = player_.active ? 12.0f : 18.0f;
                orbitDist_ = clampf(orbitDist_ - delta * 0.018f, minD, maxD);
            }
            pinchLastDist_ = curDist;
        } else if (pid == orbitPointerId_) {
            orbitYaw_ -= (x - orbitLastX_) * 0.0065f;
            orbitPitch_ = clampf(orbitPitch_ + (y - orbitLastY_) * 0.005f, -0.15f, 0.95f);
            orbitLastX_ = x; orbitLastY_ = y;
        }
    }
}

void ApexApp::onPointerUp(int32_t pid, float /*x*/, float /*y*/) {
    if (pid == joyPointerId_) {
        joyPointerId_ = -1;
        hudSnap_.joyX = 0.0f; hudSnap_.joyY = 0.0f;
        return;
    }
    activeTouchBtns_.erase(pid);
    activeSliders_.erase(pid);
    if (pid == pinchPointerId_) { pinchPointerId_ = -1; pinchLastDist_ = 0.0f; }
    else if (pid == orbitPointerId_) {
        if (pinchPointerId_ >= 0) {
            orbitPointerId_ = pinchPointerId_;
            orbitLastX_ = pinchLastX_; orbitLastY_ = pinchLastY_;
            pinchPointerId_ = -1; pinchLastDist_ = 0.0f;
        } else {
            orbitPointerId_ = -1;
        }
    }
}

void ApexApp::onKey(int keyCode, bool down) {
    switch (keyCode) {
        case 'W': case 'w': keyW_ = down; break;
        case 'A': case 'a': keyA_ = down; break;
        case 'S': case 's': keyS_ = down; break;
        case 'D': case 'd': keyD_ = down; break;
        case 'I': case 'i': case 19: keyUp_ = down; break; // 19 = AKEYCODE_DPAD_UP
        case 'K': case 'k': case 20: keyDn_ = down; break; // 20 = AKEYCODE_DPAD_DOWN
        case ' ': keySpace_ = down; break;
        case 16:  keyShift_ = down; break;
        case 'J': case 'j':
            if (down) dispatchUIAction(nullptr, UIAction::ToggleJetMode, 0);
            break;
        case 'L': case 'l':
            if (down && jet_.active) dispatchUIAction(nullptr, UIAction::ToggleJetGear, 0);
            break;
        case 'E': case 'e':
            if (down) dispatchUIAction(nullptr, UIAction::ToggleOnFoot, 0);
            break;
        case 'P': case 'p':
            if (down) dispatchUIAction(nullptr, hudSnap_.photoMode ? UIAction::ExitPhotoMode : UIAction::OpenPhotoMode, 0);
            break;
        case 'G': case 'g':
            if (down) dispatchUIAction(nullptr, UIAction::ToggleGarage, 0);
            break;
        case 'V': case 'v':
            if (down && player_.active) dispatchUIAction(nullptr, UIAction::ToggleFirstPerson, 0);
            break;
        default: break;
    }
}

void ApexApp::updateCamera(float dt) {
    float targetFov = 54.0f * kDeg2Rad;
    Vec3 cf{std::sin(car_.yaw), 0.0f, std::cos(car_.yaw)};
    if (hudSnap_.photoMode) {
        Vec3 anchor = jet_.active ? Vec3{jet_.x, jet_.y + 1.25f, jet_.z}
                    : (player_.active ? Vec3{player_.x, player_.y + 1.15f, player_.z}
                                      : Vec3{car_.x, car_.y + 0.95f, car_.z});
        float dx = anchor.x + std::sin(orbitYaw_) * std::cos(orbitPitch_) * orbitDist_;
        float dy = anchor.y + std::sin(orbitPitch_) * orbitDist_;
        float dz = anchor.z + std::cos(orbitYaw_) * std::cos(orbitPitch_) * orbitDist_;
        float th = track_.getTerrainHeight(dx, dz);
        if (dy < th + 0.45f) dy = th + 0.45f;
        camPos_ = {expLerp(camPos_.x, dx, 10.0f, dt), expLerp(camPos_.y, dy, 10.0f, dt), expLerp(camPos_.z, dz, 10.0f, dt)};
        camTarget_ = anchor;
        targetFov = clampf(hudSnap_.photoFovDeg, 22.0f, 95.0f) * kDeg2Rad;
    } else if (hudSnap_.gameState == 0) {
        if (orbitPointerId_ < 0 && !hudSnap_.corrMode) orbitYaw_ += dt * 0.14f;
        float dx = car_.x + std::sin(orbitYaw_) * std::cos(orbitPitch_) * orbitDist_;
        float dy = car_.y + 0.85f + std::sin(orbitPitch_) * orbitDist_;
        float dz = car_.z + std::cos(orbitYaw_) * std::cos(orbitPitch_) * orbitDist_;
        camPos_ = {expLerp(camPos_.x, dx, 8.0f, dt), expLerp(camPos_.y, dy, 8.0f, dt), expLerp(camPos_.z, dz, 8.0f, dt)};
        camTarget_ = {car_.x, car_.y + 1.15f, car_.z};
    } else if (jet_.active) {
        if (hudSnap_.camMode == 2) {
            float y = jet_.yaw + orbitYaw_;
            camPos_ = {jet_.x + std::sin(y) * std::cos(orbitPitch_) * orbitDist_,
                       std::max(jet_.y + 1.2f + std::sin(orbitPitch_) * orbitDist_, track_.getTerrainHeight(jet_.x, jet_.z) + 1.0f),
                       jet_.z + std::cos(y) * std::cos(orbitPitch_) * orbitDist_};
            camTarget_ = {jet_.x, jet_.y + 1.2f, jet_.z};
            targetFov = 58.0f * kDeg2Rad;
        } else {
            camYaw_ += wrapAngle(jet_.yaw - camYaw_) * (1.0f - std::exp(-7.5f * dt));
            float machN = clampf(jet_.mach / 1.45f, 0.0f, 1.0f);
            camBack_ = expLerp(camBack_, 18.8f + machN * 5.2f + (jet_.afterburner ? 2.2f : 0.0f), 5.0f, dt);
            camH_ = expLerp(camH_, 4.6f + machN * 0.9f, 5.0f, dt);
            camSwing_ = expLerp(camSwing_, jet_.roll * -2.1f, 5.0f, dt);
            float cp = std::cos(jet_.pitch), sp = std::sin(jet_.pitch);
            float cfx = std::sin(camYaw_) * cp, cfy = sp, cfz = std::cos(camYaw_) * cp;
            float crx = std::cos(camYaw_), crz = -std::sin(camYaw_);
            camPos_ = {jet_.x - cfx * camBack_ + crx * camSwing_,
                       jet_.y - cfy * camBack_ * 0.65f + camH_,
                       jet_.z - cfz * camBack_ + crz * camSwing_};
            float th = track_.getTerrainHeight(camPos_.x, camPos_.z);
            if (camPos_.y < th + 2.0f) camPos_.y = th + 2.0f;
            camTarget_ = {jet_.x + cfx * 18.0f, jet_.y + cfy * 14.0f + 1.4f, jet_.z + cfz * 18.0f};
            targetFov = (58.0f + machN * 14.0f + (jet_.afterburner ? 6.0f : 0.0f)) * kDeg2Rad;
        }
    } else if (player_.active) {
        float pfx = std::sin(player_.yaw), pfz = std::cos(player_.yaw);
        float bob = player_.moving ? std::sin(player_.walkPhase) * (player_.sprinting ? 0.065f : 0.038f) : 0.0f;
        if (hudSnap_.camMode == 2) {
            // Free Orbit + Pinch-to-Zoom around Citlali while on-foot!
            float dist = clampf(orbitDist_, 1.5f, 12.0f);
            float y = player_.yaw + orbitYaw_;
            camPos_ = {player_.x + std::sin(y) * std::cos(orbitPitch_) * dist,
                       std::max(player_.y + 1.05f + std::sin(orbitPitch_) * dist, track_.getTerrainHeight(player_.x, player_.z) + 0.45f),
                       player_.z + std::cos(y) * std::cos(orbitPitch_) * dist};
            camTarget_ = {player_.x, player_.y + 1.02f, player_.z};
            targetFov = 52.0f * kDeg2Rad;
        } else if (player_.firstPerson) {
            camPos_ = {player_.x + pfx * 0.14f, player_.y + 1.62f + bob, player_.z + pfz * 0.14f};
            camTarget_ = {player_.x + pfx * 18.0f, player_.y + 1.56f + bob + player_.pitch * 6.0f, player_.z + pfz * 18.0f};
            targetFov = (player_.sprinting ? 68.0f : 62.0f) * kDeg2Rad;
        } else {
            camYaw_ += wrapAngle(player_.yaw - camYaw_) * (1.0f - std::exp(-10.0f * dt));
            float cfx = std::sin(camYaw_), cfz = std::cos(camYaw_);
            float back = player_.sprinting ? 4.4f : 3.9f;
            camPos_ = {player_.x - cfx * back, player_.y + 2.05f + bob * 0.5f, player_.z - cfz * back};
            float th = track_.getTerrainHeight(camPos_.x, camPos_.z);
            if (camPos_.y < th + 0.65f) camPos_.y = th + 0.65f;
            camTarget_ = {player_.x + cfx * 2.4f, player_.y + 1.30f, player_.z + cfz * 2.4f};
            targetFov = (player_.sprinting ? 62.0f : 56.0f) * kDeg2Rad;
        }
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
    float wr = customCar_ ? customCar_->wheelRadius : carMeshes_.wheelRadius;
    const auto& wp = kWeatherPresets[std::clamp(hudSnap_.weatherIdx, 0, 4)];
    float wGrip = wp.gripMul;
    if (jet_.active) {
        bool pUp = keyUp_ || hudSnap_.upPressed;
        bool pDn = keyDn_ || hudSnap_.dnPressed;
        stepJetPhysics(jet_, track_, in, pUp, pDn, gearTogglePending_, dt);
        gearTogglePending_ = false;
        hudSnap_.jetActive = true;
        hudSnap_.jetGearDown = jet_.gearDown;
        hudSnap_.jetAfterburner = jet_.afterburner;
        hudSnap_.jetOnGround = jet_.onGround;
        hudSnap_.jetSpeedKmh = jet_.speedKmh;
        hudSnap_.jetMach = jet_.mach;
        hudSnap_.jetAltAgl = jet_.altAgl;
        hudSnap_.jetThrottle = jet_.throttle;
        hudSnap_.jetPitch = jet_.pitch;
        hudSnap_.jetRoll = jet_.roll;
        VehicleInput parked{};
        parked.handbrake = true;
        stepVehiclePhysics(car_, traffic_, smoke_, track_, world_.checkpoints, tune_, parked,
                           hw, hl, ox, oz, wr, false, false, dt, finished, chimeHz,
                           wGrip, hudSnap_.barrierMode, hudSnap_.smokeDensity, wp.snowCover);
    } else if (player_.active) {
        stepOnFootPhysics(player_, car_, track_, smoke_, in, dt, hudSnap_.smokeDensity);
        VehicleInput parked{};
        parked.handbrake = true;
        stepVehiclePhysics(car_, traffic_, smoke_, track_, world_.checkpoints, tune_, parked,
                           hw, hl, ox, oz, wr, false, false, dt, finished, chimeHz,
                           wGrip, hudSnap_.barrierMode, hudSnap_.smokeDensity, wp.snowCover);
    } else {
        stepVehiclePhysics(car_, traffic_, smoke_, track_, world_.checkpoints, tune_, in,
                           hw, hl, ox, oz, wr, hudSnap_.gameState == 1, hudSnap_.timeTrial, dt, finished, chimeHz,
                           wGrip, hudSnap_.barrierMode, hudSnap_.smokeDensity, wp.snowCover);
        if (finished) hudSnap_.gameState = 2;
        if (chimeHz > 0) audio_.chime((float)chimeHz);
    }
    hudSnap_.brokenBarriers = car_.brokenBarrierCount;
    hudSnap_.offRoad = car_.offRoad;
    if (wp.lightning) {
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

void ApexApp::setPotatoForCapture(bool enabled) {
    applyPotatoPreset(enabled);
}

void ApexApp::setOnFootForCapture(bool onFoot, bool firstPerson) {
    if (onFoot) {
        hudSnap_.gameState = 1;
        jet_.active = false; hudSnap_.jetActive = false;
        enterOnFoot(player_, car_, track_);
        player_.active = true;
        player_.firstPerson = firstPerson;
        hudSnap_.onFoot = true;
        hudSnap_.firstPerson = firstPerson;
        camYaw_ = player_.yaw;
    } else {
        player_.active = false;
        hudSnap_.onFoot = false;
        camYaw_ = car_.yaw;
    }
    updateCamera(1.0f);
}

void ApexApp::setJetForCapture(bool active, bool airborne, float altM, bool afterburner) {
    if (!jet_.spawned) spawnJetAtAirport(jet_, track_);
    hudSnap_.gameState = 1;
    player_.active = false; hudSnap_.onFoot = false;
    jet_.active = active;
    hudSnap_.jetActive = active;
    hudSnap_.camMode = 0;
    if (active) {
        if (airborne) {
            float th = track_.getTerrainHeight(jet_.x, jet_.z);
            jet_.y = std::max(th + altM, altM);
            jet_.altAgl = jet_.y - th;
            jet_.onGround = false;
            jet_.gearDown = false;
            jet_.gearAnim = 0.0f;
            jet_.pitch = 0.14f;
            jet_.roll = 0.42f;
            jet_.throttle = 1.0f;
            jet_.afterburner = afterburner;
            jet_.speedMs = afterburner ? 375.0f : 230.0f;
            jet_.speedKmh = jet_.speedMs * 3.6f;
            jet_.mach = jet_.speedMs / 340.3f;
            float cp = std::cos(jet_.pitch), sp = std::sin(jet_.pitch);
            jet_.vx = std::sin(jet_.yaw) * cp * jet_.speedMs;
            jet_.vy = sp * jet_.speedMs;
            jet_.vz = std::cos(jet_.yaw) * cp * jet_.speedMs;
            jet_.flamePulse = 0.85f;
        } else {
            spawnJetAtAirport(jet_, track_);
            jet_.active = true;
        }
        hudSnap_.jetGearDown = jet_.gearDown;
        hudSnap_.jetAfterburner = jet_.afterburner;
        hudSnap_.jetOnGround = jet_.onGround;
        hudSnap_.jetSpeedKmh = jet_.speedKmh;
        hudSnap_.jetMach = jet_.mach;
        hudSnap_.jetAltAgl = jet_.altAgl;
        hudSnap_.jetThrottle = jet_.throttle;
        hudSnap_.jetPitch = jet_.pitch;
        hudSnap_.jetRoll = jet_.roll;
        camYaw_ = jet_.yaw;
    } else {
        camYaw_ = car_.yaw;
    }
    updateCamera(1.0f);
}

void ApexApp::setPhotoModeForCapture(bool on, float fovDeg, float rollDeg, int ptSamples) {
    hudSnap_.photoMode = on;
    hudSnap_.photoFovDeg = clampf(fovDeg, 22.0f, 95.0f);
    hudSnap_.photoRollDeg = clampf(rollDeg, -35.0f, 35.0f);
    hudSnap_.photoPtSamples = std::clamp(ptSamples, 1, 32);
    hudSnap_.photoHideUi = false;
    hudSnap_.paused = on;
    if (on) updateCamera(1.0f);
}

void ApexApp::triggerPhotoSnapForCapture(bool ptRender, const std::string& outPath) {
    photoOverridePath_ = outPath;
    if (ptRender) {
        photoPtPending_ = true;
        hudSnap_.photoPtRunning = true;
        hudSnap_.photoPtProgress = 0;
        photoAccumRgb_.clear();
        photoPtPrevRtMode_ = hudSnap_.rtMode;
        if (hudSnap_.ptSupported) hudSnap_.rtMode = 3;
        else if (hudSnap_.rtSupported) hudSnap_.rtMode = 1;
        else if (hudSnap_.computeSupported) hudSnap_.rtMode = 2;
    } else {
        photoSnapPending_ = true;
    }
}

void ApexApp::finishAndSavePhoto(const std::vector<uint8_t>& rgba, uint32_t w, uint32_t h,
                                   const std::string& prefix, bool forceSync) {
    if (rgba.empty() || w == 0 || h == 0) return;
    lastSavedPhotoRgba_ = rgba;
    lastSavedPhotoW_ = w;
    lastSavedPhotoH_ = h;

    photoCounter_++;
    char fname[96];
    std::snprintf(fname, sizeof(fname), "%s_%03d.png", prefix.c_str(), photoCounter_);
    std::string targetPath = photoOverridePath_;
    photoOverridePath_.clear();

    auto doEncodeAndSave = [this, rgba, w, h, fnameStr = std::string(fname), targetPath]() {
        std::vector<uint8_t> png;
        VkContext::encodeSimplePNG(rgba.data(), w, h, png);
        if (!targetPath.empty()) {
            std::ofstream ofs(targetPath, std::ios::binary | std::ios::trunc);
            if (ofs.is_open()) ofs.write(reinterpret_cast<const char*>(png.data()), (std::streamsize)png.size());
        }
        io_.saveScreenshotToGallery(fnameStr, png);
    };
    if (forceSync) {
        doEncodeAndSave();
        showToast("SAVED " + std::string(fname), 2.8f);
    } else {
        ThreadPool::global().enqueue(std::move(doEncodeAndSave));
        showToast("SAVING " + std::string(fname) + "...", 2.8f);
    }
}

bool ApexApp::exportPendingPhotoSync(const std::string& outPath) {
    if (lastSavedPhotoRgba_.empty() || lastSavedPhotoW_ == 0 || lastSavedPhotoH_ == 0) return false;
    return VkContext::writeSimplePNG(outPath, lastSavedPhotoRgba_.data(), lastSavedPhotoW_, lastSavedPhotoH_);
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
        car_.boosting = false; car_.backfire = 0.0f; car_.prevBoost = false;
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

static float haltonSeq(int index, int base) {
    float f = 1.0f, r = 0.0f;
    while (index > 0) {
        f /= (float)base;
        r += f * (float)(index % base);
        index /= base;
    }
    return r;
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

void ApexApp::flushPendingPhoto(VkContext& vk, bool waitFence) {
    if (!photoCopyInFlight_) return;
    if (waitFence && photoCopySlot_ < VkContext::kMaxFramesInFlight && vk.inFlightFences[photoCopySlot_]) {
        VkResult wr = vkWaitForFences(vk.device, 1, &vk.inFlightFences[photoCopySlot_], VK_TRUE, 5000000000ull);
        if (wr != VK_SUCCESS) {
            APEX_LOGW("flushPendingPhoto: fence wait returned %d", (int)wr);
            return;
        }
    }
    const bool isPt = photoCopyIsPt_;
    photoCopyInFlight_ = false;
    std::vector<uint8_t> rgba;
    uint32_t pw = 0, ph = 0;
    if (!renderer_.readPhotoReadbackBuffer(rgba, pw, ph) || pw == 0 || ph == 0) {
        photoSnapPending_ = false;
        photoPtPending_ = false;
        hudSnap_.photoPtRunning = false;
        showToast("PHOTO CAPTURE FAILED");
        return;
    }
    bool forceSync = !photoOverridePath_.empty();
    if (!isPt && photoSnapPending_) {
        photoSnapPending_ = false;
        finishAndSavePhoto(rgba, pw, ph, "APEX_SNAP", forceSync);
    } else if (isPt && photoPtPending_) {
        const size_t rgbN = (size_t)pw * ph * 3;
        if (photoAccumRgb_.size() != rgbN || photoAccumW_ != pw || photoAccumH_ != ph) {
            photoAccumRgb_.assign(rgbN, 0.0f);
            photoAccumW_ = pw;
            photoAccumH_ = ph;
            hudSnap_.photoPtProgress = 0;
        }
        for (size_t i = 0, p = 0; i < (size_t)pw * ph; ++i, p += 3) {
            float lr = std::pow(rgba[i*4+0] * (1.0f / 255.0f), 2.2f);
            float lg = std::pow(rgba[i*4+1] * (1.0f / 255.0f), 2.2f);
            float lb = std::pow(rgba[i*4+2] * (1.0f / 255.0f), 2.2f);
            photoAccumRgb_[p+0] += std::isfinite(lr) ? lr : 0.0f;
            photoAccumRgb_[p+1] += std::isfinite(lg) ? lg : 0.0f;
            photoAccumRgb_[p+2] += std::isfinite(lb) ? lb : 0.0f;
        }
        hudSnap_.photoPtProgress++;
        if (hudSnap_.photoPtProgress >= hudSnap_.photoPtSamples) {
            float invN = 1.0f / (float)std::max(1, hudSnap_.photoPtProgress);
            std::vector<uint8_t> outRgba((size_t)pw * ph * 4, 255);
            for (size_t i = 0, p = 0; i < (size_t)pw * ph; ++i, p += 3) {
                float r = std::max(0.0f, photoAccumRgb_[p+0] * invN);
                float g = std::max(0.0f, photoAccumRgb_[p+1] * invN);
                float b = std::max(0.0f, photoAccumRgb_[p+2] * invN);
                outRgba[i*4+0] = (uint8_t)std::clamp((int)std::lround(std::pow(r, 1.0f / 2.2f) * 255.0f), 0, 255);
                outRgba[i*4+1] = (uint8_t)std::clamp((int)std::lround(std::pow(g, 1.0f / 2.2f) * 255.0f), 0, 255);
                outRgba[i*4+2] = (uint8_t)std::clamp((int)std::lround(std::pow(b, 1.0f / 2.2f) * 255.0f), 0, 255);
                outRgba[i*4+3] = 255;
            }
            photoPtPending_ = false;
            hudSnap_.photoPtRunning = false;
            hudSnap_.rtMode = photoPtPrevRtMode_;
            photoAccumRgb_.clear();
            finishAndSavePhoto(outRgba, pw, ph, "APEX_PT", forceSync);
        }
    }
}

uint64_t ApexApp::tickAndRender(VkContext& vk, float rawDt, uint32_t swapImgIdx) {
    const auto _cpuT0 = std::chrono::steady_clock::now();
    if (photoCopyInFlight_) flushPendingPhoto(vk, true);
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

    // Consume async ThreadPool-parsed custom 3D model (FBX/GLB/glTF/OBJ/STL) & custom Vulkan driver events
    {
        bool gotModel = false, gotDrv = false;
        std::string mName, mErr, dId;
        std::optional<RawModel> parsed;
        {
            std::lock_guard<std::mutex> lk(modelMtx_);
            if (hasPendingParsedModel_) {
                gotModel = true;
                mName = pendingModelName_;
                mErr = pendingModelErr_;
                parsed = std::move(pendingParsedModel_);
                pendingParsedModel_.reset();
                hasPendingParsedModel_ = false;
            }
            if (hasPendingDriver_) {
                gotDrv = true;
                dId = pendingDriverId_;
                pendingDriverId_.clear();
                hasPendingDriver_ = false;
            }
        }
        if (gotModel) {
            if (parsed) {
                rawModel_ = std::move(*parsed);
                fit_ = FitOptions{};
                bool restored = loadModelFix(mName);
                rebuildCustomCar(vk);
                showToast(restored ? "LOADED (SAVED FIX RESTORED)" : "CUSTOM 3D CAR LOADED");
            } else {
                showToast(mErr.empty() ? "MODEL IMPORT FAILED" : mErr, 3.0f);
            }
        }
        if (gotDrv) {
            syncDriversToHud(&vk);
            showToast(dId.empty() ? "DRIVER IMPORTED" : "DRIVER INSTALLED * RESTART APP", 3.2f);
        }
    }
    if (pendingRebuild_ && rawModel_) rebuildCustomCar(vk);
    if (exportVkPending_) {
        exportVkPending_ = false;
        std::string js = vk.exportVulkanProfileJson();
        // Save BOTH .txt and .json straight into /sdcard/Download/ (plus external files fallback, ZERO copy-paste!)
        {
            auto tryWrite = [&](const std::string& path) -> bool {
                std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
                if (!ofs.is_open()) return false;
                ofs.write(js.data(), (std::streamsize)js.size());
                return ofs.good();
            };
            bool savedSd = tryWrite("/sdcard/Download/apex_vk_profile.txt") && tryWrite("/sdcard/Download/apex_vk_profile.json");
            if (!savedSd) {
                // Use Android MediaStore.Downloads bridge in ApexActivity (works on Android 10-16 without storage perm!)
                platformSaveToDownloads("apex_vk_profile.txt", js);
                platformSaveToDownloads("apex_vk_profile.json", js);
            }
        }
        std::string outPath = io_.filesDir + "/vulkan_gpuinfo.json";
        io_.writeTextFile(outPath, js);
        io_.copyText(js);
        hudSnap_.vkCapsLine = vk.driverCapSummary();
        showToast("VK JSON COPIED & SAVED", 3.0f);
    }
    if (charSwitchPending_) {
        charSwitchPending_ = false;
        const char* cid = kCharIds[std::clamp(hudSnap_.charIdx, 0, kCharCount - 1)];
        vkDeviceWaitIdle(vk.device);
        loadToonCharacterMesh(vk, &io_, cid, carMeshes_, false);
        loadToonCharacterTextures(vk, &io_, cid, tex_);
        renderer_.refreshTextures(vk, tex_, world_);
    }
    if (texRefreshPending_) {
        vk.texCodecPref = std::clamp(hudSnap_.texCodecPref, 0, 4);
        vkDeviceWaitIdle(vk.device);
        tex_.destroy(vk);
        tex_ = buildProceduralTextures(vk, hudSnap_.potatoMode, &io_);
        tex_.lightmapTex = bakeWorldLightmap(vk, track_, hudSnap_.potatoMode);
        renderer_.refreshTextures(vk, tex_, world_);
        hudSnap_.texCodecPrefLabel = vk.texCodecPrefLabel();
        hudSnap_.texFormatLabel = vk.texFormatLabel();
        hudSnap_.astcActive = vk.astcLdrSupported;
        texRefreshPending_ = false;
        showToast("TEX: " + hudSnap_.texCodecPrefLabel + " (" + hudSnap_.texFormatLabel + ")");
    }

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
    hudSnap_.upPressed = hudSnap_.dnPressed = false;
    for (const auto& kv : activeTouchBtns_) {
        if (kv.second == 1) hudSnap_.leftPressed = true;
        else if (kv.second == 2) hudSnap_.rightPressed = true;
        else if (kv.second == 3) hudSnap_.brkPressed = true;
        else if (kv.second == 4) hudSnap_.nosPressed = true;
        else if (kv.second == 5) hudSnap_.gasPressed = true;
        else if (kv.second == 6) hudSnap_.dnPressed = true;
        else if (kv.second == 7) hudSnap_.upPressed = true;
    }

    if (!hudSnap_.paused) {
        VehicleInput in;
        in.gas = (keyW_ || hudSnap_.gasPressed) ? 1.0f : 0.0f;
        in.brk = (keyS_ || hudSnap_.brkPressed) ? 1.0f : 0.0f;
        in.left = (keyA_ || hudSnap_.leftPressed) ? 1.0f : 0.0f;
        in.right = (keyD_ || hudSnap_.rightPressed) ? 1.0f : 0.0f;
        in.handbrake = keySpace_;
        in.boost = (keyShift_ || hudSnap_.nosPressed);
        in.joyX = hudSnap_.joyX; in.joyY = hudSnap_.joyY;
        in.camYaw = std::atan2(camTarget_.x - camPos_.x, camTarget_.z - camPos_.z);
        audio_.setVolumes(hudSnap_.sfxVol, hudSnap_.bgmVol);
        stepSimOnly(dt, in);
        const auto& wp = kWeatherPresets[std::clamp(hudSnap_.weatherIdx, 0, 4)];
        float rainAmb = wp.rainMode == 2 ? 1.0f : (wp.rainMode == 1 ? 0.58f : 0.0f);
        if (jet_.active) {
            float jetRpm = 2200.0f + jet_.throttle * 4800.0f + (jet_.afterburner ? 1600.0f : 0.0f);
            float jetSpdFake = clampf(jet_.speedKmh * 0.28f, 0.0f, 320.0f);
            audio_.update(jetRpm, jetSpdFake, clampf(jet_.throttle, 0.1f, 1.0f), 0.0f,
                          hudSnap_.gameState == 1, 1.45f, jet_.afterburner ? 0.35f : 0.0f, rainAmb);
        } else {
            float baseSplash = car_.inWater ? clampf(car_.waterDepth * 3.8f * (0.28f + car_.speed / 110.0f), 0.0f, 1.0f) : 0.0f;
            float wetHiss = (!car_.inWater && (car_.wetness > 0.12f || wp.roadWetness > 0.3f))
                          ? std::max(car_.wetness, wp.roadWetness * 0.65f) * clampf(car_.speed / 180.0f, 0.0f, 0.28f) : 0.0f;
            float splashSfx = clampf(baseSplash + car_.entrySplash * 0.55f + wetHiss, 0.0f, 1.0f);
            audio_.update(car_.rpm, player_.active ? 0.0f : car_.speed,
                          player_.active ? 0.0f : (in.gas > 0 ? in.gas : (in.brk > 0 && car_.vForward < -0.4f ? 0.5f : 0.0f)),
                          car_.slip, hudSnap_.gameState == 1 && !player_.active, tune_.enginePitch, splashSfx, rainAmb);
        }
    } else if (hudSnap_.photoMode) {
        updateCamera(dt);
    }

    net_.tick(dt, car_, hudSnap_.paintIdx, playerName_);
    if (hudSnap_.gameState == 1 && !player_.active && !jet_.active && !hudSnap_.paused) {
        net_.resolveLocalPeerCollisions(car_, dt);
    }
    syncNetToHud();

    recordWallFrame(true);
    if (toastTimer_ > 0.0f) {
        toastTimer_ -= dt;
        hudSnap_.toastAlpha = clampf(toastTimer_ * 2.0f, 0.0f, 1.0f);
    } else hudSnap_.toastAlpha = 0.0f;

    if (!jet_.active || jet_.altAgl < 65.0f) {
        Vec3 grassAnchor = jet_.active ? Vec3{jet_.x, jet_.y, jet_.z}
                         : (player_.active ? Vec3{player_.x, player_.y, player_.z} : Vec3{car_.x, car_.y, car_.z});
        forest_.updateGrassRing(vk, track_, grassAnchor.x, grassAnchor.z, hudSnap_.quality, timeSec_ * 1000.0);
    }
    // PER_FRAME_GPS_AND_GPU_MS: Update live GPU ms profiler + honest open-world GPS every frame!
    hudSnap_.gpuTiming = renderer_.gpuTimingSummary();
    hudSnap_.cpuMs = cpuFrameMs_;
    hudSnap_.waitMs = waitFrameMs_;
    hudSnap_.presMs = presFrameMs_;
    hudSnap_.radarX = player_.active ? player_.x : car_.x;
    hudSnap_.radarZ = player_.active ? player_.z : car_.z;
    hudSnap_.radarYaw = std::atan2(camTarget_.x - camPos_.x, camTarget_.z - camPos_.z);
    hudSnap_.navScrVis = false;
    if (hudSnap_.navIdx >= 0 && hudSnap_.navIdx < kShowcaseCount) {
        float dstS = kShowcaseSpots[hudSnap_.navIdx].sPos;
        TrackSample dstSp = track_.sampleAtS(dstS);
        TrackQuery pq = track_.queryNearest(hudSnap_.radarX, hudSnap_.radarZ);
        float curS = pq.sample.s;
        float fwdD = std::fmod(dstS - curS + track_.totalLen, track_.totalLen);
        float revD = track_.totalLen - fwdD;
        bool goFwd = (fwdD <= revD);
        float routeD = goFwd ? fwdD : revD;
        float straightD = std::hypot(dstSp.pos.x - hudSnap_.radarX, dstSp.pos.z - hudSnap_.radarZ);
        bool offMainLoop = (pq.dist > kRoadHalfW + 22.0f);
        hudSnap_.navDestX = dstSp.pos.x;
        hudSnap_.navDestZ = dstSp.pos.z;
        hudSnap_.navDestS = dstS;
        hudSnap_.navPlayerS = curS;
        hudSnap_.navDir = goFwd ? 1 : -1;
        hudSnap_.navDistM = offMainLoop ? straightD : routeD;
        if (straightD < 30.0f) {
            showToast(std::string("ARRIVED AT ") + kShowcaseSpots[hudSnap_.navIdx].name + "!", 3.2f);
            hudSnap_.navIdx = -1;
        } else if (offMainLoop) {
            float goalYaw = std::atan2(dstSp.pos.x - hudSnap_.radarX, dstSp.pos.z - hudSnap_.radarZ);
            float dAng = goalYaw - hudSnap_.radarYaw;
            while (dAng >  3.14159265f) dAng -= 6.28318530f;
            while (dAng < -3.14159265f) dAng += 6.28318530f;
            if (std::fabs(dAng) > 1.25f) hudSnap_.navTurn = (dAng > 0.0f) ? -2 : 2;
            else if (std::fabs(dAng) > 0.35f) hudSnap_.navTurn = (dAng > 0.0f) ? -1 : 1;
            else hudSnap_.navTurn = 0;
        } else {
            float lookS = std::fmod(curS + (goFwd ? 48.0f : -48.0f) + track_.totalLen, track_.totalLen);
            TrackSample aSp = track_.sampleAtS(lookS);
            Vec3 t0 = pq.sample.tan * (goFwd ? 1.0f : -1.0f);
            Vec3 t1 = aSp.tan * (goFwd ? 1.0f : -1.0f);
            float crossY = t0.z * t1.x - t0.x * t1.z;
            if (std::fabs(crossY) > 0.44f) hudSnap_.navTurn = (crossY > 0.0f) ? 2 : -2;
            else if (std::fabs(crossY) > 0.17f) hudSnap_.navTurn = (crossY > 0.0f) ? 1 : -1;
            else hudSnap_.navTurn = 0;
        }
    }
    hud_.build((float)vk.swapExtent.width, (float)vk.swapExtent.height, hudSnap_, car_, track_, traffic_, fit_, tune_, hudSnap_.resScale);
    hud_.upload(vk);

    const bool wantPhotoCap = photoSnapPending_ || photoPtPending_;
    RenderState rs;
    rs.todIdx = hudSnap_.todIdx;
    rs.weatherIdx = hudSnap_.weatherIdx;
    rs.paintIdx = hudSnap_.paintIdx;
    rs.quality = hudSnap_.quality;
    rs.aoOn = hudSnap_.aoOn;
    rs.cloudsOn = hudSnap_.cloudsOn;
    rs.shadowOn = hudSnap_.shadowOn;
    rs.bloomOn = hudSnap_.bloomOn;
    rs.volFogOn = hudSnap_.volFogOn;
    rs.waterReflOn = hudSnap_.waterReflOn;
    rs.potatoMode = hudSnap_.potatoMode && !photoPtPending_;
    rs.motionBlur = hudSnap_.photoMode ? 0.0f : hudSnap_.motionBlur;
    rs.clearcoatBoost = hudSnap_.clearcoatBoost;
    rs.waterDetail = hudSnap_.waterDetail;
    rs.drawDistScale = hudSnap_.drawDistScale;
    rs.grassDensity = hudSnap_.grassDensity;
    rs.smokeDensity = hudSnap_.smokeDensity;
    rs.bloomStrength = hudSnap_.bloomStrength;
    rs.exposureMul = hudSnap_.exposureMul;
    rs.rtOn = hudSnap_.rtMode > 0;
    rs.rtMode = hudSnap_.rtMode;
    rs.ssrOn = hudSnap_.ssrOn;
    rs.upMode = hudSnap_.upMode;
    rs.resScale = hudSnap_.resScale;
    rs.drsOn = hudSnap_.drsOn;
    rs.fgMult = wantPhotoCap ? 1 : hudSnap_.fgMult;
    rs.frameGenOn = (!wantPhotoCap && hudSnap_.fgMult >= 2);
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
    rs.train = evaluateAlpineTrain(track_, rs.timeSec);
    rs.hasTrain = true;
    hudSnap_.trainX = rs.train.headPos.x;
    hudSnap_.trainZ = rs.train.headPos.z;
    rs.camFov = camFov_;
    rs.camPos = camPos_;
    rs.camTarget = camTarget_;
    rs.camRoll = hudSnap_.photoMode ? hudSnap_.photoRollDeg * kDeg2Rad
                                    : (jet_.active && hudSnap_.camMode == 0 ? jet_.roll * 0.22f : 0.0f);
    rs.player = player_.active ? &player_ : nullptr;
    rs.jet = jet_.spawned ? &jet_ : nullptr;
    rs.captureToPhoto = wantPhotoCap;
    if (photoPtPending_) {
        int sIdx = hudSnap_.photoPtProgress + 1;
        float ow = (float)std::max(1u, renderer_.lastSwapW());
        float oh = (float)std::max(1u, renderer_.lastSwapH());
        rs.photoJitNdc = {(haltonSeq(sIdx, 2) - 0.5f) * 2.0f / ow, (haltonSeq(sIdx, 3) - 0.5f) * 2.0f / oh};
    }

    renderer_.renderFrame(vk, swapImgIdx, rs, car_, fit_, customCar_ ? &(*customCar_) : nullptr,
                          traffic_, smoke_, world_, forest_, carMeshes_, jetMeshes_, tex_, hud_, &net_.peers());
    { float _cMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - _cpuT0).count(); cpuFrameMs_ = cpuFrameMs_ * 0.85f + _cMs * 0.15f; }
    hudSnap_.renderW = renderer_.renderW();
    hudSnap_.renderH = renderer_.renderH();

    if (wantPhotoCap) {
        // Defer readback until AFTER vk.endFrame() submits this command buffer & GPU signals its fence!
        photoCopyInFlight_ = true;
        photoCopyIsPt_ = photoPtPending_;
        photoCopySlot_ = vk.frameIdx;
    }

    heldQueue_.clear();
    uint64_t desiredPresentNs = 0;
    nextHeldPresentNs_ = 0;
    if (!wantPhotoCap && hudSnap_.fgMult >= 2 && renderer_.fgReady() && !hudSnap_.paused) {
        int activeMult = (hudSnap_.fgMult >= 3 && renderer_.mfgCapable()) ? std::clamp(hudSnap_.fgMult, 2, 4) : 2;
        int numInterps = activeMult - 1;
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
