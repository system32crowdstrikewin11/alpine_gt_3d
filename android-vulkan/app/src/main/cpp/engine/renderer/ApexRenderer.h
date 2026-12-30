#pragma once
#include "../vk/VkContext.h"
#include "../vk/RtContext.h"
#include "FfxAndSgsr.h"
#include "OcclusionCuller.h"
#include "../assets/ProceduralTextures.h"
#include "../assets/ModelImporter.h"
#include "../scene/Track.h"
#include "../scene/AlpineTrain.h"
#include "../physics/SpringClothPhysics.h"
#include "../scene/Forest.h"
#include "../scene/VehicleMeshes.h"
#include "../scene/JetMeshes.h"
#include "../physics/VehiclePhysics.h"
#include "../physics/JetPhysics.h"
#include "../net/NetSession.h"
#include "../ui/HudRenderer.h"

namespace apex {

struct TodPreset {
    const char* name;
    Vec3 sunDir, sunColor;
    float sunIntensity;
    Vec3 zenithColor, horizonColor, groundBounce, skyAmb;
    Vec3 fogColor;
    float fogDensity;
    Vec3 cloudColor, cloudShade;
    float cloudCov, starAlpha, exposure, ambientBoost, lampPower, volStrength;
};

struct WeatherPreset {
    const char* name;
    float roadWetness;
    float snowCover;
    float fogMul;
    float cloudCovAdd;
    float sunMul;
    float gripMul;
    int rainMode;     // 0=none, 1=rain, 2=storm
    bool snowFx;
    bool lightning;
};

extern const TodPreset kTodPresets[4];
extern const WeatherPreset kWeatherPresets[5];

struct RenderState {
    int todIdx = 0;
    int weatherIdx = 0;  // 0=CLEAR, 1=RAIN, 2=STORM, 3=FOG, 4=SNOW
    int paintIdx = 0;
    int quality = 1;     // 0 Bal, 1 High, 2 Ultra
    bool aoOn = true;
    bool cloudsOn = true;
    bool rtOn = true;
    int rtMode = 1;      // 0=OFF, 1=HW Ray Query, 2=Pure World-Space Compute RT, 3=2-Bounce Temporal Hybrid Path Tracing
    bool ssrOn = true;
    int upMode = 0;      // 0=OFF (Native), 1=Real AMD FSR 3.1.4, 2=Real Qualcomm SGSR2 (3-pass CS)
    float resScale = 1.0f; // Independent internal render scale 0.50..1.00
    bool drsOn = false;    // Optional Adaptive Dynamic Resolution Scaling
    int fgMult = 1;        // 1=OFF, 2=2x, 3=3x, 4=4x (Real AMD FSR 3.1.4 OF v5 + fractional-t MFG)
    bool frameGenOn = false; // Convenience mirror (fgMult >= 2)
    bool halfResAoRefl = true; // Optional half-res AO & reflection/PT passes (enabled by default!)
    bool vrsOn = false;        // Optional foveated VRS (VK_KHR_fragment_shading_rate)
    int gradeMode = 0;         // 0=CINEMA, 1=VIVID, 2=NOIR, 3=CLEAN
    bool vxgiOn = false;       // Real 3D Voxel Lighting / Radiance Clipmap
    bool shadowOn = true;
    bool bloomOn = true;
    bool volFogOn = true;
    bool waterReflOn = true;
    bool potatoMode = false;
    float motionBlur = 0.45f;      // 0..1 GPU velocity motion blur
    float clearcoatBoost = 1.0f;   // 0..1.8 automotive clearcoat intensity
    float waterDetail = 1.0f;      // 0..1.5 water wave/caustics/foam richness
    float drawDistScale = 1.0f;    // 0.35..1.5 scenery draw distance multiplier
    float grassDensity = 1.0f;     // 0..1 grass/shrub density
    float smokeDensity = 1.0f;     // 0..1.8 tire/brake/splash/dust particle density
    float bloomStrength = 1.0f;    // 0..1.8 bloom multiplier
    float exposureMul = 1.0f;      // 0.5..1.8 exposure tweak
    float camRoll = 0.0f;          // radians (Photo Mode dutch tilt)
    Vec2 photoJitNdc{0.0f, 0.0f};  // subpixel Halton jitter for PT photo mode
    bool captureToPhoto = false;   // render UI-free comp pass into fgImg_[0] for readback
    const PlayerState* player = nullptr;
    const JetState* jet = nullptr;
    float frameDtSec = 0.016f; // Real elapsed frame dt for FSR 3.1.4 & OF v5 pacing
    float lightningFlash = 0.0f;
    bool corrMode = false;
    bool timeTrial = true;
    bool racing = false;
    float timeSec = 0.0f;
    float camFov = 54.0f * kDeg2Rad;
    Vec3 camPos{0, 16, 495};
    Vec3 camTarget{0, 15, 505};
    AlpineTrainState train{};
    bool hasTrain = false;
    CharSpringOutput charSpring{};
};

struct alignas(16) GpuParticle {
    Vec4 posLife;  // xyz = pos, w = age (<0 dead)
    Vec4 velMaxL;  // xyz = vel, w = maxLife
    Vec4 colKind;  // rgb = color, w = kind (0=smoke/dust, 1=waterSpray, 2=spark, 3=afterburnerPlasma, 4=contrail, 5=ambientMote)
    Vec4 szAlpha;  // x = size0, y = size1, z = baseAlpha, w = seed
};

class ApexRenderer {
public:
    static constexpr uint32_t kMaxGpuParticles = 4096;
    static constexpr uint32_t kMaxGpuSpawns = 256;

