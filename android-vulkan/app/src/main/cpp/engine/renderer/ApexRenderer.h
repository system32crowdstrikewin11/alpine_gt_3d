#pragma once
#include "../vk/VkContext.h"
#include "../vk/RtContext.h"
#include "../assets/ProceduralTextures.h"
#include "../assets/ModelImporter.h"
#include "../scene/Track.h"
#include "../scene/Forest.h"
#include "../scene/VehicleMeshes.h"
#include "../physics/VehiclePhysics.h"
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

extern const TodPreset kTodPresets[4];

struct RenderState {
    int todIdx = 0;
    int paintIdx = 0;
    int quality = 1; // 0 Bal, 1 High, 2 Ultra
    bool aoOn = true;
    bool cloudsOn = true;
    bool rtOn = true;
    int rtMode = 1;      // 0 = OFF, 1 = HW Ray Query, 2 = Compute Shader Fallback
    bool ssrOn = true;
    int fsrMode = 0;     // 0 = OFF (Native), 1 = QUAL (0.67x), 2 = BAL (0.59x), 3 = PERF (0.50x)
    bool frameGenOn = false;
    bool corrMode = false;
    bool timeTrial = true;
    bool racing = false;
    float timeSec = 0.0f;
    float camFov = 54.0f * kDeg2Rad;
    Vec3 camPos{0, 16, 495};
    Vec3 camTarget{0, 15, 505};
};

class ApexRenderer {
public:
    bool init(VkContext& vk, const PlatformIO& io, const TrackData& track,
              const WorldMeshes& world, const ForestMeshes& forest, const CarMeshes& carMeshes);
    void resizeTargets(VkContext& vk, uint32_t outW, uint32_t outH, int quality, int fsrMode);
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
                     const TextureSet& tex,
                     const HudRenderer& hud);

    // Presents held real frame N right after Tick A presented midpoint (N-0.5) — zero 3D cost!
    void renderGeneratedPresent(VkContext& vk, uint32_t swapImgIdx, const HudRenderer& hud);
    bool hasValidFgMid() const { return fgValid_ && computeReady_; }
    bool copyFgMidToSwapchain(VkContext& vk, uint32_t swapImgIdx, const HudRenderer& hud);

    void markCubeDirty() { cubeDirty_ = true; prevValid_ = false; fgFrames_ = 0; fgValid_ = false; }
    bool rtReady() const { return rt_.ready(); }
    bool computeReady() const { return computeReady_; }
    bool fgReady() const { return computeReady_ && fgValid_; }
    uint32_t lastSwapW() const { return outW_; }
    uint32_t lastSwapH() const { return outH_; }
    uint32_t renderW() const { return W_; }
    uint32_t renderH() const { return H_; }
    static float fsrScaleForMode(int fsrMode) {
        if (fsrMode == 1) return 0.67f;
        if (fsrMode == 2) return 0.59f;
        if (fsrMode == 3) return 0.50f;
        return 1.0f;
    }

