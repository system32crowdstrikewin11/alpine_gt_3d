#pragma once
#include "../vk/VkContext.h"
#include "../scene/Track.h"
#include "../physics/VehiclePhysics.h"
#include "../assets/ModelImporter.h"
#include <vector>
#include <string>

namespace apex {

struct UIVertex {
    float x, y, u, v;
    float r, g, b, a;
    float mode, rad, w, h;
    float e0, e1, e2, e3;
};
static_assert(sizeof(UIVertex) == 64, "UIVertex must be 64 bytes matching ui.vert");

enum class UIAction {
    None, StartRace, StartCruise, Menu, TogglePause, ToggleAO, CycleCam, CycleTod,
    ToggleClouds, ToggleSfx, ToggleBgm, ToggleGarage, CloseGarage, Respawn,
    SelectPaint, SelectQual, PickModel, ToggleCorrMode, Flip180, YawM90, YawP90,
    PitchP90, RollP90, AutoGround, ResetAlign, RestoreStock,
    PresetStock, PresetDrift, PresetHyper, PresetRally, PresetCruiser,
    TabModel, TabTune, ToggleInvSpin, ToggleSwapSteer, CycleWheelMode, ToggleSwatchPaint,
    RetryRace, FreeCruise, ToggleRT, ToggleSSR, CycleUpscaler, CycleResScale, ToggleFG,
    CycleWeather, CycleLocation, ToggleHalfResAoRefl, ToggleVrs, ToggleVrr, ToggleDrs,
    CycleGrade, ToggleVxgi, TabMulti, OpenMulti,
    HostLan, ScanLan, JoinLanRoom, HostP2p, JoinP2pClip, StartWifiDirect, NetDisconnect,
    // v1.8.0 actions
    SelectPotato, SelectLowQual, TabGfx, ToggleShadow, ToggleBloom, ToggleVolFog, ToggleWaterRefl,
    CycleBarrierMode, ResetBarriers, ResetGfxDefaults,
    PickDriver, ActivateDriver, RemoveDriver, UseSystemDriver,
    ToggleOnFoot, ToggleFirstPerson,
    OpenPhotoMode, ExitPhotoMode, PhotoSnapPng, PhotoStartPt, PhotoCyclePtSamples, PhotoToggleHideUi,
    // v1.9.0 actions
    ToggleJetMode, ToggleJetGear, CycleTexCodec, CycleCharacter, CycleTraffic, ExportVkInfo, CycleNav, ToggleFullMap, ToggleProfiler, SelectNavSpot
};

struct UIJoyRect { float cx = 0, cy = 0, rad = 0; bool active = false; };

struct UIHitRect {
    float x, y, w, h;
    UIAction action;
    int param = 0;
};

struct UISliderState {
    float x, y, w, h;
    float minV, maxV;
    float* target;
    bool triggersRebuild;
};

struct NetRoomView {
    std::string name;
    std::string ip;
    int players = 1;
};

struct NetPeerView {
    std::string name;
    float x = 0.0f, z = 0.0f;
    bool boosting = false;
    int lap = 1;
};

struct DriverEntryView {
    std::string id;
    std::string name;
    std::string vendor;
    bool active = false;
};

struct HudSnapshot {
    int gameState = 0; // 0 title, 1 racing, 2 finished
    bool timeTrial = true;
    int todIdx = 0;
    int weatherIdx = 0; // 0=CLEAR, 1=RAIN, 2=STORM, 3=FOG, 4=SNOW
    int locIdx = 0;     // 0=START, 1=PLAZA, 2=FORD, 3=JUNGLE, 4=AIRPORT, 5=GALLERY, 6=CITY, 7=OVERLOOK
    int paintIdx = 0;
    int quality = 1;
    bool potatoMode = false;
    int camMode = 0;
    bool aoOn = true;
    bool cloudsOn = true;
    bool shadowOn = true;
    bool bloomOn = true;
    bool volFogOn = true;
    bool waterReflOn = true;
    int barrierMode = 0; // 0=BREAK, 1=SOLID, 2=OFF
    int brokenBarriers = 0;
    bool offRoad = false;
    float motionBlur = 0.62f;
    float clearcoatBoost = 1.0f;
    float waterDetail = 1.0f;
    float drawDistScale = 1.0f;
    float grassDensity = 1.0f;
    float smokeDensity = 1.0f;
    float bloomStrength = 1.0f;
    float exposureMul = 1.0f;
    bool rtSupported = false;
    bool ptSupported = false;
    bool computeSupported = false;
    bool fsr3Supported = false;
    bool sgsr2Supported = false;
    bool fgCapable = false;
    bool mfgCapable = false;
    bool rtOn = true;
    int rtMode = 1;      // 0=OFF, 1=HW, 2=CS pure world-space, 3=2-Bounce Temporal Hybrid PT
    bool ssrOn = true;
    int upMode = 0;      // 0=OFF, 1=FSR3.1.4, 2=SGSR2
    float resScale = 1.0f;
    bool drsOn = false;
    uint32_t renderW = 1280, renderH = 720, outW = 1280, outH = 720;
    uint32_t aoW = 640, aoH = 360, reflW = 640, reflH = 360;
    int fgMult = 1;      // 1=OFF, 2=2x, 3=3x, 4=4x
    bool frameGenOn = false;
    bool halfResAoRefl = true; // Optional, enabled by default!
    bool vrsSupported = false;
    bool vrsOn = false;        // Optional
    bool vrrTimingSupported = false;
    bool vrrOn = false;        // Optional
    int gradeMode = 0;         // 0=CINEMA, 1=VIVID, 2=NOIR, 3=CLEAN
    bool vxgiReady = false;
    bool vxgiOn = false;
    bool astcActive = false;
    std::string texFormatLabel = "RGBA8";
    int texCodecPref = 0;
    std::string texCodecPrefLabel = "AUTO";
    bool paused = false;
    bool sfxMuted = false;
    bool bgmMuted = false;
    bool garageOpen = false;
    int garageTab = 0; // 0=MODEL, 1=TUNE, 2=GFX/DRV, 3=MULTI
    bool corrMode = false;
    bool onFoot = false;
    bool firstPerson = false;
    int charIdx = 0;
    bool jetActive = false;
    bool jetGearDown = true;
    bool jetAfterburner = false;
    bool jetOnGround = true;
    float jetSpeedKmh = 0.0f;
    float jetMach = 0.0f;
    float jetAltAgl = 0.0f;
    float jetThrottle = 0.0f;
    float jetPitch = 0.0f;
    float jetRoll = 0.0f;
    bool upPressed = false, dnPressed = false;
    bool photoMode = false;
    bool photoHideUi = false;
    float photoFovDeg = 50.0f;
    float photoRollDeg = 0.0f;
    int photoPtSamples = 8;
    bool photoPtRunning = false;
    int photoPtProgress = 0;
    float fps = 60.0f;
    float baseFps = 60.0f;
    std::string toast;
    float toastAlpha = 0.0f;
    std::string modelName = "STOCK APEX GT";
    uint32_t modelTris = 0;
    int modelWheels = 4;
    Vec3 modelDims{2.0f, 1.2f, 4.6f};
    std::string activeDriverStatus = "SYSTEM VULKAN";
    bool customDriverActive = false;
    std::vector<DriverEntryView> installedDrivers;
    bool leftPressed = false, rightPressed = false, brkPressed = false, nosPressed = false, gasPressed = false;
    float joyX = 0.0f, joyY = 0.0f;
    float radarX = 0.0f, radarZ = 0.0f, radarYaw = 0.0f;
    float trainX = 0.0f, trainZ = 0.0f;
    // GPS Navigation System state
    int navIdx = -1; // -1 = OFF, 0..kShowcaseCount-1 = active landmark
    float navDistM = 0.0f;
    float navDestX = 0.0f, navDestZ = 0.0f;
    float navDestS = 0.0f, navPlayerS = 0.0f;
    int navDir = 1;  // +1 forward along loop, -1 reverse shortest route
    int navTurn = 0; // 0=straight, -1=left, 1=right, -2=sharp left, 2=sharp right
    float navScrX = 0.0f, navScrY = 0.0f; // normalized 0..1 screen coords for 3D floating waypoint
    bool navScrVis = false;
    bool fullMapOpen = false;
    std::string gpuTiming;
    bool profilerOpen = true;
    float profX = -1.0f;
    float profY = -1.0f;
    float cpuMs = 0.0f;
    float waitMs = 0.0f;
    float presMs = 0.0f;
    float sfxVol = 1.0f, bgmVol = 1.0f;
    int trafficLevel = 2; // 0=OFF, 1=LOW(6), 2=MED(12), 3=HIGH(24)
    std::string vkCapsLine = "VULKAN READY";
    bool touchVisible = true;
    // Zero-server LAN / P2P / Wi-Fi Direct state
    int netMode = 0; // 0=OFF, 1=LAN_H, 2=LAN_C, 3=P2P_H, 4=P2P_C
    int netPlayers = 1;
    std::string netStatus = "OFFLINE";
    std::string netInviteCode;
    std::vector<NetRoomView> netRooms;
    std::vector<NetPeerView> netPeers;
};

class HudRenderer {
public:
    bool init(VkContext& vk);
    void destroy(VkContext& vk);
    void build(float W, float H, HudSnapshot& hs, const CarState& car,
               const TrackData& track, const std::vector<TrafficCar>& traffic,
               FitOptions& fit, TuningParams& tune, float& resScaleRef);