    bool init(VkContext& vk, const PlatformIO& io, const TrackData& track,
              WorldMeshes& world, ForestMeshes& forest, CarMeshes& carMeshes, JetMeshes& jetMeshes,
              const TextureSet& tex);
    void resizeTargets(VkContext& vk, uint32_t outW, uint32_t outH, int quality, float resScale, int upMode, bool halfResAoRefl = true);
    void refreshTextures(VkContext& vk, const TextureSet& tex, const WorldMeshes& world) {
        vkDeviceWaitIdle(vk.device);
        rt_.updateTextures(vk, tex);
        descriptorsInitialized_ = false;
        writeDescriptorSets(vk, tex, world);
        descriptorsInitialized_ = true;
        cubeDirty_ = true;
    }
    void destroy(VkContext& vk);

    void renderFrame(VkContext& vk, uint32_t swapImgIdx,
                     const RenderState& rs,
                     const CarState& car,
                     const FitOptions& fit,
                     const AdaptedCar* customCar,
                     const std::vector<TrafficCar>& traffic,
                     const std::vector<SmokePuff>& smoke,
                     const WorldMeshes& world,
                     const ForestMeshes& forest,
                     const CarMeshes& carMeshes,
                     const JetMeshes& jetMeshes,
                     const TextureSet& tex,
                     const HudRenderer& hud,
                     const std::vector<RemotePeer>* remotePeers = nullptr);

    void renderGeneratedPresent(VkContext& vk, uint32_t swapImgIdx, int slot, const HudRenderer& hud);
    bool hasValidFgMid() const { return fgValid_ && ffx_.fgReady(); }
    bool copyFgMidToSwapchain(VkContext& vk, uint32_t swapImgIdx, int midIdx, const HudRenderer& hud);
    bool readbackPhotoRGBA(VkContext& vk, std::vector<uint8_t>& outRgba, uint32_t& outW, uint32_t& outH);
    bool readPhotoReadbackBuffer(std::vector<uint8_t>& outRgba, uint32_t& outW, uint32_t& outH) const;

