#pragma once
#include "../vk/VkContext.h"
#include <vector>
#include <cstdint>

namespace apex {

// Real official upscaler & frame generation backend:
//  - Qualcomm Snapdragon GSR 2 (3-pass CS, BSD-3-Clause, official SnapDragonGameStudios/snapdragon-gsr)
//  - AMD FidelityFX FSR 3.1.4 Upscaler (8-pass official GLSL, MIT, GPUOpen-LibrariesAndSDKs/FidelityFX-SDK v1.1.4)
//  - AMD FidelityFX FSR 3.1.4 Optical Flow v5 + Frame Interpolation (7 OF + 10 FI official GLSL passes, MIT)
// NOTE: Qualcomm does NOT ship an official SGSR2 frame-generation shader, so FG always uses real AMD FSR 3.1.4 FI.
class FfxAndSgsr {
public:
    bool init(VkContext& vk, const PlatformIO& io, VkDescriptorSetLayout dslUbo);
    void resize(VkContext& vk, uint32_t renderW, uint32_t renderH, uint32_t outW, uint32_t outH);
    void destroy(VkContext& vk);

    bool sgsr2Ready() const { return sgsrReady_; }
    bool fsr3Ready() const { return fsrReady_; }
    bool fgReady() const { return fgReady_; }
    bool mfgReady() const { return fgReady_ && pMfgInterp_.pipe != VK_NULL_HANDLE; }

    // Runs engine motion vector generator (RG16F FFX MV + RGBA8 SGSR2 dynamic-only velocity)
    void recordMotionVectors(VkCommandBuffer cmd, VkContext& vk, VkDescriptorSet dsUbo, const GpuImage& depthIn);

    // Runs official Qualcomm SGSR2 3-pass CS: HDR render -> HDR display output
    void recordSgsr2Upscale(VkCommandBuffer cmd, VkContext& vk,
                            const GpuImage& hdrIn, const GpuImage& depthIn,
                            uint32_t renderW, uint32_t renderH, uint32_t outW, uint32_t outH,
                            const Mat4& clipToPrevClip, Vec2 jitterPx,
                            float camFovH, float camNear, bool reset);

    // Runs official AMD FidelityFX FSR 3.1.4 Upscaler (8 passes + RCAS): HDR render -> HDR display output
    void recordFsr3Upscale(VkCommandBuffer cmd, VkContext& vk,
                           const GpuImage& hdrIn, const GpuImage& depthIn,
                           uint32_t renderW, uint32_t renderH, uint32_t outW, uint32_t outH,
                           Vec2 jitterPx, float camFovV, float camNear, float camFar,
                           float dtSec, float sharpness01, bool reset);

    // Runs official AMD FidelityFX Optical Flow v5 + Frame Interpolation: prev/curr tonemapped -> midpoint image
    void recordFsr3FrameGen(VkCommandBuffer cmd, VkContext& vk,
                            const GpuImage& prevBackbuf, const GpuImage& currBackbuf,
                            const GpuImage& depthIn, GpuImage& outMid,
                            uint32_t renderW, uint32_t renderH, uint32_t outW, uint32_t outH,
                            Vec2 jitterPx, float camFovV, float camNear, float camFar,
                            float dtSec, bool reset);

    // Runs AMD OF v5 + FI setup/disocc ONCE, then generates numInterps (1=2x, 2=3x, 3=4x) frames into outMids[0..numInterps-1].
    // Uses unmodified stock AMD ffx_fi_interpolate + inpainting for t=0.50 (2x & center of 4x), and fractional-t mfg_interp.comp
    // consuming AMD's real game+OF vector fields & disocclusion mask for t=1/3, 2/3, 1/4, 3/4.
    void recordFsr3FrameGenMulti(VkCommandBuffer cmd, VkContext& vk,
                                 const GpuImage& prevBackbuf, const GpuImage& currBackbuf,
                                 const GpuImage& depthIn, GpuImage* outMids, int numInterps,
                                 uint32_t renderW, uint32_t renderH, uint32_t outW, uint32_t outH,
                                 Vec2 jitterPx, float camFovV, float camNear, float camFar,
                                 float dtSec, bool reset);