private:
    bool createLayoutsAndDescriptors(VkContext& vk);
    bool createRenderPasses(VkContext& vk);
    bool createPipelines(VkContext& vk, const PlatformIO& io);
    void createTargets(VkContext& vk, uint32_t outW, uint32_t outH, int quality, int fsrMode);
    void destroyTargets(VkContext& vk);
    void writeDescriptorSets(VkContext& vk, const TextureSet& tex);
    void presentImageWithUI(VkCommandBuffer cmd, VkContext& vk, uint32_t swapImgIdx,
                            VkDescriptorSet blitDs, const HudRenderer& hud);

    void fillGlobalUBO(GlobalUBO& u, const RenderState& rs, const Mat4& vp, const Mat4& view,
                       const Mat4& proj, const Mat4& lightVP, const Mat4& reflVP,
                       const Vec3& eye, const CarState& car, const FitOptions& fit,
                       const AdaptedCar* customCar, bool isCube, bool usePlanar, bool clipEnabled,
                       bool rtHwActive, int activeRtMode, Vec2 jitNdc);

    void recordDrawCar(VkCommandBuffer cmd, VkPipelineLayout pl, const CarMeshes& cm, const AdaptedCar* customCar,
                       const FitOptions& fit, const CarState& car, const RenderState& rs,
                       int paintIdx, const Mat4& matCar, bool gbufOrShadow);
    void recordDrawWorld(VkCommandBuffer cmd, VkDescriptorSet uboSet, uint32_t frameIdx,
                         const WorldMeshes& world, const ForestMeshes& forest,
                         const CarMeshes& cm, const AdaptedCar* customCar,
                         const FitOptions& fit, const CarState& car, const RenderState& rs,
                         const std::vector<TrafficCar>& traffic, const Mat4& matCar,
                         bool isCube, bool isRefl, bool useRtHw);

    uint32_t outW_ = 1280, outH_ = 720;
    uint32_t W_ = 1280, H_ = 720, aoW_ = 640, aoH_ = 360, reflW_ = 640, reflH_ = 360;
    uint32_t cloudW_ = 320, cloudH_ = 180, bW_ = 320, bH_ = 180, smapSz_ = 1536;
    static constexpr uint32_t kCubeSz = 256;
    uint32_t cubeMips_ = 1;
    VkFormat hdrFmt_ = VK_FORMAT_R16G16B16A16_SFLOAT;
    VkFormat gbufNormFmt_ = VK_FORMAT_R8G8B8A8_UNORM;
    bool computeReady_ = false;

    RtContext rt_;

    // Render targets
    GpuImage shadowImg_, gbufNorm_, gbufDepth_;
    GpuImage ssaoRaw_, blurH_, blurV_;
    GpuImage reflCol_, reflDepth_, ssrCol_;
    GpuImage rtReflRaw_, rtReflCol_;
    GpuImage hdrCol_, hdrDepth_;
    GpuImage cloudCol_, volCol_;
    GpuImage brightCol_, bloomH_, bloomV_;
    GpuImage fsrMotion_, fsrHist_[2], fsrSharp_;
    GpuImage fgImg_[2], fgMid_;
    GpuImage envCube_, dummyCube_, dummyRefl_;
    VkImageView cubeFaceViews_[6]{};
    VkFramebuffer cubeFbs_[6]{};
    GpuImage cubeDepth_;

    // RenderPasses & Framebuffers
    VkRenderPass rpShadow_ = VK_NULL_HANDLE;
    VkRenderPass rpGbuf_ = VK_NULL_HANDLE;
    VkRenderPass rpPost_ = VK_NULL_HANDLE;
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
    VkFramebuffer fbFg_[2]{};

    // Layouts & Descriptor Sets
    VkDescriptorSetLayout dslUbo_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout dslPbrTex_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout dslInstTex_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout dslPost1_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout dslPost2_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout dslPost3_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout dslRtComp_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout dslDenoise_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout dslMotion_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout dslFsrUp_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout dslRcas_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout dslFg_ = VK_NULL_HANDLE;

    VkPipelineLayout plPbr_ = VK_NULL_HANDLE, plInst_ = VK_NULL_HANDLE;
    VkPipelineLayout plPbrRt_ = VK_NULL_HANDLE, plInstRt_ = VK_NULL_HANDLE;
    VkPipelineLayout plPost1_ = VK_NULL_HANDLE, plPost2_ = VK_NULL_HANDLE, plPost3_ = VK_NULL_HANDLE;
    VkPipelineLayout plShadow_ = VK_NULL_HANDLE, plGbuf_ = VK_NULL_HANDLE, plFx_ = VK_NULL_HANDLE, plUI_ = VK_NULL_HANDLE;
    VkPipelineLayout plRtComp_ = VK_NULL_HANDLE, plRtCompHw_ = VK_NULL_HANDLE, plDenoise_ = VK_NULL_HANDLE;
    VkPipelineLayout plMotion_ = VK_NULL_HANDLE, plFsrUp_ = VK_NULL_HANDLE, plRcas_ = VK_NULL_HANDLE, plFg_ = VK_NULL_HANDLE;

    GpuBuffer uboMainBuf_, uboReflBuf_, uboCubeBuf_[6];
    VkDescriptorSet dsUboMain_ = VK_NULL_HANDLE, dsUboRefl_ = VK_NULL_HANDLE, dsUboCube_[6]{};

    VkDescriptorSet dsPbrRoad_ = VK_NULL_HANDLE, dsPbrConc_ = VK_NULL_HANDLE, dsPbrRail_ = VK_NULL_HANDLE;
    VkDescriptorSet dsPbrWhite_ = VK_NULL_HANDLE, dsPbrReflSafe_ = VK_NULL_HANDLE, dsPbrCubeSafe_ = VK_NULL_HANDLE;
    VkDescriptorSet dsInst_ = VK_NULL_HANDLE;
    VkDescriptorSet dsSky_ = VK_NULL_HANDLE, dsSsao_ = VK_NULL_HANDLE;
    VkDescriptorSet dsBlurH_ = VK_NULL_HANDLE, dsBlurV_ = VK_NULL_HANDLE;
    VkDescriptorSet dsSsr_ = VK_NULL_HANDLE, dsSsrComp_ = VK_NULL_HANDLE;
    VkDescriptorSet dsCloud_ = VK_NULL_HANDLE, dsCloudComp_ = VK_NULL_HANDLE;
    VkDescriptorSet dsVol_ = VK_NULL_HANDLE, dsVolComp_ = VK_NULL_HANDLE;
    VkDescriptorSet dsBright_ = VK_NULL_HANDLE, dsBrightFsr_ = VK_NULL_HANDLE, dsBloomH_ = VK_NULL_HANDLE, dsBloomV_ = VK_NULL_HANDLE;
    VkDescriptorSet dsComp_ = VK_NULL_HANDLE, dsCompFsr_ = VK_NULL_HANDLE, dsUI_ = VK_NULL_HANDLE;
    VkDescriptorSet dsBlitFg_[2]{}, dsBlitMid_ = VK_NULL_HANDLE;
    VkDescriptorSet dsRtComp_ = VK_NULL_HANDLE, dsDenoise_ = VK_NULL_HANDLE;
    VkDescriptorSet dsMotion_ = VK_NULL_HANDLE, dsFsrUp_[2]{}, dsRcas_[2]{}, dsFg_[2]{};

    // Graphics Pipelines
    VkPipeline pipeShadow_ = VK_NULL_HANDLE, pipeShadowInst_ = VK_NULL_HANDLE;
    VkPipeline pipeGbuf_ = VK_NULL_HANDLE, pipeGbufInst_ = VK_NULL_HANDLE;
    VkPipeline pipeSsao_ = VK_NULL_HANDLE, pipeBlur_ = VK_NULL_HANDLE;
    VkPipeline pipeSsr_ = VK_NULL_HANDLE, pipeSsrComp_ = VK_NULL_HANDLE;
    VkPipeline pipePbrMain_ = VK_NULL_HANDLE, pipePbrRefl_ = VK_NULL_HANDLE, pipePbrCube_ = VK_NULL_HANDLE;
    VkPipeline pipeWaterMain_ = VK_NULL_HANDLE;
    VkPipeline pipePbrMainRt_ = VK_NULL_HANDLE, pipeWaterMainRt_ = VK_NULL_HANDLE;
    VkPipeline pipeInstMain_ = VK_NULL_HANDLE, pipeInstGrass_ = VK_NULL_HANDLE, pipeInstRefl_ = VK_NULL_HANDLE, pipeInstCube_ = VK_NULL_HANDLE;
    VkPipeline pipeInstMainRt_ = VK_NULL_HANDLE, pipeInstGrassRt_ = VK_NULL_HANDLE;
    VkPipeline pipeSkyMain_ = VK_NULL_HANDLE, pipeSkyRefl_ = VK_NULL_HANDLE, pipeSkyCube_ = VK_NULL_HANDLE;
    VkPipeline pipeCloud_ = VK_NULL_HANDLE, pipeCloudComp_ = VK_NULL_HANDLE;
    VkPipeline pipeVolFog_ = VK_NULL_HANDLE, pipeVolComp_ = VK_NULL_HANDLE;
    VkPipeline pipeFxAlpha_ = VK_NULL_HANDLE, pipeFxAdd_ = VK_NULL_HANDLE;
    VkPipeline pipeBright_ = VK_NULL_HANDLE, pipeGauss_ = VK_NULL_HANDLE;
    VkPipeline pipeComp_ = VK_NULL_HANDLE, pipeCompFg_ = VK_NULL_HANDLE, pipeBlitSwap_ = VK_NULL_HANDLE;
    VkPipeline pipeUI_ = VK_NULL_HANDLE;

    // Compute Pipelines
    VkPipeline pipeRtReflHw_ = VK_NULL_HANDLE;
    VkPipeline pipeRtReflCs_ = VK_NULL_HANDLE;
    VkPipeline pipeRtDenoise_ = VK_NULL_HANDLE;
    VkPipeline pipeFsrMotion_ = VK_NULL_HANDLE;
    VkPipeline pipeFsrUpscale_ = VK_NULL_HANDLE;
    VkPipeline pipeFsrRcas_ = VK_NULL_HANDLE;
    VkPipeline pipeFsrFg_ = VK_NULL_HANDLE;

    Vec4 ssaoSamples_[24]{};
    Mat4 prevUnjitVP_ = Mat4::identity();
    Vec2 prevJitNdc_{0.0f, 0.0f};
    Vec3 prevCarPos_{0.0f, 0.0f, 0.0f};
    bool prevValid_ = false;
    int histCur_ = 0;
    int fgCur_ = 0;
    uint32_t fgFrames_ = 0;
    bool fgValid_ = false;
    bool cubeDirty_ = true;
    int cubeCursor_ = 0;
    uint64_t frameCount_ = 0;
    bool descriptorsInitialized_ = false;
};

} // namespace apex