    void markCubeDirty() { cubeDirty_ = true; prevValid_ = false; fgFrames_ = 0; fgValid_ = false; }
    bool rtReady() const { return rt_.ready(); }
    bool ptReady() const { return rt_.ready() && pipePtTraceHw_ != VK_NULL_HANDLE; }
    bool computeReady() const { return computeReady_; }
    bool gpuParticlesReady() const { return gpuPartsReady_; }
    bool vxgiReady() const { return vxgiReady_; }
    bool fsr3Ready() const { return ffx_.fsr3Ready(); }
    bool sgsr2Ready() const { return ffx_.sgsr2Ready(); }
    bool fgReady() const { return ffx_.fgReady() && fgValid_; }
    bool fgCapable() const { return ffx_.fgReady(); }
    bool mfgCapable() const { return ffx_.mfgReady(); }
    bool vrsReady() const { return vrsAttSupported_ || vrsSupported_; }
    uint32_t lastSwapW() const { return outW_; }
    uint32_t lastSwapH() const { return outH_; }
    uint32_t renderW() const { return W_; }
    uint32_t renderH() const { return H_; }
    uint32_t aoW() const { return aoW_; }
    uint32_t aoH() const { return aoH_; }
    uint32_t reflW() const { return reflW_; }
    uint32_t reflH() const { return reflH_; }
    uint32_t lastCulledChunks() const { return culledChunks_; }
    uint32_t lastDrawnChunks() const { return drawnChunks_; }
    uint32_t lastOccludedChunks() const { return occludedChunks_; }
    uint32_t lastForestDrawCalls() const { return forestDrawCalls_; }
    uint32_t lastForestVisibleChunks() const { return forestChunksVisible_; }
    uint32_t lastDrawCallsSaved() const { return forestChunksVisible_ > forestDrawCalls_ ? (forestChunksVisible_ - forestDrawCalls_) : 0; }
    const OcclusionCuller& occlusionCuller() const { return occ_; }

private:
    bool createLayoutsAndDescriptors(VkContext& vk);
    bool createRenderPasses(VkContext& vk);
    bool createPipelines(VkContext& vk, const PlatformIO& io);
    void createTargets(VkContext& vk, uint32_t outW, uint32_t outH, int quality, float resScale, int upMode, bool halfResAoRefl = true);
    void updateVrsMap(VkContext& vk, bool enableFoveated);
    void destroyTargets(VkContext& vk);
    void writeDescriptorSets(VkContext& vk, const TextureSet& tex, const WorldMeshes& world);
    void presentImageWithUI(VkCommandBuffer cmd, VkContext& vk, uint32_t swapImgIdx,
                            VkDescriptorSet blitDs, const HudRenderer& hud);
    void syncRailIndexBuffer(const WorldMeshes& world, const CarState& car);
    void drawActiveRail(VkCommandBuffer cmd, const WorldMeshes& world);

    void fillGlobalUBO(GlobalUBO& u, const RenderState& rs, const Mat4& vp, const Mat4& view,
                       const Mat4& proj, const Mat4& lightVP, const Mat4& reflVP,
                       const Vec3& eye, const CarState& car, const FitOptions& fit,
                       const AdaptedCar* customCar, bool isCube, bool usePlanar, bool clipEnabled,
                       bool rtHwActive, int activeRtMode, Vec2 jitNdc);

    void recordDrawCar(VkCommandBuffer cmd, VkPipelineLayout pl, const CarMeshes& cm, const AdaptedCar* customCar,
                       const FitOptions& fit, const CarState& car, const RenderState& rs,
                       int paintIdx, const Mat4& matCar, bool gbufOrShadow, bool skipGlass = false);
    void recordDrawCarGlass(VkCommandBuffer cmd, VkPipelineLayout pl, const CarMeshes& cm, const AdaptedCar* customCar,
                            const CarState& car, const Mat4& matCar);
    void recordDrawDriver(VkCommandBuffer cmd, VkPipelineLayout pl, VkDescriptorSet uboSet,
                          const CarMeshes& cm, const PlayerState& plState,
                          const RenderState& rs, bool gbufOrShadow, bool allowToon = true);
    void recordDrawJet(VkCommandBuffer cmd, VkPipelineLayout pl, const JetMeshes& jm,
                       const JetState& jet, bool gbufOrShadow);
    void recordDrawForestCulled(VkCommandBuffer cmd, const ForestMeshes& forest,
                                const Frustum& frustum, const Vec3& camPos,
                                bool isShadow, bool isCube, bool isRefl,
                                VkPipeline pipeStd, VkPipeline pipeGrass, VkPipelineLayout pl,
                                bool drawGrassAndShrubs, float drawDistScale = 1.0f, float grassDensity = 1.0f);
    void recordDrawWorld(VkCommandBuffer cmd, VkDescriptorSet uboSet, uint32_t frameIdx,
                         const WorldMeshes& world, const ForestMeshes& forest,
                         const CarMeshes& cm, const JetMeshes& jm, const AdaptedCar* customCar,
                         const FitOptions& fit, const CarState& car, const RenderState& rs,
                         const std::vector<TrafficCar>& traffic, const Mat4& matCar,
                         const Frustum& frustum, bool isCube, bool isRefl, bool useRtHw,
                         const std::vector<RemotePeer>* remotePeers = nullptr);

