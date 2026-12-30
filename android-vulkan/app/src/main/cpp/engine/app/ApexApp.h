#pragma once
#include "../platform/Platform.h"
#include "../vk/VkContext.h"
#include "../assets/ProceduralTextures.h"
#include "../assets/ModelImporter.h"
#include "../scene/Track.h"
#include "../scene/Forest.h"
#include "../scene/VehicleMeshes.h"
#include "../scene/JetMeshes.h"
#include "../physics/VehiclePhysics.h"
#include "../physics/SpringClothPhysics.h"
#include "../physics/JetPhysics.h"
#include "../audio/AudioEngine.h"
#include "../ui/HudRenderer.h"
#include "../renderer/ApexRenderer.h"
#include "../net/NetSession.h"
#include <unordered_map>
#include <optional>
#include <mutex>
#include <chrono>

namespace apex {

class ApexApp {
public:
    bool init(const PlatformIO& io, VkContext& vk, bool enableAudio = true);
    void shutdown(VkContext& vk);
    void onResize(VkContext& vk, uint32_t w, uint32_t h);
    uint64_t tickAndRender(VkContext& vk, float dt, uint32_t swapImgIdx);
    void flushPendingPhoto(VkContext& vk, bool waitFence = true);
    void setFrameSyncMs(float wMs, float pMs) { waitFrameMs_ = waitFrameMs_ * 0.85f + wMs * 0.15f; presFrameMs_ = presFrameMs_ * 0.85f + pMs * 0.15f; }
    bool wantsGeneratedPresent() const { return !heldQueue_.empty() && hudSnap_.fgMult >= 2 && renderer_.fgReady() && !hudSnap_.paused; }
    uint64_t renderHeldFrame(VkContext& vk, float dt, uint32_t swapImgIdx);
    bool dumpFgMidForTest(VkContext& vk, uint32_t swapImgIdx, int midIdx = 0) { return renderer_.copyFgMidToSwapchain(vk, swapImgIdx, midIdx, hud_); }

    void onPointerDown(int32_t pointerId, float x, float y);
    void onPointerMove(int32_t pointerId, float x, float y);
    void onPointerUp(int32_t pointerId, float x, float y);
    void onKey(int keyCode, bool down); // ASCII/simple codes or AKEYCODE
    void onModelPicked(const std::string& fileName, std::vector<uint8_t> bytes);
    void onDriverImported(const std::string& driverId);
    void onP2pConnected(const std::string& ip, bool isGroupOwner);
    void onP2pStatus(const std::string& msg);

    // Public helpers for headless verification tests
    bool loadCustomModelBytes(VkContext& vk, const std::string& name, const uint8_t* data, size_t size, std::string& err);
    void applyAction(VkContext& vk, UIAction act, int param = 0);
    void setStateForCapture(int gameState, int todIdx, bool corrMode, bool garageOpen, float sOffset, float orbitYaw, float orbitPitch, float orbitDist);
    void setWeatherForCapture(int weatherIdx, float lightningFlash = 0.0f);
    void setGradeForCapture(int gradeMode, bool vxgiOn);
    void setGarageTabForCapture(int tabIdx) { hudSnap_.garageTab = std::clamp(tabIdx, 0, 3); }
    void setPotatoForCapture(bool enabled);
    void setOnFootForCapture(bool onFoot, bool firstPerson = false);
    void setJetForCapture(bool active, bool airborne = false, float altM = 120.0f, bool afterburner = false);
    void setPhotoModeForCapture(bool on, float fovDeg = 50.0f, float rollDeg = 0.0f, int ptSamples = 8);
    void triggerPhotoSnapForCapture(bool ptRender, const std::string& outPath);
    bool exportPendingPhotoSync(const std::string& outPath);
    void stepSimOnly(float dt, const VehicleInput& input);

    const CarState& car() const { return car_; }
    CarState& carMut() { return car_; }
    const PlayerState& player() const { return player_; }
    const JetState& jet() const { return jet_; }
    JetState& jetMut() { return jet_; }
    const TrackData& track() const { return track_; }
    const HudSnapshot& hudState() const { return hudSnap_; }
    const ApexRenderer& renderer() const { return renderer_; }
    const std::vector<SmokePuff>& smoke() const { return smoke_; }
    FitOptions& fitOptions() { return fit_; }
    TuningParams& tuning() { return tune_; }
    NetSession& netSession() { return net_; }

private:
    void showToast(const std::string& msg, float dur = 2.0f);
    void rebuildCustomCar(VkContext& vk);
    void saveTuning();
    void loadTuning();
    void saveGfxSettings();
    void loadGfxSettings();
    void saveModelFix();
    bool loadModelFix(const std::string& name);
    void syncDriversToHud(const VkContext* vkOpt = nullptr);
    void updateCamera(float dt);
    void dispatchUIAction(VkContext* vkOpt, UIAction act, int param);
    void syncNetToHud();
    void recordWallFrame(bool isRealFrame);
    void syncVrrHint(VkContext* vkOpt);
    void applyPotatoPreset(bool on);
    void finishAndSavePhoto(const std::vector<uint8_t>& rgba, uint32_t w, uint32_t h, const std::string& prefix, bool forceSync = false);