    const GpuImage& upscaledHdr() const { return activeOutIsSgsr_ ? sgsrOut_ : fsrOut_; }
    const GpuImage& sgsrOutput() const { return sgsrOut_; }
    const GpuImage& fsrOutput() const { return fsrOut_; }
    const GpuImage& ffxMv() const { return ffxMv_; }
    const GpuImage& sgsrVel() const { return sgsrVel_; }

    static Vec2 haltonJitterPx(uint64_t frameIdx, uint32_t renderW, uint32_t outW);

private:
    struct Pass {
        VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
        VkPipelineLayout pl = VK_NULL_HANDLE;
        VkPipeline pipe = VK_NULL_HANDLE;
        VkDescriptorSet ds = VK_NULL_HANDLE;
        VkDescriptorSet dsAlt = VK_NULL_HANDLE;
    };

    bool createPass(VkContext& vk, const PlatformIO& io, const char* spv,
                    const std::vector<VkDescriptorSetLayoutBinding>& bindings,
                    Pass& out, bool allocAlt = false);
    void destroyPass(VkContext& vk, Pass& p);
    void destroyTargets(VkContext& vk);
    void barrier(VkCommandBuffer cmd, VkPipelineStageFlags src = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                 VkPipelineStageFlags dst = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    void clearImg(VkCommandBuffer cmd, VkContext& vk, GpuImage& img, float r = 0, float g = 0, float b = 0, float a = 0);
    void clearImgU(VkCommandBuffer cmd, VkContext& vk, GpuImage& img, uint32_t v = 0);
    VkDescriptorSet allocDs(VkDevice dev, uint32_t slot, VkDescriptorSetLayout dsl);

    VkDescriptorPool dsPool_[2]{};
    bool sgsrReady_ = false;
    bool fsrReady_ = false;
    bool fgReady_ = false;
    bool activeOutIsSgsr_ = false;
    bool needInitClear_ = true;
    uint32_t rW_ = 0, rH_ = 0, oW_ = 0, oH_ = 0;
    uint32_t frameIdx_ = 0;

    // Shared samplers + static LUTs
    VkSampler sampPoint_ = VK_NULL_HANDLE;
    VkSampler sampLinear_ = VK_NULL_HANDLE;
    GpuImage lanczosLut_;      // 128x1 R16_SNORM
    GpuImage defReactive_;     // 1x1 R8_UNORM
    GpuImage defExposure_;     // 1x1 R32G32_SFLOAT
    GpuImage defDistortion_;   // 1x1 R8G8_UNORM

    // Motion Vector generator (feeds BOTH SGSR2 & FSR3!)
    Pass pMv_;
    GpuImage ffxMv_;           // RG16F renderW x renderH
    GpuImage sgsrVel_;         // RGBA8_UNORM renderW x renderH

    // Official Qualcomm SGSR2 (3-pass CS)
    Pass pSgsrConv_, pSgsrAct_, pSgsrUp_;
    GpuBuffer sgsrCb_[2];
    GpuImage sgsrYCoCg_;       // R32_UINT
    GpuImage sgsrMda_;         // RGBA16F
    GpuImage sgsrMdca_;        // RGBA16F
    GpuImage sgsrLumaHist_[2]; // R32_UINT ping-pong
    GpuImage sgsrHist_[2];     // RGBA16F display ping-pong
    GpuImage sgsrOut_;         // RGBA16F display

    // Official AMD FidelityFX FSR 3.1.4 Upscaler (8 passes)
    Pass pFsrPrep_, pFsrLumaPyr_, pFsrScPyr_, pFsrSc_, pFsrReact_, pFsrInstab_, pFsrAcc_, pFsrRcas_;
    GpuBuffer fsrCb_[2], fsrSpdCb_[2], fsrRcasCb_[2];
    GpuImage fsrDilDepth_;     // R32F render
    GpuImage fsrDilMv_;        // RG16F render
    GpuImage fsrRecPrevD_;     // R32_UINT render
    GpuImage fsrFarDepth_;     // R16F render
    GpuImage fsrFarDepthM1_;   // R16F render/2
    GpuImage fsrLuma_[2];      // R16F render ping-pong
    GpuImage fsrSpdMips_;      // RG16F render/2 w/ mips
    std::vector<VkImageView> fsrSpdViews_;
    GpuImage fsrSpdAtomic_;    // R32_UINT 1x1
    GpuImage fsrFrameInfo_;    // RGBA32F 1x1
    GpuImage fsrShadingChg_;   // R8_UNORM render/2
    GpuImage fsrDilReact_;     // RGBA8_UNORM render
    GpuImage fsrNewLocks_;     // R8_UNORM display
    GpuImage fsrLumaHist_[2];  // RGBA8_UNORM render ping-pong
    GpuImage fsrLumaInstab_;   // R16F render
    GpuImage fsrAccum_[2];     // R8_UNORM render ping-pong (prepare_reactivity)
    GpuImage fsrInternal_[2];  // RGBA16F display ping-pong (accumulate internal upscaled)
    GpuImage fsrInter_;        // RGBA16F display (accumulate -> rcas)
    GpuImage fsrOut_;          // RGBA16F display

    // Official AMD FidelityFX Optical Flow v5 (7 passes) + Frame Interpolation (10 passes) + MFG fractional-t warper
    Pass pOfPrep_, pOfPyr_, pOfHist_, pOfDiv_, pOfAdv_, pOfFilt_, pOfScale_;
    Pass pFiSetup_, pFiRecPrevD_, pFiRecDil_, pFiGameMvf_, pFiGamePyr_, pFiOfMvf_, pFiDisocc_, pFiPass_, pFiInpPyr_, pFiInp_;
    Pass pMfgInterp_;
    GpuBuffer ofCb_[2], ofSpdCb_[2], fiCb_[2], fiPyrCb_[2], fiCounters_;
    GpuImage ofInput_[2];      // R8_UINT display/2 w/ 7 mips (ping-pong)
    std::vector<VkImageView> ofInputViews_[2];
    GpuImage ofVec_[2];        // R16G16_SINT w/ 7 pyramid levels (separate images!)
    GpuImage ofScdHist_;       // R32_UINT
    GpuImage ofScdPrevHist_;   // R32F
    GpuImage ofScdTemp_;       // R32_UINT
    GpuImage ofScdOut_;        // R32_UINT
    GpuImage ofConf_;          // R8_UINT 1x1 fallback
    GpuImage ofGlobalMot_;     // R32_UINT 1x1 fallback
    GpuImage fiRecDepthInterp_;// R32_UINT render
    GpuImage fiGameMvfX_, fiGameMvfY_; // R32_UINT render
    GpuImage fiOfMvfX_, fiOfMvfY_;     // R32_UINT render
    GpuImage fiDisocc_;        // RG8_UNORM render
    GpuImage fiInpPyr_;        // RGBA16F display/2 w/ mips
    std::vector<VkImageView> fiInpViews_;
    GpuImage fiWorkOut_;       // RGBA16F display (fi_interpolate -> inpainting -> outMid)
    uint32_t ofW_ = 0, ofH_ = 0;
    uint32_t ofVecW_[7]{}, ofVecH_[7]{};
    GpuImage ofPyrVec_[2][7];
    uint32_t sgsrPing_ = 0;
    uint32_t fsrPing_ = 0;
    uint32_t ofPing_ = 0;
};

} // namespace apex