    uint32_t outW_ = 1280, outH_ = 720;
    uint32_t W_ = 1280, H_ = 720, aoW_ = 640, aoH_ = 360, reflW_ = 640, reflH_ = 360;
    uint32_t cloudW_ = 320, cloudH_ = 180, bW_ = 320, bH_ = 180, b2W_ = 160, b2H_ = 90, smapSz_ = 1536;
    static constexpr uint32_t kCubeSz = 256;
    static constexpr uint32_t kVxX = 32, kVxY = 16, kVxZ = 32;
    static constexpr float kVxCell = 4.0f;
    uint32_t cubeMips_ = 1;
    VkFormat hdrFmt_ = VK_FORMAT_R16G16B16A16_SFLOAT;      // RGBA16F (needs alpha / storage)
    VkFormat hdrColorFmt_ = VK_FORMAT_R16G16B16A16_SFLOAT; // B10G11R11_UFLOAT_PACK32 when supported (50% less BW!)
    VkFormat gbufNormFmt_ = VK_FORMAT_R8G8B8A8_UNORM;
    bool computeReady_ = false;
    bool vxgiReady_ = false;
    bool vrsSupported_ = false, vrsAttSupported_ = false;
    bool vrsAppliedOn_ = false;
    uint32_t culledChunks_ = 0, drawnChunks_ = 0;
    uint32_t occludedChunks_ = 0, forestDrawCalls_ = 0, forestChunksVisible_ = 0;

    RtContext rt_;
    FfxAndSgsr ffx_;
    OcclusionCuller occ_;

    // Render targets
    GpuImage shadowImg_, gbufNorm_, gbufDepth_;
    GpuImage ssaoRaw_, blurH_, blurV_;
    GpuImage reflCol_, reflDepth_, ssrCol_;
    GpuImage rtReflRaw_, rtReflCol_;
    GpuImage ptGiCol_, ptSpecHist_[2], ptGiHist_[2];
    int ptPing_ = 0;
    GpuImage hdrCol_, hdrDepth_, vrsImg_;
    GpuImage cloudCol_, volCol_;
    GpuImage brightCol_, bloomH_, bloomV_, bloom2H_, bloom2V_;
    GpuImage voxelA_, voxelB_, dummyVoxel3D_;
    GpuImage fgImg_[2], fgMid_[3];
    GpuImage envCube_, dummyCube_, dummyRefl_;
    VkImageView cubeFaceViews_[6]{};
    VkFramebuffer cubeFbs_[6]{};
    GpuImage cubeDepth_;

    // RenderPasses & Framebuffers
    VkRenderPass rpShadow_ = VK_NULL_HANDLE;
    VkRenderPass rpGbuf_ = VK_NULL_HANDLE;
    VkRenderPass rpPost_ = VK_NULL_HANDLE;    // RGBA16F (SSAO, blur, SSR, cloud)
    VkRenderPass rpHdrPost_ = VK_NULL_HANDLE; // B10G11R11 opaque post (volfog, bright, bloom)
    VkRenderPass rpHdrClear_ = VK_NULL_HANDLE;
    VkRenderPass rpHdrLoad_ = VK_NULL_HANDLE;
    VkRenderPass rpRefl_ = VK_NULL_HANDLE;
    VkRenderPass rpCube_ = VK_NULL_HANDLE;
    VkRenderPass rpSceneOut_ = VK_NULL_HANDLE;