    const std::vector<UIVertex>& vertices() const { return verts_; }
    const std::vector<UIHitRect>& hitRects() const { return hits_; }
    const std::vector<UIHitRect>& touchRects() const { return touchHits_; }
    const std::vector<UISliderState>& sliders() const { return sliders_; }
    const UIJoyRect& joyRect() const { return joyRect_; }
    void upload(VkContext& vk);
    GpuBuffer vertexBuf;
    uint32_t maxVerts = 24000;
    uint32_t activeVerts = 0;

private:
    float uiScale_ = 1.0f;
    std::vector<UIVertex> verts_;
    std::vector<UIHitRect> hits_;
    std::vector<UIHitRect> touchHits_;
    std::vector<UISliderState> sliders_;
    UIJoyRect joyRect_{};

    void pushRect(float x, float y, float w, float h, Vec4 col, float rad = 10.0f, float border = 1.0f, float bAlpha = 0.22f);
    void pushSatMap(float x, float y, float w, float h, float uC, float vC, float headingRad, float zoomSpan, float rad = 10.0f);
    void pushButton(float x, float y, float w, float h, const char* label, bool active, UIAction act, int param = 0, Vec4 activeTint = {0.96f,0.62f,0.04f,0.88f});
    void pushSolidTri(Vec2 a, Vec2 b, Vec2 c, Vec4 col);
    void pushLine(Vec2 a, Vec2 b, float thick, Vec4 col);
    void pushArc(float cx, float cy, float r, float thickNorm, float fillFrac, Vec4 col);
    void pushText(float x, float y, float scale, const char* text, Vec4 col, bool centerX = false, float boxW = 0.0f);
    void pushSlider(float x, float y, float w, const char* label, float val, float minV, float maxV, const char* valStr, float* ptr, bool rebuild);
};

} // namespace apex