    PlatformIO io_;
    TextureSet tex_;
    TrackData track_;
    WorldMeshes world_;
    ForestMeshes forest_;
    CarMeshes carMeshes_;
    JetMeshes jetMeshes_;
    HudRenderer hud_;
    ApexRenderer renderer_;
    AudioEngine audio_;
    NetSession net_;
    std::string playerName_ = "APEX";
    std::mutex netMtx_;
    std::string pendingP2pIp_;
    bool pendingP2pHost_ = false;
    bool hasPendingP2p_ = false;
    std::string pendingP2pStatus_;
    bool hasPendingP2pStatus_ = false;
    bool multicastHeld_ = false;

    std::vector<TrafficCar> traffic_;
    std::vector<SmokePuff> smoke_;
    CarState car_;
    PlayerState player_;
    JetState jet_;
    HudSnapshot hudSnap_;
    FitOptions fit_;
    TuningParams tune_ = kPresetStock;

    std::optional<RawModel> rawModel_;
    std::optional<AdaptedCar> customCar_;
    bool pendingRebuild_ = false;
    bool texRefreshPending_ = false;
    bool charSwitchPending_ = false;
    int pendingTexCodecPref_ = 0;
    std::mutex modelMtx_;
    bool hasPendingParsedModel_ = false;
    std::string pendingModelErr_;
    std::optional<RawModel> pendingParsedModel_;
    std::string pendingModelName_;
    std::string pendingDriverId_;
    bool hasPendingDriver_ = false;

    // Photo Mode / Multi-Sample PT Screenshot state
    bool photoSnapPending_ = false;
    bool photoPtPending_ = false;
    bool photoCopyInFlight_ = false;
    bool photoCopyIsPt_ = false;
    uint32_t photoCopySlot_ = 0;
    int photoPtPrevRtMode_ = 1;
    std::string photoOverridePath_;
    std::vector<float> photoAccumRgb_;
    uint32_t photoAccumW_ = 0, photoAccumH_ = 0;
    std::vector<uint8_t> lastSavedPhotoRgba_;
    uint32_t lastSavedPhotoW_ = 0, lastSavedPhotoH_ = 0;
    int photoCounter_ = 0;

    // Camera state (zero-lag car-relative chase cam!)
    Vec3 camPos_{0,16,500}, camTarget_{0,15,495};
    float camYaw_ = 0.0f, camBack_ = 6.2f, camH_ = 2.15f, camSwing_ = 0.0f, camFov_ = 54.0f * kDeg2Rad;
    float orbitYaw_ = 2.32f, orbitPitch_ = 0.16f, orbitDist_ = 7.4f;

    // Input state with true multi-touch pointer ID tracking
    std::unordered_map<int32_t, int> activeTouchBtns_; // pointerId -> touch code (1=L,2=R,3=BRK,4=NOS,5=GAS,6=DN,7=UP)
    std::unordered_map<int32_t, UISliderState*> activeSliders_;
    int32_t orbitPointerId_ = -1;
    float orbitLastX_ = 0, orbitLastY_ = 0;
    int32_t pinchPointerId_ = -1;
    float pinchLastX_ = 0, pinchLastY_ = 0, pinchLastDist_ = 0.0f;
    int32_t joyPointerId_ = -1;
    int32_t profPointerId_ = -1;
    float profDragOffX_ = 0.0f, profDragOffY_ = 0.0f;
    float cpuFrameMs_ = 0.0f;
    float waitFrameMs_ = 0.0f;
    float presFrameMs_ = 0.0f;
    bool exportVkPending_ = false;
    SpringClothSolver charSpring_;
    bool keyW_ = false, keyA_ = false, keyS_ = false, keyD_ = false, keySpace_ = false, keyShift_ = false;
    bool keyUp_ = false, keyDn_ = false, gearTogglePending_ = false;

    float timeSec_ = 0.0f, toastTimer_ = 0.0f;
    float lightningTimer_ = 4.5f, lightningFlash_ = 0.0f;
    float appliedResScale_ = 1.0f;
    float drsTimer_ = 0.0f;
    // Unclamped wall-clock FPS & MFG 2x/3x/4x even-spaced present queue
    std::chrono::steady_clock::time_point lastWallTick_{};
    bool hasWallTick_ = false;
    double wallAccSec_ = 0.0;
    uint32_t presentCount_ = 0, realCount_ = 0;
    float lastRealDt_ = 0.016f;
    uint64_t lastRealFrameNs_ = 16666666ull;
    uint64_t heldStepNs_ = 8333333ull;
    uint64_t nextHeldPresentNs_ = 0;
    std::vector<int> heldQueue_;
    bool qualityDirty_ = false;
    bool upscalerDirty_ = false;
    bool resizeDirty_ = false;
    uint32_t pendingW_ = 1280, pendingH_ = 720;
};

} // namespace apex