    VkFramebuffer fbShadow_ = VK_NULL_HANDLE, fbGbuf_ = VK_NULL_HANDLE;
    VkFramebuffer fbSsao_ = VK_NULL_HANDLE, fbBlurH_ = VK_NULL_HANDLE, fbBlurV_ = VK_NULL_HANDLE;
    VkFramebuffer fbRefl_ = VK_NULL_HANDLE, fbSsr_ = VK_NULL_HANDLE, fbHdr_ = VK_NULL_HANDLE;
    VkFramebuffer fbCloud_ = VK_NULL_HANDLE, fbVol_ = VK_NULL_HANDLE;
    VkFramebuffer fbBright_ = VK_NULL_HANDLE, fbBloomH_ = VK_NULL_HANDLE, fbBloomV_ = VK_NULL_HANDLE;
    VkFramebuffer fbBloom2H_ = VK_NULL_HANDLE, fbBloom2V_ = VK_NULL_HANDLE;
    VkFramebuffer fbFg_[2]{};

    // Layouts & Descriptor Sets
    VkDescriptorSetLayout dslUbo_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout dslPbrTex_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout dslInstTex_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout dslToon_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout dslPost1_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout dslPost2_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout dslPost3_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout dslPost4_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout dslRtComp_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout dslPtTrace_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout dslDenoise_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout dslVxInject_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout dslVxDiff_ = VK_NULL_HANDLE;

    VkPipelineLayout plPbr_ = VK_NULL_HANDLE, plInst_ = VK_NULL_HANDLE;
    VkPipelineLayout plPbrRt_ = VK_NULL_HANDLE, plInstRt_ = VK_NULL_HANDLE;
    VkPipelineLayout plPost1_ = VK_NULL_HANDLE, plPost2_ = VK_NULL_HANDLE, plPost3_ = VK_NULL_HANDLE, plPost4_ = VK_NULL_HANDLE;
    VkPipelineLayout plShadow_ = VK_NULL_HANDLE, plGbuf_ = VK_NULL_HANDLE, plFx_ = VK_NULL_HANDLE, plUI_ = VK_NULL_HANDLE, plToon_ = VK_NULL_HANDLE;
    VkPipelineLayout plRtComp_ = VK_NULL_HANDLE, plRtCompHw_ = VK_NULL_HANDLE, plPtTrace_ = VK_NULL_HANDLE, plDenoise_ = VK_NULL_HANDLE;
    VkPipelineLayout plVxInject_ = VK_NULL_HANDLE, plVxDiff_ = VK_NULL_HANDLE;

    GpuBuffer uboMainBuf_[VkContext::kMaxFramesInFlight], uboReflBuf_[VkContext::kMaxFramesInFlight], uboCubeBuf_[6];
    VkDescriptorSet dsUboMain_[VkContext::kMaxFramesInFlight]{}, dsUboRefl_[VkContext::kMaxFramesInFlight]{}, dsUboCube_[6]{};

    VkDescriptorSet dsPbrRoad_ = VK_NULL_HANDLE, dsPbrConc_ = VK_NULL_HANDLE, dsPbrRail_ = VK_NULL_HANDLE;
    VkDescriptorSet dsPbrCity_ = VK_NULL_HANDLE, dsPbrJungle_ = VK_NULL_HANDLE, dsPbrAirport_ = VK_NULL_HANDLE;
    VkDescriptorSet dsPbrWhite_ = VK_NULL_HANDLE, dsPbrTrim_ = VK_NULL_HANDLE, dsPbrReflSafe_ = VK_NULL_HANDLE, dsPbrCubeSafe_ = VK_NULL_HANDLE;
    VkDescriptorSet dsInst_ = VK_NULL_HANDLE, dsToon_ = VK_NULL_HANDLE;
    VkDescriptorSet dsSky_ = VK_NULL_HANDLE, dsSsao_ = VK_NULL_HANDLE;
    VkDescriptorSet dsBlurH_ = VK_NULL_HANDLE, dsBlurV_ = VK_NULL_HANDLE;
    VkDescriptorSet dsSsr_ = VK_NULL_HANDLE, dsSsrComp_ = VK_NULL_HANDLE;
    VkDescriptorSet dsCloud_ = VK_NULL_HANDLE, dsCloudComp_ = VK_NULL_HANDLE;
    VkDescriptorSet dsVol_ = VK_NULL_HANDLE, dsVolComp_ = VK_NULL_HANDLE;
    VkDescriptorSet dsBright_ = VK_NULL_HANDLE, dsBrightFsr_ = VK_NULL_HANDLE, dsBrightSgsr_ = VK_NULL_HANDLE;
    VkDescriptorSet dsBloomH_ = VK_NULL_HANDLE, dsBloomV_ = VK_NULL_HANDLE;
    VkDescriptorSet dsBloom2H_ = VK_NULL_HANDLE, dsBloom2V_ = VK_NULL_HANDLE;
    VkDescriptorSet dsComp_ = VK_NULL_HANDLE, dsCompFsr_ = VK_NULL_HANDLE, dsCompSgsr_ = VK_NULL_HANDLE, dsUI_ = VK_NULL_HANDLE;
    VkDescriptorSet dsBlitFg_[2]{}, dsBlitMid_[3]{};
    VkDescriptorSet dsRtComp_ = VK_NULL_HANDLE, dsPtTrace_[2]{}, dsDenoise_ = VK_NULL_HANDLE, dsPtDenoiseS_[2]{}, dsPtDenoiseG_[2]{};
    VkDescriptorSet dsVxInject_ = VK_NULL_HANDLE, dsVxDiff_ = VK_NULL_HANDLE;

    // Graphics Pipelines
    VkPipeline pipeShadow_ = VK_NULL_HANDLE, pipeShadowInst_ = VK_NULL_HANDLE;
    VkPipeline pipeGbuf_ = VK_NULL_HANDLE, pipeGbufInst_ = VK_NULL_HANDLE;
    VkPipeline pipeSsao_ = VK_NULL_HANDLE, pipeBlur_ = VK_NULL_HANDLE;
    VkPipeline pipeSsr_ = VK_NULL_HANDLE, pipeSsrComp_ = VK_NULL_HANDLE;
    VkPipeline pipePbrTerrain_ = VK_NULL_HANDLE, pipePbrMain_ = VK_NULL_HANDLE, pipePbrRefl_ = VK_NULL_HANDLE, pipePbrCube_ = VK_NULL_HANDLE;
    VkPipeline pipeCarGlass_ = VK_NULL_HANDLE, pipeWaterMain_ = VK_NULL_HANDLE;
    VkPipeline pipePbrMainRt_ = VK_NULL_HANDLE, pipeWaterMainRt_ = VK_NULL_HANDLE;
    VkPipeline pipeInstMain_ = VK_NULL_HANDLE, pipeInstGrass_ = VK_NULL_HANDLE, pipeInstRefl_ = VK_NULL_HANDLE, pipeInstCube_ = VK_NULL_HANDLE;
    VkPipeline pipeInstMainRt_ = VK_NULL_HANDLE, pipeInstGrassRt_ = VK_NULL_HANDLE;
    VkPipeline pipeSkyMain_ = VK_NULL_HANDLE, pipeSkyRefl_ = VK_NULL_HANDLE, pipeSkyCube_ = VK_NULL_HANDLE;
    VkPipeline pipeCloud_ = VK_NULL_HANDLE, pipeCloudComp_ = VK_NULL_HANDLE;
    VkPipeline pipeVolFog_ = VK_NULL_HANDLE, pipeVolComp_ = VK_NULL_HANDLE;
    VkPipeline pipeFxAlpha_ = VK_NULL_HANDLE, pipeFxAdd_ = VK_NULL_HANDLE;
    VkPipeline pipeBright_ = VK_NULL_HANDLE, pipeGauss_ = VK_NULL_HANDLE;
    VkPipeline pipeComp_ = VK_NULL_HANDLE, pipeCompFg_ = VK_NULL_HANDLE, pipeBlitSwap_ = VK_NULL_HANDLE;
    VkPipeline pipeUI_ = VK_NULL_HANDLE, pipeToon_ = VK_NULL_HANDLE, pipeToonOutline_ = VK_NULL_HANDLE;

    // Compute Pipelines
    VkPipeline pipeRtReflHw_ = VK_NULL_HANDLE;
    VkPipeline pipeRtReflCs_ = VK_NULL_HANDLE;
    VkPipeline pipePtTraceHw_ = VK_NULL_HANDLE;
    VkPipeline pipeRtDenoise_ = VK_NULL_HANDLE;
    VkPipeline pipeVxInject_ = VK_NULL_HANDLE;
    VkPipeline pipeVxDiff_ = VK_NULL_HANDLE;
    VkPipeline pipePartSim_ = VK_NULL_HANDLE;
    VkPipeline pipePartDraw_ = VK_NULL_HANDLE;

    // GPU-Driven Compute Particle System (vkCmdDrawIndirect!)
    VkDescriptorSetLayout dslPartSim_ = VK_NULL_HANDLE, dslPartDraw_ = VK_NULL_HANDLE;
    VkPipelineLayout plPartSim_ = VK_NULL_HANDLE, plPartDraw_ = VK_NULL_HANDLE;
    VkDescriptorSet dsPartSim_ = VK_NULL_HANDLE, dsPartDraw_ = VK_NULL_HANDLE;
    GpuBuffer partBuf_, aliveIdxBuf_, indirectCmdBuf_, spawnBuf_;
    bool gpuPartsReady_ = false;
    uint32_t spawnCursor_ = 0;
    uint32_t partRng_ = 1337u;
    std::vector<GpuParticle> spawnScratch_;

    // Persistent Rubber Tire Skid Mark Ring Buffer (700 quads = single draw call!)
    static constexpr uint32_t kMaxSkidQuads = 700;
    GpuBuffer skidVb_, skidIb_;
    uint32_t skidHead_ = 0, skidCount_ = 0;
    bool hasLastSkid_ = false;
    Vec3 lastSkidL_{0,0,0}, lastSkidR_{0,0,0};
    float lastSkidAlpha_ = 0.0f;
    void emitSkidQuad(const Vec3& p0, const Vec3& p1, float rx, float rz, float a0, float a1);

    // Dynamic Breakable Guardrail Index Buffer (zero static rail piercing car hood!)
    GpuBuffer railDynIb_;
    uint32_t railDynIdxCount_ = 0;
    int lastBrokenBarriers_ = -1;
    std::vector<uint32_t> railIdxScratch_;

    // Post-submit Photo / Path-Tracing screenshot readback buffer (prevents reading unsubmitted black frames!)
    GpuBuffer photoReadbackBuf_;
    uint32_t photoRbW_ = 0, photoRbH_ = 0;

    Vec4 ssaoSamples_[24]{};
    Mat4 prevUnjitVP_ = Mat4::identity();
    Mat4 prevInvUnjitVP_ = Mat4::identity();
    Vec2 prevJitNdc_{0.0f, 0.0f};
    Vec3 prevCarPos_{0.0f, 0.0f, 0.0f};
    bool prevValid_ = false;
    int fgCur_ = 0;
    int lastFgCount_ = 1;
    uint32_t fgFrames_ = 0;
    bool fgValid_ = false;
    bool cubeDirty_ = true;
    int cubeCursor_ = 0;
    uint64_t frameCount_ = 0;
    bool descriptorsInitialized_ = false;
    // Zero-overhead GPU Timestamp Profiler (vkCmdWriteTimestamp per render pass)
    VkQueryPool tsQueryPool_ = VK_NULL_HANDLE;
    float tsPeriodNs_ = 0.0f;
    bool tsHasData_[VkContext::kMaxFramesInFlight] = {};
    bool shadowCleared_ = false;
    char gpuTimingLine_[192] = "";
public:
    const char* gpuTimingSummary() const { return gpuTimingLine_; }
private:
};

} // namespace apex
