#include "FfxAndSgsr.h"
#include <cmath>
#include <cstring>
#include <algorithm>

namespace apex {

namespace {

// Official AMD FidelityFX std140 UBO layouts (FidelityFX-SDK v1.1.4)
struct alignas(16) Fsr3UpscalerCB {
    int32_t iRenderSize[2];
    int32_t iPreviousFrameRenderSize[2];
    int32_t iUpscaleSize[2];
    int32_t iPreviousFrameUpscaleSize[2];
    int32_t iMaxRenderSize[2];
    int32_t iMaxUpscaleSize[2];
    float fDeviceToViewDepth[4];
    float fJitter[2];
    float fPreviousFrameJitter[2];
    float fMotionVectorScale[2];
    float fDownscaleFactor[2];
    float fMotionVectorJitterCancellation[2];
    float fTanHalfFOV;
    float fJitterSequenceLength;
    float fDeltaTime;
    float fDeltaPreExposure;
    float fViewSpaceToMetersFactor;
    float fFrameIndex;
    float fVelocityFactor;
    float fReactivenessScale;
    float fShadingChangeScale;
    float fAccumulationAddedPerFrame;
    float fMinDisocclusionAccumulation;
    float fPad[3];
    // Matches optional trailing fields in cbFSR3UPSCALER_t
    float fTcScale;
    float fReactiveScale;
    float fReactiveMax;
    float fPadEnd;
};

struct alignas(16) SpdCB {
    uint32_t mips;
    uint32_t numWorkGroups;
    uint32_t workGroupOffset[2];
    uint32_t renderSize[2];
    uint32_t pad[2];
};

struct alignas(16) RcasCB {
    uint32_t rcasConfig[4];
};

struct alignas(16) OfCB {
    int32_t iInputLumaResolution[2];
    uint32_t uOpticalFlowPyramidLevel;
    uint32_t uOpticalFlowPyramidLevelCount;
    uint32_t iFrameIndex;
    uint32_t backbufferTransferFunction;
    float minMaxLuminance[2];
};

struct alignas(16) OfSpdCB {
    uint32_t mips;
    uint32_t numWorkGroups;
    uint32_t workGroupOffset[2];
    uint32_t numWorkGroupOpticalFlowInputPyramid;
    uint32_t pad0_, pad1_, pad2_;
};

struct alignas(16) FiCB {
    int32_t renderSize[2];
    int32_t displaySize[2];
    float displaySizeRcp[2];
    float cameraNear;
    float cameraFar;
    int32_t upscalerTargetSize[2];
    int32_t Mode;
    int32_t reset;
    float fDeviceToViewDepth[4];
    float deltaTime;
    int32_t HUDLessAttachedFactor;
    int32_t distortionFieldSize[2];
    float opticalFlowScale[2];
    int32_t opticalFlowBlockSize;
    uint32_t dispatchFlags;
    int32_t maxRenderSize[2];
    int32_t opticalFlowHalfResMode;
    int32_t NumInstances;
    int32_t interpolationRectBase[2];
    int32_t interpolationRectSize[2];
    float debugBarColor[3];
    uint32_t backBufferTransferFunction;
    float minMaxLuminance[2];
    float fTanHalfFOV;
    int32_t _pad1;
    float fJitter[2];
    float fMotionVectorScale[2];
};

struct alignas(16) InpPyrCB {
    uint32_t mips;
    uint32_t numWorkGroups;
    uint32_t workGroupOffset[2];
};

// Official Qualcomm SGSR2 3-pass CS std140 UBO layout (BSD-3-Clause)
struct alignas(16) Sgsr2CB {
    uint32_t renderSize[2];
    uint32_t displaySize[2];
    float renderSizeRcp[2];
    float displaySizeRcp[2];
    float jitterOffset[2];
    float padding1[2];
    float clipToPrevClip[16]; // column-major mat4
    float preExposure;
    float cameraFovAngleHor;
    float cameraNear;
    float MinLerpContribution;
    uint32_t bSameCamera;
    uint32_t reset;
    uint32_t pad[2];
};

float halton(int idx, int base) {
    float f = 1.0f, r = 0.0f;
    for (int i = idx; i > 0; i /= base) {
        f /= (float)base;
        r += f * (float)(i % base);
    }
    return r;
}

float lanczos2(float x) {
    constexpr float kPiL = 3.14159265358979323846f;
    x = std::fabs(x);
    if (x < 1e-5f) return 1.0f;
    if (x >= 2.0f) return 0.0f;
    float px = kPiL * x;
    return (2.0f * std::sin(px) * std::sin(px * 0.5f)) / (px * px);
}

uint16_t floatToHalf(float v) {
    uint32_t x;
    std::memcpy(&x, &v, 4);
    uint32_t s = (x >> 16) & 0x8000u;
    int32_t e = (int32_t)((x >> 23) & 0xFFu) - 127 + 15;
    uint32_t m = x & 0x007FFFFFu;
    if (e <= 0) return (uint16_t)s;
    if (e >= 31) return (uint16_t)(s | 0x7C00u);
    return (uint16_t)(s | ((uint32_t)e << 10) | (m >> 13));
}

void ffxSpdSetupLocal(uint32_t outTgXY[2], uint32_t outOff[2], uint32_t outWgMips[2], uint32_t w, uint32_t h) {
    outOff[0] = 0; outOff[1] = 0;
    uint32_t endX = (std::max(1u, w) - 1u) / 64u;
    uint32_t endY = (std::max(1u, h) - 1u) / 64u;
    outTgXY[0] = endX + 1u;
    outTgXY[1] = endY + 1u;
    outWgMips[0] = outTgXY[0] * outTgXY[1];
    uint32_t maxD = std::max(w, h);
    outWgMips[1] = std::min(12u, (uint32_t)std::floor(std::log2((double)std::max(1u, maxD))));
}

void writeImgB(std::vector<VkWriteDescriptorSet>& ws, std::vector<VkDescriptorImageInfo>& is,
               VkDescriptorSet ds, uint32_t bind, VkDescriptorType type,
               VkSampler samp, VkImageView view, VkImageLayout layout) {
    is.push_back({samp, view, layout});
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = ds; w.dstBinding = bind; w.descriptorCount = 1; w.descriptorType = type;
    ws.push_back(w);
}

void writeBufB(std::vector<VkWriteDescriptorSet>& ws, std::vector<VkDescriptorBufferInfo>& bs,
               VkDescriptorSet ds, uint32_t bind, VkDescriptorType type,
               VkBuffer buf, VkDeviceSize sz, VkDeviceSize off = 0) {
    bs.push_back({buf, off, sz});
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = ds; w.dstBinding = bind; w.descriptorCount = 1; w.descriptorType = type;
    ws.push_back(w);
}

// Safely link pImageInfo / pBufferInfo pointers right before vkUpdateDescriptorSets (after vector growth!)
void flushWrites(VkDevice dev, std::vector<VkWriteDescriptorSet>& ws,
                 const std::vector<VkDescriptorImageInfo>& is,
                 const std::vector<VkDescriptorBufferInfo>& bs) {
    size_t ii = 0, bi = 0;
    for (auto& w : ws) {
        if (w.descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER ||
            w.descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER) {
            w.pBufferInfo = &bs[bi++];
        } else {
            w.pImageInfo = &is[ii++];
        }
    }
    vkUpdateDescriptorSets(dev, (uint32_t)ws.size(), ws.data(), 0, nullptr);
}

GpuImage uploadSmallRaw(VkContext& vk, const void* data, size_t byteSz, uint32_t w, uint32_t h, VkFormat fmt) {
    GpuImage img = vk.createImage(w, h, fmt,
        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT, 1, 1, false);
    GpuBuffer st = vk.createBuffer(byteSz, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
    std::memcpy(st.mapped, data, byteSz);
    VkCommandBuffer cmd = vk.beginOneShot();
    vk.transitionImage(cmd, img.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, 1, 0, 1);
    VkBufferImageCopy r{}; r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; r.imageExtent = {w, h, 1};
    vkCmdCopyBufferToImage(cmd, st.buffer, img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
    vk.transitionImage(cmd, img.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, 1, 0, 1);
    img.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vk.endOneShot(cmd);
    vk.destroyBuffer(st);
    return img;
}

bool fmtHasStorageAndSample(VkContext& vk, VkFormat f) {
    VkFormatProperties p{};
    vkGetPhysicalDeviceFormatProperties(vk.physicalDevice, f, &p);
    const VkFormatFeatureFlags req = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    return (p.optimalTilingFeatures & req) == req;
}

void buildDepthParams(float out[4], float nearZ, float farZ, float aspect, float fovV) {
    float fQ = farZ / (nearZ - farZ);
    out[0] = -fQ;
    out[1] = fQ * nearZ;
    float cotHalf = std::cos(0.5f * fovV) / std::max(std::sin(0.5f * fovV), 1e-4f);
    out[2] = aspect / cotHalf;
    out[3] = 1.0f / cotHalf;
}

} // namespace

Vec2 FfxAndSgsr::haltonJitterPx(uint64_t frameIdx, uint32_t renderW, uint32_t outW) {
    if (renderW >= outW) return {0.0f, 0.0f};
    int phaseCount = std::max(8, (int)std::round(8.0f * std::pow((float)outW / std::max(1.0f, (float)renderW), 2.0f)));
    int idx = (int)(frameIdx % (uint64_t)phaseCount) + 1;
    return {halton(idx, 2) - 0.5f, halton(idx, 3) - 0.5f};
}

bool FfxAndSgsr::createPass(VkContext& vk, const PlatformIO& io, const char* spv,
                            const std::vector<VkDescriptorSetLayoutBinding>& bindings,
                            Pass& out, bool allocAlt) {
    VkDescriptorSetLayoutCreateInfo dci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dci.bindingCount = (uint32_t)bindings.size();
    dci.pBindings = bindings.data();
    if (vkCreateDescriptorSetLayout(vk.device, &dci, nullptr, &out.dsl) != VK_SUCCESS) return false;

    VkPipelineLayoutCreateInfo pci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pci.setLayoutCount = 1;
    pci.pSetLayouts = &out.dsl;
    if (vkCreatePipelineLayout(vk.device, &pci, nullptr, &out.pl) != VK_SUCCESS) return false;

    out.pipe = vk.createComputePipeline(io, spv, out.pl);
    if (!out.pipe) {
        APEX_LOGW("FfxAndSgsr: failed creating compute pipeline %s", spv);
        return false;
    }
    return true;
}

void FfxAndSgsr::destroyPass(VkContext& vk, Pass& p) {
    if (p.pipe) vkDestroyPipeline(vk.device, p.pipe, nullptr);
    if (p.pl) vkDestroyPipelineLayout(vk.device, p.pl, nullptr);
    if (p.dsl) vkDestroyDescriptorSetLayout(vk.device, p.dsl, nullptr);
    p = {};
}

VkDescriptorSet FfxAndSgsr::allocDs(VkDevice dev, uint32_t slot, VkDescriptorSetLayout dsl) {
    VkDescriptorSet ds = VK_NULL_HANDLE;
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = dsPool_[slot & 1u];
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &dsl;
    vkAllocateDescriptorSets(dev, &ai, &ds);
    return ds;
}

void FfxAndSgsr::barrier(VkCommandBuffer cmd, VkPipelineStageFlags src, VkPipelineStageFlags dst) {
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, src | VK_PIPELINE_STAGE_TRANSFER_BIT, dst | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
}

void FfxAndSgsr::clearImg(VkCommandBuffer cmd, VkContext& vk, GpuImage& img, float r, float g, float b, float a) {
    if (!img.image) return;
    if (img.layout != VK_IMAGE_LAYOUT_GENERAL) {
        vk.transitionImage(cmd, img.image, VK_IMAGE_ASPECT_COLOR_BIT, img.layout, VK_IMAGE_LAYOUT_GENERAL, 0, img.mipLevels, 0, 1);
        img.layout = VK_IMAGE_LAYOUT_GENERAL;
    }
    VkClearColorValue cv{}; cv.float32[0]=r; cv.float32[1]=g; cv.float32[2]=b; cv.float32[3]=a;
    VkImageSubresourceRange rng{VK_IMAGE_ASPECT_COLOR_BIT, 0, img.mipLevels, 0, 1};
    vkCmdClearColorImage(cmd, img.image, VK_IMAGE_LAYOUT_GENERAL, &cv, 1, &rng);
}

void FfxAndSgsr::clearImgU(VkCommandBuffer cmd, VkContext& vk, GpuImage& img, uint32_t v) {
    if (!img.image) return;
    if (img.layout != VK_IMAGE_LAYOUT_GENERAL) {
        vk.transitionImage(cmd, img.image, VK_IMAGE_ASPECT_COLOR_BIT, img.layout, VK_IMAGE_LAYOUT_GENERAL, 0, img.mipLevels, 0, 1);
        img.layout = VK_IMAGE_LAYOUT_GENERAL;
    }
    VkClearColorValue cv{}; cv.uint32[0]=v; cv.uint32[1]=v; cv.uint32[2]=v; cv.uint32[3]=v;
    VkImageSubresourceRange rng{VK_IMAGE_ASPECT_COLOR_BIT, 0, img.mipLevels, 0, 1};
    vkCmdClearColorImage(cmd, img.image, VK_IMAGE_LAYOUT_GENERAL, &cv, 1, &rng);
}

bool FfxAndSgsr::init(VkContext& vk, const PlatformIO& io, VkDescriptorSetLayout dslUbo) {
    // Shared point & linear clamp samplers for FidelityFX separate sampler bindings (1000 / 1001)
    auto makeSamp = [&](VkFilter f) {
        VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sci.magFilter = f; sci.minFilter = f; sci.mipmapMode = (f == VK_FILTER_LINEAR) ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.maxLod = 12.0f;
        VkSampler s = VK_NULL_HANDLE;
        vkCreateSampler(vk.device, &sci, nullptr, &s);
        return s;
    };
    sampPoint_ = makeSamp(VK_FILTER_NEAREST);
    sampLinear_ = makeSamp(VK_FILTER_LINEAR);

    VkDescriptorPoolSize poolSz[] = {
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 256},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 128},
        {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 512},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 512},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 128},
        {VK_DESCRIPTOR_TYPE_SAMPLER, 256},
    };
    for (int i = 0; i < 2; ++i) {
        VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pci.maxSets = 128;
        pci.poolSizeCount = 6;
        pci.pPoolSizes = poolSz;
        vkCreateDescriptorPool(vk.device, &pci, nullptr, &dsPool_[i]);
    }

    // Official AMD Lanczos2 LUT (128x1 R16_SNORM) + default reactive/exposure/distortion 1x1 textures
    {
        int16_t lut[128];
        for (int i = 0; i < 128; ++i) {
            float x = 2.0f * (float)i / 127.0f;
            lut[i] = (int16_t)std::round(clampf(lanczos2(x), -1.0f, 1.0f) * 32767.0f);
        }
        lanczosLut_ = uploadSmallRaw(vk, lut, sizeof(lut), 128, 1, VK_FORMAT_R16_SNORM);
        uint8_t zeroU8 = 0;
        defReactive_ = uploadSmallRaw(vk, &zeroU8, 1, 1, 1, VK_FORMAT_R8_UNORM);
        float exp0[2] = {1.0f, 1.0f};
        defExposure_ = uploadSmallRaw(vk, exp0, sizeof(exp0), 1, 1, VK_FORMAT_R32G32_SFLOAT);
        uint8_t dist0[2] = {0, 0};
        defDistortion_ = uploadSmallRaw(vk, dist0, sizeof(dist0), 1, 1, VK_FORMAT_R8G8_UNORM);
    }

    auto b = [](uint32_t idx, VkDescriptorType t) -> VkDescriptorSetLayoutBinding {
        return {idx, t, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    };
    const VkDescriptorType SAMP_C = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    const VkDescriptorType SAMP_ONLY = VK_DESCRIPTOR_TYPE_SAMPLER;
    const VkDescriptorType SRV_T = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    const VkDescriptorType UAV_T = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    const VkDescriptorType CB = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    const VkDescriptorType SRV_B = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;

    // 1) Engine motion vector generator (uses set 0 = GlobalUBO, set 1 = depth + outputs)
    {
        VkDescriptorSetLayoutBinding bs[] = {b(0, SAMP_C), b(1, UAV_T), b(2, UAV_T)};
        VkDescriptorSetLayoutCreateInfo dci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        dci.bindingCount = 3; dci.pBindings = bs;
        vkCreateDescriptorSetLayout(vk.device, &dci, nullptr, &pMv_.dsl);
        VkDescriptorSetLayout sets[2] = {dslUbo, pMv_.dsl};
        VkPipelineLayoutCreateInfo pci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pci.setLayoutCount = 2; pci.pSetLayouts = sets;
        vkCreatePipelineLayout(vk.device, &pci, nullptr, &pMv_.pl);
        pMv_.pipe = vk.createComputePipeline(io, "mv_gen.comp.spv", pMv_.pl);
        // pMv_ descriptors allocated per frame from dsPool_[slot]
    }

    // Check required storage formats per feature
    bool okSgsrFmt = vk.storageHdrSupported && vk.storageR32uiSupported && vk.imageGatherExtended;
    bool okFfxFmt  = vk.storageHdrSupported && vk.storageRg16fSupported && vk.storageR32uiSupported &&
                     vk.storageReadNoFmt && vk.storageWriteNoFmt && vk.subgroupComputeOk &&
                     fmtHasStorageAndSample(vk, VK_FORMAT_R8_UINT) &&
                     fmtHasStorageAndSample(vk, VK_FORMAT_R16G16_SINT) &&
                     fmtHasStorageAndSample(vk, VK_FORMAT_R16_SFLOAT) &&
                     fmtHasStorageAndSample(vk, VK_FORMAT_R8G8_UNORM) &&
                     fmtHasStorageAndSample(vk, VK_FORMAT_R32_SFLOAT) &&
                     fmtHasStorageAndSample(vk, VK_FORMAT_R8_UNORM);

    // 2) Official Qualcomm SGSR2 (3-pass CS)
    if (okSgsrFmt) {
        for (int i = 0; i < 2; ++i) sgsrCb_[i] = vk.createBuffer(sizeof(Sgsr2CB), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
        sgsrReady_ =
            createPass(vk, io, "sgsr2_convert.comp.spv",  {b(0,CB), b(1,SAMP_C), b(2,SAMP_C), b(3,SAMP_C), b(4,SAMP_C), b(5,UAV_T), b(6,UAV_T)}, pSgsrConv_) &&
            createPass(vk, io, "sgsr2_activate.comp.spv", {b(0,CB), b(1,SAMP_C), b(2,SAMP_C), b(3,SAMP_C), b(4,UAV_T), b(5,UAV_T)}, pSgsrAct_, true) &&
            createPass(vk, io, "sgsr2_upscale.comp.spv",  {b(0,CB), b(1,SAMP_C), b(2,SAMP_C), b(3,SAMP_C), b(4,UAV_T), b(5,UAV_T)}, pSgsrUp_, true);
        APEX_LOGI("Official Qualcomm SGSR2 (3-pass CS) ready=%d", sgsrReady_ ? 1 : 0);
    } else {
        APEX_LOGW("SGSR2 skipped: missing R32UI/RGBA16F/imageGatherExtended support");
    }

    // 3) Official AMD FidelityFX FSR 3.1.4 Upscaler (8 passes)
    if (okFfxFmt) {
        for (int i = 0; i < 2; ++i) {
            fsrCb_[i]     = vk.createBuffer(sizeof(Fsr3UpscalerCB), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
            fsrSpdCb_[i]  = vk.createBuffer(sizeof(SpdCB),          VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
            fsrRcasCb_[i] = vk.createBuffer(sizeof(RcasCB),         VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
        }
        fsrReady_ =
            createPass(vk, io, "ffx_fsr3_prepare_inputs.comp.spv",
                {b(0,SRV_T), b(1,SRV_T), b(2,SRV_T), b(3,UAV_T), b(4,UAV_T), b(5,UAV_T), b(6,UAV_T), b(7,UAV_T), b(8,CB), b(1000,SAMP_ONLY), b(1001,SAMP_ONLY)}, pFsrPrep_) &&
            createPass(vk, io, "ffx_fsr3_luma_pyramid.comp.spv",
                {b(0,SRV_T), b(1,SRV_T), b(2,UAV_T), b(3,UAV_T), b(4,UAV_T), b(5,UAV_T), b(6,UAV_T), b(7,UAV_T), b(8,UAV_T), b(9,UAV_T), b(10,UAV_T), b(11,CB), b(12,CB), b(1000,SAMP_ONLY), b(1001,SAMP_ONLY)}, pFsrLumaPyr_) &&
            createPass(vk, io, "ffx_fsr3_shading_change_pyramid.comp.spv",
                {b(0,SRV_T), b(1,SRV_T), b(2,SRV_T), b(3,SRV_T), b(4,UAV_T), b(5,UAV_T), b(6,UAV_T), b(7,UAV_T), b(8,UAV_T), b(9,UAV_T), b(10,UAV_T), b(11,CB), b(12,CB), b(1000,SAMP_ONLY), b(1001,SAMP_ONLY)}, pFsrScPyr_) &&
            createPass(vk, io, "ffx_fsr3_shading_change.comp.spv",
                {b(0,SRV_T), b(1,UAV_T), b(2,CB), b(1000,SAMP_ONLY), b(1001,SAMP_ONLY)}, pFsrSc_) &&
            createPass(vk, io, "ffx_fsr3_prepare_reactivity.comp.spv",
                {b(0,SRV_T), b(1,SRV_T), b(2,SRV_T), b(3,SRV_T), b(4,SRV_T), b(5,SRV_T), b(6,SRV_T), b(7,SRV_T), b(8,SRV_T), b(9,UAV_T), b(10,UAV_T), b(11,UAV_T), b(12,CB), b(1000,SAMP_ONLY), b(1001,SAMP_ONLY)}, pFsrReact_) &&
            createPass(vk, io, "ffx_fsr3_luma_instability.comp.spv",
                {b(0,SRV_T), b(1,SRV_T), b(2,SRV_T), b(3,SRV_T), b(4,SRV_T), b(5,SRV_T), b(6,SRV_T), b(7,UAV_T), b(8,UAV_T), b(9,CB), b(1000,SAMP_ONLY), b(1001,SAMP_ONLY)}, pFsrInstab_) &&
            createPass(vk, io, "ffx_fsr3_accumulate.comp.spv",
                {b(0,SRV_T), b(1,SRV_T), b(2,SRV_T), b(3,SRV_T), b(4,SRV_T), b(5,SRV_T), b(6,SRV_T), b(7,SRV_T), b(8,SRV_T), b(9,UAV_T), b(10,UAV_T), b(11,UAV_T), b(12,CB), b(1000,SAMP_ONLY), b(1001,SAMP_ONLY)}, pFsrAcc_) &&
            createPass(vk, io, "ffx_fsr3_rcas.comp.spv",
                {b(0,SRV_T), b(1,SRV_T), b(2,UAV_T), b(3,CB), b(4,CB), b(1000,SAMP_ONLY), b(1001,SAMP_ONLY)}, pFsrRcas_);
        APEX_LOGI("Official AMD FidelityFX FSR 3.1.4 Upscaler ready=%d", fsrReady_ ? 1 : 0);

        // 4) Official AMD FidelityFX Optical Flow v5 (7 passes) + Frame Interpolation (10 passes)
        for (int i = 0; i < 2; ++i) {
            ofCb_[i]    = vk.createBuffer(256 * 7,          VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
            ofSpdCb_[i] = vk.createBuffer(sizeof(OfSpdCB),  VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
            fiCb_[i]    = vk.createBuffer(sizeof(FiCB),     VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
            fiPyrCb_[i] = vk.createBuffer(256 * 2,          VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
        }
        fiCounters_ = vk.createBuffer(16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false);

        std::vector<VkDescriptorSetLayoutBinding> fiInpPyrB = {b(0,SRV_T), b(1,SRV_B)};
        for (uint32_t m = 0; m < 13; ++m) fiInpPyrB.push_back(b(2 + m, UAV_T));
        fiInpPyrB.push_back(b(15, CB)); fiInpPyrB.push_back(b(16, CB)); fiInpPyrB.push_back(b(1000, SAMP_ONLY));

        std::vector<VkDescriptorSetLayoutBinding> fiGmvPyrB = {b(0,SRV_T), b(1,SRV_T), b(2,SRV_B)};
        for (uint32_t m = 0; m < 13; ++m) fiGmvPyrB.push_back(b(3 + m, UAV_T));
        fiGmvPyrB.push_back(b(16, CB)); fiGmvPyrB.push_back(b(17, CB)); fiGmvPyrB.push_back(b(1000, SAMP_ONLY));

        fgReady_ = fsrReady_ &&
            createPass(vk, io, "ffx_of_prepare_luma.comp.spv",
                {b(0,SRV_T), b(1,UAV_T), b(2,CB)}, pOfPrep_) &&
            createPass(vk, io, "ffx_of_compute_luminance_pyramid.comp.spv",
                {b(0,UAV_T), b(1,UAV_T), b(2,UAV_T), b(3,UAV_T), b(4,UAV_T), b(5,UAV_T), b(6,UAV_T), b(7,CB), b(8,CB)}, pOfPyr_) &&
            createPass(vk, io, "ffx_of_generate_scd_histogram.comp.spv",
                {b(0,SRV_T), b(1,UAV_T), b(2,CB)}, pOfHist_) &&
            createPass(vk, io, "ffx_of_compute_scd_divergence.comp.spv",
                {b(0,UAV_T), b(1,UAV_T), b(2,UAV_T), b(3,UAV_T), b(4,CB)}, pOfDiv_) &&
            createPass(vk, io, "ffx_of_compute_optical_flow_advanced_v5.comp.spv",
                {b(0,SRV_T), b(1,SRV_T), b(2,UAV_T), b(3,UAV_T), b(4,CB)}, pOfAdv_) &&
            createPass(vk, io, "ffx_of_filter_optical_flow_v5.comp.spv",
                {b(0,SRV_T), b(1,UAV_T), b(2,CB)}, pOfFilt_) &&
            createPass(vk, io, "ffx_of_scale_optical_flow_advanced_v5.comp.spv",
                {b(0,SRV_T), b(1,SRV_T), b(2,SRV_T), b(3,UAV_T), b(4,UAV_T), b(5,CB)}, pOfScale_) &&
            createPass(vk, io, "ffx_fi_setup.comp.spv",
                {b(0,SRV_T), b(1,UAV_T), b(2,UAV_T), b(3,UAV_T), b(4,UAV_T), b(5,UAV_T), b(6,SRV_B), b(7,CB), b(1000,SAMP_ONLY)}, pFiSetup_) &&
            createPass(vk, io, "ffx_fi_reconstruct_and_dilate.comp.spv",
                {b(0,SRV_T), b(1,SRV_T), b(2,UAV_T), b(3,UAV_T), b(4,UAV_T), b(5,CB), b(1000,SAMP_ONLY)}, pFiRecDil_) &&
            createPass(vk, io, "ffx_fi_reconstruct_previous_depth.comp.spv",
                {b(0,SRV_T), b(1,SRV_T), b(2,SRV_T), b(3,SRV_T), b(4,UAV_T), b(5,CB), b(1000,SAMP_ONLY)}, pFiRecPrevD_) &&
            createPass(vk, io, "ffx_fi_game_motion_vector_field.comp.spv",
                {b(0,SRV_T), b(1,SRV_T), b(2,SRV_T), b(3,SRV_T), b(4,SRV_T), b(5,UAV_T), b(6,UAV_T), b(7,CB), b(1000,SAMP_ONLY)}, pFiGameMvf_) &&
            createPass(vk, io, "ffx_fi_compute_game_vector_field_inpainting_pyramid.comp.spv", fiGmvPyrB, pFiGamePyr_) &&
            createPass(vk, io, "ffx_fi_optical_flow_vector_field.comp.spv",
                {b(0,SRV_T), b(1,SRV_T), b(2,SRV_T), b(3,SRV_T), b(4,SRV_T), b(6,UAV_T), b(7,UAV_T), b(8,CB), b(1000,SAMP_ONLY)}, pFiOfMvf_) &&
            createPass(vk, io, "ffx_fi_disocclusion_mask.comp.spv",
                {b(0,SRV_T), b(1,SRV_T), b(2,SRV_T), b(3,SRV_T), b(4,SRV_T), b(5,SRV_T), b(6,SRV_T), b(7,UAV_T), b(8,CB), b(1000,SAMP_ONLY)}, pFiDisocc_) &&
            createPass(vk, io, "ffx_fi_interpolate.comp.spv",
                {b(0,SRV_T), b(1,SRV_T), b(2,SRV_T), b(3,SRV_T), b(4,SRV_T), b(5,SRV_T), b(6,SRV_T), b(7,SRV_T), b(8,SRV_B), b(9,UAV_T), b(10,CB), b(1000,SAMP_ONLY)}, pFiPass_) &&
            createPass(vk, io, "ffx_fi_compute_inpainting_pyramid.comp.spv", fiInpPyrB, pFiInpPyr_) &&
            createPass(vk, io, "ffx_fi_inpainting.comp.spv",
                {b(0,SRV_T), b(1,SRV_T), b(2,SRV_T), b(3,SRV_T), b(7,UAV_T), b(8,CB), b(1000,SAMP_ONLY)}, pFiInp_);
        if (fgReady_) {
            VkDescriptorSetLayoutBinding mb[8]{};
            for (uint32_t k = 0; k < 7; ++k) mb[k] = {k, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
            mb[7] = {7, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
            VkDescriptorSetLayoutCreateInfo dci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            dci.bindingCount = 8; dci.pBindings = mb;
            if (vkCreateDescriptorSetLayout(vk.device, &dci, nullptr, &pMfgInterp_.dsl) == VK_SUCCESS) {
                VkPushConstantRange pcr{VK_SHADER_STAGE_COMPUTE_BIT, 0, 32};
                VkPipelineLayoutCreateInfo pci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
                pci.setLayoutCount = 1; pci.pSetLayouts = &pMfgInterp_.dsl;
                pci.pushConstantRangeCount = 1; pci.pPushConstantRanges = &pcr;
                if (vkCreatePipelineLayout(vk.device, &pci, nullptr, &pMfgInterp_.pl) == VK_SUCCESS) {
                    pMfgInterp_.pipe = vk.createComputePipeline(io, "mfg_interp.comp.spv", pMfgInterp_.pl);
                }
            }
        }
        APEX_LOGI("Official AMD FidelityFX Optical Flow v5 + Frame Interpolation ready=%d (MFG=%d)", fgReady_ ? 1 : 0, pMfgInterp_.pipe ? 1 : 0);
    } else {
        APEX_LOGW("FidelityFX FSR3/FG skipped: GPU missing required storage format / subgroup support");
    }
    return true;
}

void FfxAndSgsr::destroyTargets(VkContext& vk) {
    for (auto v : fsrSpdViews_) if (v) vkDestroyImageView(vk.device, v, nullptr);
    fsrSpdViews_.clear();
    for (int i = 0; i < 2; ++i) {
        for (auto v : ofInputViews_[i]) if (v) vkDestroyImageView(vk.device, v, nullptr);
        ofInputViews_[i].clear();
    }
    for (auto v : fiInpViews_) if (v) vkDestroyImageView(vk.device, v, nullptr);
    fiInpViews_.clear();

    vk.destroyImage(ffxMv_); vk.destroyImage(sgsrVel_);
    vk.destroyImage(sgsrYCoCg_); vk.destroyImage(sgsrMda_); vk.destroyImage(sgsrMdca_);
    vk.destroyImage(sgsrLumaHist_[0]); vk.destroyImage(sgsrLumaHist_[1]);
    vk.destroyImage(sgsrHist_[0]); vk.destroyImage(sgsrHist_[1]); vk.destroyImage(sgsrOut_);

    vk.destroyImage(fsrDilDepth_); vk.destroyImage(fsrDilMv_); vk.destroyImage(fsrRecPrevD_);
    vk.destroyImage(fsrFarDepth_); vk.destroyImage(fsrFarDepthM1_);
    vk.destroyImage(fsrLuma_[0]); vk.destroyImage(fsrLuma_[1]);
    vk.destroyImage(fsrSpdMips_); vk.destroyImage(fsrSpdAtomic_); vk.destroyImage(fsrFrameInfo_);
    vk.destroyImage(fsrShadingChg_); vk.destroyImage(fsrDilReact_); vk.destroyImage(fsrNewLocks_);
    vk.destroyImage(fsrLumaHist_[0]); vk.destroyImage(fsrLumaHist_[1]); vk.destroyImage(fsrLumaInstab_);
    vk.destroyImage(fsrAccum_[0]); vk.destroyImage(fsrAccum_[1]);
    vk.destroyImage(fsrInternal_[0]); vk.destroyImage(fsrInternal_[1]);
    vk.destroyImage(fsrInter_); vk.destroyImage(fsrOut_);

    for (int i = 0; i < 2; ++i) {
        vk.destroyImage(ofInput_[i]);
        vk.destroyImage(ofVec_[i]);
        for (int l = 0; l < 7; ++l) vk.destroyImage(ofPyrVec_[i][l]);
    }
    vk.destroyImage(ofScdHist_); vk.destroyImage(ofScdPrevHist_); vk.destroyImage(ofScdTemp_);
    vk.destroyImage(ofScdOut_); vk.destroyImage(ofConf_); vk.destroyImage(ofGlobalMot_);
    vk.destroyImage(fiRecDepthInterp_); vk.destroyImage(fiGameMvfX_); vk.destroyImage(fiGameMvfY_);
    vk.destroyImage(fiOfMvfX_); vk.destroyImage(fiOfMvfY_); vk.destroyImage(fiDisocc_);
    vk.destroyImage(fiInpPyr_); vk.destroyImage(fiWorkOut_);
}

void FfxAndSgsr::resize(VkContext& vk, uint32_t renderW, uint32_t renderH, uint32_t outW, uint32_t outH) {
    if (renderW == rW_ && renderH == rH_ && outW == oW_ && outH == oH_) return;
    rW_ = std::max(64u, renderW); rH_ = std::max(64u, renderH);
    oW_ = std::max(64u, outW);    oH_ = std::max(64u, outH);
    destroyTargets(vk);

    const VkImageUsageFlags storSamp = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    auto mk = [&](uint32_t w, uint32_t h, VkFormat f, uint32_t mips = 1) {
        return vk.createImage(std::max(1u, w), std::max(1u, h), f, storSamp, VK_IMAGE_ASPECT_COLOR_BIT, mips, 1, false);
    };

    ffxMv_   = mk(rW_, rH_, VK_FORMAT_R16G16_SFLOAT);
    sgsrVel_ = mk(rW_, rH_, VK_FORMAT_R8G8B8A8_UNORM);

    if (sgsrReady_) {
        sgsrYCoCg_       = mk(rW_, rH_, VK_FORMAT_R32_UINT);
        sgsrMda_         = mk(rW_, rH_, VK_FORMAT_R16G16B16A16_SFLOAT);
        sgsrMdca_        = mk(rW_, rH_, VK_FORMAT_R16G16B16A16_SFLOAT);
        sgsrLumaHist_[0] = mk(rW_, rH_, VK_FORMAT_R32_UINT);
        sgsrLumaHist_[1] = mk(rW_, rH_, VK_FORMAT_R32_UINT);
        sgsrHist_[0]     = mk(oW_, oH_, VK_FORMAT_R16G16B16A16_SFLOAT);
        sgsrHist_[1]     = mk(oW_, oH_, VK_FORMAT_R16G16B16A16_SFLOAT);
        sgsrOut_         = mk(oW_, oH_, VK_FORMAT_R16G16B16A16_SFLOAT);
    }

    if (fsrReady_) {
        uint32_t rW2 = std::max(1u, rW_ / 2), rH2 = std::max(1u, rH_ / 2);
        uint32_t spdMips = std::min(12u, (uint32_t)std::floor(std::log2((double)std::max(rW2, rH2))) + 1u);
        fsrDilDepth_   = mk(rW_, rH_, VK_FORMAT_R32_SFLOAT);
        fsrDilMv_      = mk(rW_, rH_, VK_FORMAT_R16G16_SFLOAT);
        fsrRecPrevD_   = mk(rW_, rH_, VK_FORMAT_R32_UINT);
        fsrFarDepth_   = mk(rW_, rH_, VK_FORMAT_R16_SFLOAT);
        fsrFarDepthM1_ = mk(rW2, rH2, VK_FORMAT_R16_SFLOAT);
        fsrLuma_[0]    = mk(rW_, rH_, VK_FORMAT_R16_SFLOAT);
        fsrLuma_[1]    = mk(rW_, rH_, VK_FORMAT_R16_SFLOAT);
        fsrSpdMips_    = mk(rW2, rH2, VK_FORMAT_R16G16_SFLOAT, spdMips);
        for (uint32_t m = 0; m < 6; ++m) {
            uint32_t um = std::min(m, spdMips - 1u);
            fsrSpdViews_.push_back(vk.createImageView(fsrSpdMips_.image, VK_FORMAT_R16G16_SFLOAT, VK_IMAGE_ASPECT_COLOR_BIT, um, 1, 0, 1, false));
        }
        fsrSpdAtomic_  = mk(1, 1, VK_FORMAT_R32_UINT);
        fsrFrameInfo_  = mk(1, 1, VK_FORMAT_R32G32B32A32_SFLOAT);
        fsrShadingChg_ = mk(rW2, rH2, VK_FORMAT_R8_UNORM);
        fsrDilReact_   = mk(rW_, rH_, VK_FORMAT_R8G8B8A8_UNORM);
        fsrNewLocks_   = mk(oW_, oH_, VK_FORMAT_R8_UNORM);
        fsrLumaHist_[0]= mk(rW_, rH_, VK_FORMAT_R8G8B8A8_UNORM);
        fsrLumaHist_[1]= mk(rW_, rH_, VK_FORMAT_R8G8B8A8_UNORM);
        fsrLumaInstab_ = mk(rW_, rH_, VK_FORMAT_R16_SFLOAT);
        fsrAccum_[0]   = mk(rW_, rH_, VK_FORMAT_R8_UNORM);
        fsrAccum_[1]   = mk(rW_, rH_, VK_FORMAT_R8_UNORM);
        fsrInternal_[0]= mk(oW_, oH_, VK_FORMAT_R16G16B16A16_SFLOAT);
        fsrInternal_[1]= mk(oW_, oH_, VK_FORMAT_R16G16B16A16_SFLOAT);
        fsrInter_      = mk(oW_, oH_, VK_FORMAT_R16G16B16A16_SFLOAT);
        fsrOut_        = mk(oW_, oH_, VK_FORMAT_R16G16B16A16_SFLOAT);
    }

    if (fgReady_) {
        ofW_ = oW_; ofH_ = oH_;
        uint32_t ofMips = 7;
        for (int i = 0; i < 2; ++i) {
            ofInput_[i] = mk(ofW_, ofH_, VK_FORMAT_R8_UINT, ofMips);
            for (uint32_t m = 0; m < ofMips; ++m) {
                ofInputViews_[i].push_back(vk.createImageView(ofInput_[i].image, VK_FORMAT_R8_UINT, VK_IMAGE_ASPECT_COLOR_BIT, m, 1, 0, 1, false));
            }
            uint32_t lw = (ofW_ + 7u) / 8u, lh = (ofH_ + 7u) / 8u;
            for (int l = 0; l < 7; ++l) {
                ofVecW_[l] = std::max(1u, lw); ofVecH_[l] = std::max(1u, lh);
                ofPyrVec_[i][l] = mk(ofVecW_[l], ofVecH_[l], VK_FORMAT_R16G16_SINT);
                lw = (lw + 1u) / 2u; lh = (lh + 1u) / 2u;
            }
        }
        ofScdHist_     = mk(256 * 9, 1, VK_FORMAT_R32_UINT);
        ofScdPrevHist_ = mk(256 * 9, 1, VK_FORMAT_R32_SFLOAT);
        ofScdTemp_     = mk(3, 9, VK_FORMAT_R32_UINT);
        ofScdOut_      = mk(3, 1, VK_FORMAT_R32_UINT);
        ofConf_        = mk(1, 1, VK_FORMAT_R8_UINT);
        ofGlobalMot_   = mk(1, 1, VK_FORMAT_R32_UINT);

        fiRecDepthInterp_ = mk(rW_, rH_, VK_FORMAT_R32_UINT);
        fiGameMvfX_       = mk(rW_, rH_, VK_FORMAT_R32_UINT);
        fiGameMvfY_       = mk(rW_, rH_, VK_FORMAT_R32_UINT);
        fiOfMvfX_         = mk(rW_, rH_, VK_FORMAT_R32_UINT);
        fiOfMvfY_         = mk(rW_, rH_, VK_FORMAT_R32_UINT);
        fiDisocc_         = mk(rW_, rH_, VK_FORMAT_R8G8_UNORM);

        uint32_t oW2 = std::max(1u, oW_ / 2), oH2 = std::max(1u, oH_ / 2);
        uint32_t inpMips = std::min(13u, (uint32_t)std::floor(std::log2((double)std::max(oW2, oH2))) + 1u);
        fiInpPyr_ = mk(oW2, oH2, VK_FORMAT_R16G16B16A16_SFLOAT, inpMips);
        for (uint32_t m = 0; m < 13; ++m) {
            uint32_t um = std::min(m, inpMips - 1u);
            fiInpViews_.push_back(vk.createImageView(fiInpPyr_.image, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_ASPECT_COLOR_BIT, um, 1, 0, 1, false));
        }
        fiWorkOut_ = mk(oW_, oH_, VK_FORMAT_R16G16B16A16_SFLOAT);
    }

    needInitClear_ = true;
}

void FfxAndSgsr::recordMotionVectors(VkCommandBuffer cmd, VkContext& vk, VkDescriptorSet dsUbo, const GpuImage& depthIn) {
    if (!pMv_.pipe || !ffxMv_.image || !sgsrVel_.image) return;
    const uint32_t slot = vk.frameIdx & 1u;
    vkResetDescriptorPool(vk.device, dsPool_[slot], 0);
    if (ffxMv_.layout != VK_IMAGE_LAYOUT_GENERAL) {
        vk.transitionImage(cmd, ffxMv_.image, VK_IMAGE_ASPECT_COLOR_BIT, ffxMv_.layout, VK_IMAGE_LAYOUT_GENERAL, 0, 1, 0, 1);
        ffxMv_.layout = VK_IMAGE_LAYOUT_GENERAL;
    }
    if (sgsrVel_.layout != VK_IMAGE_LAYOUT_GENERAL) {
        vk.transitionImage(cmd, sgsrVel_.image, VK_IMAGE_ASPECT_COLOR_BIT, sgsrVel_.layout, VK_IMAGE_LAYOUT_GENERAL, 0, 1, 0, 1);
        sgsrVel_.layout = VK_IMAGE_LAYOUT_GENERAL;
    }
    VkDescriptorSet mvDs = allocDs(vk.device, slot, pMv_.dsl);
    std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
    writeImgB(ws, is, mvDs, 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, sampPoint_, depthIn.view, depthIn.layout);
    writeImgB(ws, is, mvDs, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_NULL_HANDLE, ffxMv_.view, VK_IMAGE_LAYOUT_GENERAL);
    writeImgB(ws, is, mvDs, 2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_NULL_HANDLE, sgsrVel_.view, VK_IMAGE_LAYOUT_GENERAL);
    flushWrites(vk.device, ws, is, bs);
    VkDescriptorSet sets[2] = {dsUbo, mvDs};
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pMv_.pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pMv_.pl, 0, 2, sets, 0, nullptr);
    vkCmdDispatch(cmd, (rW_ + 7u) / 8u, (rH_ + 7u) / 8u, 1);
    barrier(cmd);
}

void FfxAndSgsr::recordSgsr2Upscale(VkCommandBuffer cmd, VkContext& vk,
                                    const GpuImage& hdrIn, const GpuImage& depthIn,
                                    uint32_t renderW, uint32_t renderH, uint32_t outW, uint32_t outH,
                                    const Mat4& clipToPrevClip, Vec2 jitterPx,
                                    float camFovH, float camNear, bool reset) {
    activeOutIsSgsr_ = true;
    if (!sgsrReady_) return;
    const uint32_t slot = vk.frameIdx & 1u;
    bool doReset = reset || needInitClear_;
    if (needInitClear_) {
        clearImgU(cmd, vk, sgsrLumaHist_[0], 0);
        clearImgU(cmd, vk, sgsrLumaHist_[1], 0);
        clearImg(cmd, vk, sgsrHist_[0]);
        clearImg(cmd, vk, sgsrHist_[1]);
        clearImg(cmd, vk, sgsrYCoCg_);
        clearImg(cmd, vk, sgsrMda_);
        clearImg(cmd, vk, sgsrMdca_);
        clearImg(cmd, vk, sgsrOut_);
        needInitClear_ = false;
        barrier(cmd);
    }

    Sgsr2CB cb{};
    cb.renderSize[0] = renderW; cb.renderSize[1] = renderH;
    cb.displaySize[0] = outW;   cb.displaySize[1] = outH;
    cb.renderSizeRcp[0] = 1.0f / std::max(1u, renderW); cb.renderSizeRcp[1] = 1.0f / std::max(1u, renderH);
    cb.displaySizeRcp[0] = 1.0f / std::max(1u, outW);   cb.displaySizeRcp[1] = 1.0f / std::max(1u, outH);
    cb.jitterOffset[0] = jitterPx.x; cb.jitterOffset[1] = jitterPx.y;
    std::memcpy(cb.clipToPrevClip, clipToPrevClip.m, sizeof(float) * 16);
    cb.preExposure = 1.0f;
    cb.cameraFovAngleHor = camFovH;
    cb.cameraNear = camNear;
    cb.MinLerpContribution = 0.0f;
    cb.bSameCamera = doReset ? 0u : 1u;
    cb.reset = doReset ? 1u : 0u;
    std::memcpy(sgsrCb_[slot].mapped, &cb, sizeof(cb));

    uint32_t prev = sgsrPing_, curr = 1u - sgsrPing_;
    sgsrPing_ = curr;

    // Ensure GENERAL layouts for read/write images
    auto ensureGen = [&](GpuImage& im) {
        if (im.layout != VK_IMAGE_LAYOUT_GENERAL) {
            vk.transitionImage(cmd, im.image, VK_IMAGE_ASPECT_COLOR_BIT, im.layout, VK_IMAGE_LAYOUT_GENERAL, 0, im.mipLevels, 0, 1);
            im.layout = VK_IMAGE_LAYOUT_GENERAL;
        }
    };
    ensureGen(sgsrYCoCg_); ensureGen(sgsrMda_); ensureGen(sgsrMdca_);
    ensureGen(sgsrLumaHist_[0]); ensureGen(sgsrLumaHist_[1]);
    ensureGen(sgsrHist_[0]); ensureGen(sgsrHist_[1]); ensureGen(sgsrOut_);

    // Pass 1: Official SGSR2 Convert
    {
        VkDescriptorSet ds_pSgsrConv_ = allocDs(vk.device, slot, pSgsrConv_.dsl);
        std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
        writeBufB(ws, bs, ds_pSgsrConv_, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, sgsrCb_[slot].buffer, sizeof(Sgsr2CB));
        writeImgB(ws, is, ds_pSgsrConv_, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, sampLinear_, hdrIn.view, hdrIn.layout);
        writeImgB(ws, is, ds_pSgsrConv_, 2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, sampLinear_, hdrIn.view, hdrIn.layout);
        writeImgB(ws, is, ds_pSgsrConv_, 3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, sampPoint_,  depthIn.view, depthIn.layout);
        writeImgB(ws, is, ds_pSgsrConv_, 4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, sampPoint_,  sgsrVel_.view, sgsrVel_.layout);
        writeImgB(ws, is, ds_pSgsrConv_, 5, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_NULL_HANDLE, sgsrYCoCg_.view, VK_IMAGE_LAYOUT_GENERAL);
        writeImgB(ws, is, ds_pSgsrConv_, 6, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_NULL_HANDLE, sgsrMda_.view, VK_IMAGE_LAYOUT_GENERAL);
        flushWrites(vk.device, ws, is, bs);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pSgsrConv_.pipe);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pSgsrConv_.pl, 0, 1, &ds_pSgsrConv_, 0, nullptr);
        vkCmdDispatch(cmd, (renderW + 7u) / 8u, (renderH + 7u) / 8u, 1);
        barrier(cmd);
    }

    // Pass 2: Official SGSR2 Activate
    {
        VkDescriptorSet ds = allocDs(vk.device, slot, pSgsrAct_.dsl);
        std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
        writeBufB(ws, bs, ds, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, sgsrCb_[slot].buffer, sizeof(Sgsr2CB));
        writeImgB(ws, is, ds, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, sampPoint_,  sgsrLumaHist_[prev].view, VK_IMAGE_LAYOUT_GENERAL);
        writeImgB(ws, is, ds, 2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, sampLinear_, sgsrMda_.view, VK_IMAGE_LAYOUT_GENERAL);
        writeImgB(ws, is, ds, 3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, sampPoint_,  sgsrYCoCg_.view, VK_IMAGE_LAYOUT_GENERAL);
        writeImgB(ws, is, ds, 4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_NULL_HANDLE, sgsrMdca_.view, VK_IMAGE_LAYOUT_GENERAL);
        writeImgB(ws, is, ds, 5, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_NULL_HANDLE, sgsrLumaHist_[curr].view, VK_IMAGE_LAYOUT_GENERAL);
        flushWrites(vk.device, ws, is, bs);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pSgsrAct_.pipe);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pSgsrAct_.pl, 0, 1, &ds, 0, nullptr);
        vkCmdDispatch(cmd, (renderW + 7u) / 8u, (renderH + 7u) / 8u, 1);
        barrier(cmd);
    }

    // Pass 3: Official SGSR2 Upscale
    {
        VkDescriptorSet ds = allocDs(vk.device, slot, pSgsrUp_.dsl);
        std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
        writeBufB(ws, bs, ds, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, sgsrCb_[slot].buffer, sizeof(Sgsr2CB));
        writeImgB(ws, is, ds, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, sampLinear_, sgsrHist_[prev].view, VK_IMAGE_LAYOUT_GENERAL);
        writeImgB(ws, is, ds, 2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, sampLinear_, sgsrMdca_.view, VK_IMAGE_LAYOUT_GENERAL);
        writeImgB(ws, is, ds, 3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, sampPoint_,  sgsrYCoCg_.view, VK_IMAGE_LAYOUT_GENERAL);
        writeImgB(ws, is, ds, 4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_NULL_HANDLE, sgsrHist_[curr].view, VK_IMAGE_LAYOUT_GENERAL);
        writeImgB(ws, is, ds, 5, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_NULL_HANDLE, sgsrOut_.view, VK_IMAGE_LAYOUT_GENERAL);
        flushWrites(vk.device, ws, is, bs);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pSgsrUp_.pipe);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pSgsrUp_.pl, 0, 1, &ds, 0, nullptr);
        vkCmdDispatch(cmd, (outW + 7u) / 8u, (outH + 7u) / 8u, 1);
        barrier(cmd);
    }
    vk.transitionImage(cmd, sgsrOut_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, 1, 0, 1);
    sgsrOut_.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
}

void FfxAndSgsr::recordFsr3Upscale(VkCommandBuffer cmd, VkContext& vk,
                                   const GpuImage& hdrIn, const GpuImage& depthIn,
                                   uint32_t renderW, uint32_t renderH, uint32_t outW, uint32_t outH,
                                   Vec2 jitterPx, float camFovV, float camNear, float camFar,
                                   float dtSec, float sharpness01, bool reset) {
    activeOutIsSgsr_ = false;
    if (!fsrReady_) return;
    const uint32_t slot = vk.frameIdx & 1u;
    bool doReset = reset || needInitClear_;

    auto eg = [&](GpuImage& im) {
        if (im.layout != VK_IMAGE_LAYOUT_GENERAL) {
            vk.transitionImage(cmd, im.image, VK_IMAGE_ASPECT_COLOR_BIT, im.layout, VK_IMAGE_LAYOUT_GENERAL, 0, im.mipLevels, 0, 1);
            im.layout = VK_IMAGE_LAYOUT_GENERAL;
        }
    };
    eg(fsrDilDepth_); eg(fsrDilMv_); eg(fsrRecPrevD_); eg(fsrFarDepth_); eg(fsrFarDepthM1_);
    eg(fsrLuma_[0]); eg(fsrLuma_[1]); eg(fsrSpdMips_); eg(fsrSpdAtomic_); eg(fsrFrameInfo_);
    eg(fsrShadingChg_); eg(fsrDilReact_); eg(fsrNewLocks_);
    eg(fsrLumaHist_[0]); eg(fsrLumaHist_[1]); eg(fsrLumaInstab_);
    eg(fsrAccum_[0]); eg(fsrAccum_[1]); eg(fsrInternal_[0]); eg(fsrInternal_[1]); eg(fsrInter_); eg(fsrOut_);

    if (doReset) {
        clearImg(cmd, vk, fsrAccum_[0]); clearImg(cmd, vk, fsrAccum_[1]);
        clearImg(cmd, vk, fsrInternal_[0]); clearImg(cmd, vk, fsrInternal_[1]);
        clearImg(cmd, vk, fsrLuma_[0]);  clearImg(cmd, vk, fsrLuma_[1]);
        clearImg(cmd, vk, fsrLumaHist_[0]); clearImg(cmd, vk, fsrLumaHist_[1]);
        clearImg(cmd, vk, fsrSpdMips_);
        clearImg(cmd, vk, fsrFrameInfo_, -1.0f, 1.0f, 0.0f, 0.0f);
        needInitClear_ = false;
    }
    clearImgU(cmd, vk, fsrRecPrevD_, 0x3F800000u); // 1.0f bit pattern (non-inverted far depth)
    clearImgU(cmd, vk, fsrSpdAtomic_, 0u);
    barrier(cmd);

    static Vec2 sPrevJit{0.0f, 0.0f};
    uint32_t prev = fsrPing_, curr = 1u - fsrPing_;
    fsrPing_ = curr;
    frameIdx_++;

    Fsr3UpscalerCB cb{};
    cb.iRenderSize[0] = (int32_t)renderW; cb.iRenderSize[1] = (int32_t)renderH;
    cb.iPreviousFrameRenderSize[0] = (int32_t)renderW; cb.iPreviousFrameRenderSize[1] = (int32_t)renderH;
    cb.iUpscaleSize[0] = (int32_t)outW; cb.iUpscaleSize[1] = (int32_t)outH;
    cb.iPreviousFrameUpscaleSize[0] = (int32_t)outW; cb.iPreviousFrameUpscaleSize[1] = (int32_t)outH;
    cb.iMaxRenderSize[0] = (int32_t)renderW; cb.iMaxRenderSize[1] = (int32_t)renderH;
    cb.iMaxUpscaleSize[0] = (int32_t)outW; cb.iMaxUpscaleSize[1] = (int32_t)outH;
    buildDepthParams(cb.fDeviceToViewDepth, camNear, camFar, (float)renderW / std::max(1.0f, (float)renderH), camFovV);
    cb.fJitter[0] = jitterPx.x; cb.fJitter[1] = jitterPx.y;
    cb.fPreviousFrameJitter[0] = sPrevJit.x; cb.fPreviousFrameJitter[1] = sPrevJit.y;
    sPrevJit = jitterPx;
    // Our ffxMv_ is already in UV-space (prevUV - currUV) -> fMotionVectorScale = (1, 1)
    cb.fMotionVectorScale[0] = 1.0f; cb.fMotionVectorScale[1] = 1.0f;
    cb.fDownscaleFactor[0] = (float)renderW / std::max(1.0f, (float)outW);
    cb.fDownscaleFactor[1] = (float)renderH / std::max(1.0f, (float)outH);
    cb.fTanHalfFOV = std::tan(0.5f * camFovV);
    cb.fJitterSequenceLength = std::max(8.0f, std::round(8.0f * std::pow((float)outW / std::max(1.0f, (float)renderW), 2.0f)));
    cb.fDeltaTime = clampf(dtSec * 1000.0f, 1.0f, 100.0f);
    cb.fDeltaPreExposure = 1.0f;
    cb.fViewSpaceToMetersFactor = 1.0f;
    cb.fFrameIndex = (float)frameIdx_;
    cb.fVelocityFactor = 1.0f;
    cb.fReactivenessScale = 1.0f;
    cb.fShadingChangeScale = 1.0f;
    cb.fAccumulationAddedPerFrame = 1.0f / 3.0f;
    cb.fMinDisocclusionAccumulation = -1.0f / 3.0f;
    cb.fTcScale = 1.0f; cb.fReactiveScale = 1.0f; cb.fReactiveMax = 0.9f;
    std::memcpy(fsrCb_[slot].mapped, &cb, sizeof(cb));

    uint32_t tgXY[2], off[2], wgMips[2];
    ffxSpdSetupLocal(tgXY, off, wgMips, renderW, renderH);
    SpdCB spd{};
    spd.mips = wgMips[1]; spd.numWorkGroups = wgMips[0];
    spd.workGroupOffset[0] = off[0]; spd.workGroupOffset[1] = off[1];
    spd.renderSize[0] = renderW; spd.renderSize[1] = renderH;
    std::memcpy(fsrSpdCb_[slot].mapped, &spd, sizeof(spd));

    float sharpStops = (-2.0f * clampf(sharpness01, 0.0f, 1.0f)) + 2.0f;
    float sLin = std::exp2(-sharpStops);
    RcasCB rcas{};
    std::memcpy(&rcas.rcasConfig[0], &sLin, 4);
    uint16_t hs = floatToHalf(sLin);
    rcas.rcasConfig[1] = ((uint32_t)hs << 16) | (uint32_t)hs;
    std::memcpy(fsrRcasCb_[slot].mapped, &rcas, sizeof(rcas));

    auto addSamplers = [&](std::vector<VkWriteDescriptorSet>& ws, std::vector<VkDescriptorImageInfo>& is, VkDescriptorSet ds) {
        writeImgB(ws, is, ds, 1000, VK_DESCRIPTOR_TYPE_SAMPLER, sampPoint_, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED);
        writeImgB(ws, is, ds, 1001, VK_DESCRIPTOR_TYPE_SAMPLER, sampLinear_, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED);
    };
    const VkDescriptorType SRV_T = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    const VkDescriptorType UAV_T = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    const VkDescriptorType CB = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    const VkImageLayout GEN = VK_IMAGE_LAYOUT_GENERAL;
    const VkImageLayout SRO = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    uint32_t rGx = (renderW + 7u) / 8u, rGy = (renderH + 7u) / 8u;
    uint32_t oGx = (outW + 7u) / 8u, oGy = (outH + 7u) / 8u;

    // 1) Prepare Inputs
    {
        VkDescriptorSet ds_pFsrPrep_ = allocDs(vk.device, slot, pFsrPrep_.dsl);
        std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
        writeImgB(ws,is,ds_pFsrPrep_,0,SRV_T,VK_NULL_HANDLE,ffxMv_.view,GEN);
        writeImgB(ws,is,ds_pFsrPrep_,1,SRV_T,VK_NULL_HANDLE,depthIn.view,depthIn.layout);
        writeImgB(ws,is,ds_pFsrPrep_,2,SRV_T,VK_NULL_HANDLE,hdrIn.view,hdrIn.layout);
        writeImgB(ws,is,ds_pFsrPrep_,3,UAV_T,VK_NULL_HANDLE,fsrDilMv_.view,GEN);
        writeImgB(ws,is,ds_pFsrPrep_,4,UAV_T,VK_NULL_HANDLE,fsrDilDepth_.view,GEN);
        writeImgB(ws,is,ds_pFsrPrep_,5,UAV_T,VK_NULL_HANDLE,fsrRecPrevD_.view,GEN);
        writeImgB(ws,is,ds_pFsrPrep_,6,UAV_T,VK_NULL_HANDLE,fsrFarDepth_.view,GEN);
        writeImgB(ws,is,ds_pFsrPrep_,7,UAV_T,VK_NULL_HANDLE,fsrLuma_[curr].view,GEN);
        writeBufB(ws,bs,ds_pFsrPrep_,8,CB,fsrCb_[slot].buffer,sizeof(Fsr3UpscalerCB));
        addSamplers(ws,is,ds_pFsrPrep_);
        flushWrites(vk.device,ws,is,bs);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFsrPrep_.pipe);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFsrPrep_.pl,0,1,&ds_pFsrPrep_,0,nullptr);
        vkCmdDispatch(cmd,rGx,rGy,1); barrier(cmd);
    }
    // 2) Luma Pyramid (SPD)
    {
        VkDescriptorSet ds_pFsrLumaPyr_ = allocDs(vk.device, slot, pFsrLumaPyr_.dsl);
        std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
        writeImgB(ws,is,ds_pFsrLumaPyr_,0,SRV_T,VK_NULL_HANDLE,fsrLuma_[curr].view,GEN);
        writeImgB(ws,is,ds_pFsrLumaPyr_,1,SRV_T,VK_NULL_HANDLE,fsrFarDepth_.view,GEN);
        writeImgB(ws,is,ds_pFsrLumaPyr_,2,UAV_T,VK_NULL_HANDLE,fsrSpdAtomic_.view,GEN);
        writeImgB(ws,is,ds_pFsrLumaPyr_,3,UAV_T,VK_NULL_HANDLE,fsrFrameInfo_.view,GEN);
        for (uint32_t m=0;m<6;++m) writeImgB(ws,is,ds_pFsrLumaPyr_,4+m,UAV_T,VK_NULL_HANDLE,fsrSpdViews_[m],GEN);
        writeImgB(ws,is,ds_pFsrLumaPyr_,10,UAV_T,VK_NULL_HANDLE,fsrFarDepthM1_.view,GEN);
        writeBufB(ws,bs,ds_pFsrLumaPyr_,11,CB,fsrCb_[slot].buffer,sizeof(Fsr3UpscalerCB));
        writeBufB(ws,bs,ds_pFsrLumaPyr_,12,CB,fsrSpdCb_[slot].buffer,sizeof(SpdCB));
        addSamplers(ws,is,ds_pFsrLumaPyr_);
        flushWrites(vk.device,ws,is,bs);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFsrLumaPyr_.pipe);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFsrLumaPyr_.pl,0,1,&ds_pFsrLumaPyr_,0,nullptr);
        vkCmdDispatch(cmd,tgXY[0],tgXY[1],1); barrier(cmd);
    }
    // 3) Shading Change Pyramid (SPD)
    clearImgU(cmd, vk, fsrSpdAtomic_, 0u); barrier(cmd);
    {
        VkDescriptorSet ds_pFsrScPyr_ = allocDs(vk.device, slot, pFsrScPyr_.dsl);
        std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
        writeImgB(ws,is,ds_pFsrScPyr_,0,SRV_T,VK_NULL_HANDLE,fsrLuma_[curr].view,GEN);
        writeImgB(ws,is,ds_pFsrScPyr_,1,SRV_T,VK_NULL_HANDLE,fsrLuma_[prev].view,GEN);
        writeImgB(ws,is,ds_pFsrScPyr_,2,SRV_T,VK_NULL_HANDLE,fsrDilMv_.view,GEN);
        writeImgB(ws,is,ds_pFsrScPyr_,3,SRV_T,VK_NULL_HANDLE,defExposure_.view,SRO);
        writeImgB(ws,is,ds_pFsrScPyr_,4,UAV_T,VK_NULL_HANDLE,fsrSpdAtomic_.view,GEN);
        for (uint32_t m=0;m<6;++m) writeImgB(ws,is,ds_pFsrScPyr_,5+m,UAV_T,VK_NULL_HANDLE,fsrSpdViews_[m],GEN);
        writeBufB(ws,bs,ds_pFsrScPyr_,11,CB,fsrCb_[slot].buffer,sizeof(Fsr3UpscalerCB));
        writeBufB(ws,bs,ds_pFsrScPyr_,12,CB,fsrSpdCb_[slot].buffer,sizeof(SpdCB));
        addSamplers(ws,is,ds_pFsrScPyr_);
        flushWrites(vk.device,ws,is,bs);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFsrScPyr_.pipe);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFsrScPyr_.pl,0,1,&ds_pFsrScPyr_,0,nullptr);
        vkCmdDispatch(cmd,tgXY[0],tgXY[1],1); barrier(cmd);
    }
    // 4) Shading Change
    {
        VkDescriptorSet ds_pFsrSc_ = allocDs(vk.device, slot, pFsrSc_.dsl);
        std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
        writeImgB(ws,is,ds_pFsrSc_,0,SRV_T,VK_NULL_HANDLE,fsrSpdMips_.view,GEN);
        writeImgB(ws,is,ds_pFsrSc_,1,UAV_T,VK_NULL_HANDLE,fsrShadingChg_.view,GEN);
        writeBufB(ws,bs,ds_pFsrSc_,2,CB,fsrCb_[slot].buffer,sizeof(Fsr3UpscalerCB));
        addSamplers(ws,is,ds_pFsrSc_);
        flushWrites(vk.device,ws,is,bs);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFsrSc_.pipe);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFsrSc_.pl,0,1,&ds_pFsrSc_,0,nullptr);
        vkCmdDispatch(cmd,((renderW/2)+7u)/8u,((renderH/2)+7u)/8u,1); barrier(cmd);
    }
    // 5) Prepare Reactivity
    {
        VkDescriptorSet ds_pFsrReact_ = allocDs(vk.device, slot, pFsrReact_.dsl);
        std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
        writeImgB(ws,is,ds_pFsrReact_,0,SRV_T,VK_NULL_HANDLE,fsrRecPrevD_.view,GEN);
        writeImgB(ws,is,ds_pFsrReact_,1,SRV_T,VK_NULL_HANDLE,fsrDilMv_.view,GEN);
        writeImgB(ws,is,ds_pFsrReact_,2,SRV_T,VK_NULL_HANDLE,fsrDilDepth_.view,GEN);
        writeImgB(ws,is,ds_pFsrReact_,3,SRV_T,VK_NULL_HANDLE,defReactive_.view,SRO);
        writeImgB(ws,is,ds_pFsrReact_,4,SRV_T,VK_NULL_HANDLE,defReactive_.view,SRO);
        writeImgB(ws,is,ds_pFsrReact_,5,SRV_T,VK_NULL_HANDLE,fsrAccum_[prev].view,GEN);
        writeImgB(ws,is,ds_pFsrReact_,6,SRV_T,VK_NULL_HANDLE,fsrShadingChg_.view,GEN);
        writeImgB(ws,is,ds_pFsrReact_,7,SRV_T,VK_NULL_HANDLE,fsrLuma_[curr].view,GEN);
        writeImgB(ws,is,ds_pFsrReact_,8,SRV_T,VK_NULL_HANDLE,defExposure_.view,SRO);
        writeImgB(ws,is,ds_pFsrReact_,9,UAV_T,VK_NULL_HANDLE,fsrDilReact_.view,GEN);
        writeImgB(ws,is,ds_pFsrReact_,10,UAV_T,VK_NULL_HANDLE,fsrNewLocks_.view,GEN);
        writeImgB(ws,is,ds_pFsrReact_,11,UAV_T,VK_NULL_HANDLE,fsrAccum_[curr].view,GEN);
        writeBufB(ws,bs,ds_pFsrReact_,12,CB,fsrCb_[slot].buffer,sizeof(Fsr3UpscalerCB));
        addSamplers(ws,is,ds_pFsrReact_);
        flushWrites(vk.device,ws,is,bs);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFsrReact_.pipe);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFsrReact_.pl,0,1,&ds_pFsrReact_,0,nullptr);
        vkCmdDispatch(cmd,rGx,rGy,1); barrier(cmd);
    }
    // 6) Luma Instability
    {
        VkDescriptorSet ds_pFsrInstab_ = allocDs(vk.device, slot, pFsrInstab_.dsl);
        std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
        writeImgB(ws,is,ds_pFsrInstab_,0,SRV_T,VK_NULL_HANDLE,defExposure_.view,SRO);
        writeImgB(ws,is,ds_pFsrInstab_,1,SRV_T,VK_NULL_HANDLE,fsrDilReact_.view,GEN);
        writeImgB(ws,is,ds_pFsrInstab_,2,SRV_T,VK_NULL_HANDLE,fsrDilMv_.view,GEN);
        writeImgB(ws,is,ds_pFsrInstab_,3,SRV_T,VK_NULL_HANDLE,fsrFrameInfo_.view,GEN);
        writeImgB(ws,is,ds_pFsrInstab_,4,SRV_T,VK_NULL_HANDLE,fsrLumaHist_[prev].view,GEN);
        writeImgB(ws,is,ds_pFsrInstab_,5,SRV_T,VK_NULL_HANDLE,fsrFarDepthM1_.view,GEN);
        writeImgB(ws,is,ds_pFsrInstab_,6,SRV_T,VK_NULL_HANDLE,fsrLuma_[curr].view,GEN);
        writeImgB(ws,is,ds_pFsrInstab_,7,UAV_T,VK_NULL_HANDLE,fsrLumaHist_[curr].view,GEN);
        writeImgB(ws,is,ds_pFsrInstab_,8,UAV_T,VK_NULL_HANDLE,fsrLumaInstab_.view,GEN);
        writeBufB(ws,bs,ds_pFsrInstab_,9,CB,fsrCb_[slot].buffer,sizeof(Fsr3UpscalerCB));
        addSamplers(ws,is,ds_pFsrInstab_);
        flushWrites(vk.device,ws,is,bs);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFsrInstab_.pipe);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFsrInstab_.pl,0,1,&ds_pFsrInstab_,0,nullptr);
        vkCmdDispatch(cmd,rGx,rGy,1); barrier(cmd);
    }
    // 7) Accumulate (with real Lanczos2 LUT!)
    {
        VkDescriptorSet ds_pFsrAcc_ = allocDs(vk.device, slot, pFsrAcc_.dsl);
        std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
        writeImgB(ws,is,ds_pFsrAcc_,0,SRV_T,VK_NULL_HANDLE,defExposure_.view,SRO);
        writeImgB(ws,is,ds_pFsrAcc_,1,SRV_T,VK_NULL_HANDLE,fsrDilReact_.view,GEN);
        writeImgB(ws,is,ds_pFsrAcc_,2,SRV_T,VK_NULL_HANDLE,fsrDilMv_.view,GEN);
        writeImgB(ws,is,ds_pFsrAcc_,3,SRV_T,VK_NULL_HANDLE,fsrInternal_[prev].view,GEN);
        writeImgB(ws,is,ds_pFsrAcc_,4,SRV_T,VK_NULL_HANDLE,lanczosLut_.view,SRO);
        writeImgB(ws,is,ds_pFsrAcc_,5,SRV_T,VK_NULL_HANDLE,fsrFarDepthM1_.view,GEN);
        writeImgB(ws,is,ds_pFsrAcc_,6,SRV_T,VK_NULL_HANDLE,fsrLuma_[curr].view,GEN);
        writeImgB(ws,is,ds_pFsrAcc_,7,SRV_T,VK_NULL_HANDLE,fsrLumaInstab_.view,GEN);
        writeImgB(ws,is,ds_pFsrAcc_,8,SRV_T,VK_NULL_HANDLE,hdrIn.view,hdrIn.layout);
        writeImgB(ws,is,ds_pFsrAcc_,9,UAV_T,VK_NULL_HANDLE,fsrInternal_[curr].view,GEN);
        writeImgB(ws,is,ds_pFsrAcc_,10,UAV_T,VK_NULL_HANDLE,fsrInter_.view,GEN);
        writeImgB(ws,is,ds_pFsrAcc_,11,UAV_T,VK_NULL_HANDLE,fsrNewLocks_.view,GEN);
        writeBufB(ws,bs,ds_pFsrAcc_,12,CB,fsrCb_[slot].buffer,sizeof(Fsr3UpscalerCB));
        addSamplers(ws,is,ds_pFsrAcc_);
        flushWrites(vk.device,ws,is,bs);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFsrAcc_.pipe);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFsrAcc_.pl,0,1,&ds_pFsrAcc_,0,nullptr);
        vkCmdDispatch(cmd,oGx,oGy,1); barrier(cmd);
    }
    // 8) RCAS (official AMD Robust Contrast Adaptive Sharpening!)
    {
        VkDescriptorSet ds_pFsrRcas_ = allocDs(vk.device, slot, pFsrRcas_.dsl);
        std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
        writeImgB(ws,is,ds_pFsrRcas_,0,SRV_T,VK_NULL_HANDLE,defExposure_.view,SRO);
        writeImgB(ws,is,ds_pFsrRcas_,1,SRV_T,VK_NULL_HANDLE,fsrInternal_[curr].view,GEN);
        writeImgB(ws,is,ds_pFsrRcas_,2,UAV_T,VK_NULL_HANDLE,fsrOut_.view,GEN);
        writeBufB(ws,bs,ds_pFsrRcas_,3,CB,fsrCb_[slot].buffer,sizeof(Fsr3UpscalerCB));
        writeBufB(ws,bs,ds_pFsrRcas_,4,CB,fsrRcasCb_[slot].buffer,sizeof(RcasCB));
        addSamplers(ws,is,ds_pFsrRcas_);
        flushWrites(vk.device,ws,is,bs);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFsrRcas_.pipe);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFsrRcas_.pl,0,1,&ds_pFsrRcas_,0,nullptr);
        vkCmdDispatch(cmd,(outW+15u)/16u,(outH+15u)/16u,1); barrier(cmd);
    }
    vk.transitionImage(cmd, fsrOut_.image, VK_IMAGE_ASPECT_COLOR_BIT, GEN, SRO, 0, 1, 0, 1);
    fsrOut_.layout = SRO;
}

void FfxAndSgsr::recordFsr3FrameGen(VkCommandBuffer cmd, VkContext& vk,
                                    const GpuImage& prevBackbuf, const GpuImage& currBackbuf,
                                    const GpuImage& depthIn, GpuImage& outMid,
                                    uint32_t renderW, uint32_t renderH, uint32_t outW, uint32_t outH,
                                    Vec2 jitterPx, float camFovV, float camNear, float camFar,
                                    float dtSec, bool reset) {
    recordFsr3FrameGenMulti(cmd, vk, prevBackbuf, currBackbuf, depthIn, &outMid, 1,
                            renderW, renderH, outW, outH, jitterPx, camFovV, camNear, camFar, dtSec, reset);
}

void FfxAndSgsr::recordFsr3FrameGenMulti(VkCommandBuffer cmd, VkContext& vk,
                                         const GpuImage& prevBackbuf, const GpuImage& currBackbuf,
                                         const GpuImage& depthIn, GpuImage* outMids, int numInterps,
                                         uint32_t renderW, uint32_t renderH, uint32_t outW, uint32_t outH,
                                         Vec2 jitterPx, float camFovV, float camNear, float camFar,
                                         float dtSec, bool reset) {
    if (!fgReady_ || !outMids || numInterps <= 0) return;
    numInterps = std::clamp(numInterps, 1, 3);
    const uint32_t slot = vk.frameIdx & 1u;
    auto eg = [&](GpuImage& im) {
        if (im.layout != VK_IMAGE_LAYOUT_GENERAL) {
            vk.transitionImage(cmd, im.image, VK_IMAGE_ASPECT_COLOR_BIT, im.layout, VK_IMAGE_LAYOUT_GENERAL, 0, im.mipLevels, 0, 1);
            im.layout = VK_IMAGE_LAYOUT_GENERAL;
        }
    };
    for (int i = 0; i < 2; ++i) {
        eg(ofInput_[i]);
        for (int l = 0; l < 7; ++l) eg(ofPyrVec_[i][l]);
    }
    eg(ofScdHist_); eg(ofScdPrevHist_); eg(ofScdTemp_); eg(ofScdOut_); eg(ofConf_); eg(ofGlobalMot_);
    eg(fiRecDepthInterp_); eg(fiGameMvfX_); eg(fiGameMvfY_); eg(fiOfMvfX_); eg(fiOfMvfY_);
    eg(fiDisocc_); eg(fiInpPyr_); eg(fiWorkOut_);
    for (int k = 0; k < numInterps; ++k) eg(outMids[k]);
    eg(fsrDilDepth_); eg(fsrDilMv_); eg(fsrRecPrevD_);

    if (reset) {
        for (int i = 0; i < 2; ++i) {
            clearImgU(cmd, vk, ofInput_[i], 0u);
            for (int l = 0; l < 7; ++l) clearImgU(cmd, vk, ofPyrVec_[i][l], 0u);
        }
        clearImgU(cmd, vk, ofScdHist_, 0u); clearImg(cmd, vk, ofScdPrevHist_);
        clearImgU(cmd, vk, ofScdTemp_, 0u); clearImgU(cmd, vk, ofScdOut_, 0u);
        clearImgU(cmd, vk, ofConf_, 0u); clearImgU(cmd, vk, ofGlobalMot_, 0u);
    }
    vkCmdFillBuffer(cmd, fiCounters_.buffer, 0, 8, 0);
    barrier(cmd);

    uint32_t prevO = ofPing_, currO = 1u - ofPing_;
    ofPing_ = currO;

    // 1) Official AMD Optical Flow v5
    OfCB ocb{};
    ocb.iInputLumaResolution[0] = (int32_t)ofW_; ocb.iInputLumaResolution[1] = (int32_t)ofH_;
    ocb.uOpticalFlowPyramidLevel = 0;
    ocb.uOpticalFlowPyramidLevelCount = 7;
    ocb.iFrameIndex = frameIdx_;
    ocb.backbufferTransferFunction = 0; // SDR/linear sRGB
    ocb.minMaxLuminance[0] = 0.0f; ocb.minMaxLuminance[1] = 1.0f;
    for (int l = 0; l < 7; ++l) { ocb.uOpticalFlowPyramidLevel = (uint32_t)l; std::memcpy((uint8_t*)ofCb_[slot].mapped + l * 256, &ocb, sizeof(ocb)); }

    uint32_t oTg[2], oOff[2], oWg[2];
    ffxSpdSetupLocal(oTg, oOff, oWg, ofW_, ofH_);
    OfSpdCB ospd{};
    ospd.mips = oWg[1]; ospd.numWorkGroups = oWg[0];
    ospd.workGroupOffset[0] = oOff[0]; ospd.workGroupOffset[1] = oOff[1];
    ospd.numWorkGroupOpticalFlowInputPyramid = oWg[0];
    std::memcpy(ofSpdCb_[slot].mapped, &ospd, sizeof(ospd));

    const VkDescriptorType SRV_T = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    const VkDescriptorType UAV_T = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    const VkDescriptorType CB = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    const VkDescriptorType SRV_B = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    const VkImageLayout GEN = VK_IMAGE_LAYOUT_GENERAL;
    const VkImageLayout SRO = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    // OF Prepare Luma
    {
        VkDescriptorSet ds_pOfPrep_ = allocDs(vk.device, slot, pOfPrep_.dsl);
        std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
        writeImgB(ws,is,ds_pOfPrep_,0,SRV_T,VK_NULL_HANDLE,currBackbuf.view,currBackbuf.layout);
        writeImgB(ws,is,ds_pOfPrep_,1,UAV_T,VK_NULL_HANDLE,ofInputViews_[currO][0],GEN);
        writeBufB(ws,bs,ds_pOfPrep_,2,CB,ofCb_[slot].buffer,sizeof(OfCB));
        flushWrites(vk.device,ws,is,bs);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pOfPrep_.pipe);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pOfPrep_.pl,0,1,&ds_pOfPrep_,0,nullptr);
        vkCmdDispatch(cmd,(ofW_+15u)/16u,(ofH_+15u)/16u,1); barrier(cmd);
    }
    // OF Luma Pyramid
    {
        VkDescriptorSet ds_pOfPyr_ = allocDs(vk.device, slot, pOfPyr_.dsl);
        std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
        for (uint32_t m=0;m<7;++m) writeImgB(ws,is,ds_pOfPyr_,m,UAV_T,VK_NULL_HANDLE,ofInputViews_[currO][m],GEN);
        writeBufB(ws,bs,ds_pOfPyr_,7,CB,ofCb_[slot].buffer,sizeof(OfCB));
        writeBufB(ws,bs,ds_pOfPyr_,8,CB,ofSpdCb_[slot].buffer,sizeof(OfSpdCB));
        flushWrites(vk.device,ws,is,bs);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pOfPyr_.pipe);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pOfPyr_.pl,0,1,&ds_pOfPyr_,0,nullptr);
        vkCmdDispatch(cmd,oTg[0],oTg[1],1); barrier(cmd);
    }
    // OF SCD Histogram + Divergence
    {
        VkDescriptorSet ds_pOfHist_ = allocDs(vk.device, slot, pOfHist_.dsl);
        std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
        writeImgB(ws,is,ds_pOfHist_,0,SRV_T,VK_NULL_HANDLE,ofInputViews_[currO][0],GEN);
        writeImgB(ws,is,ds_pOfHist_,1,UAV_T,VK_NULL_HANDLE,ofScdHist_.view,GEN);
        writeBufB(ws,bs,ds_pOfHist_,2,CB,ofCb_[slot].buffer,sizeof(OfCB));
        flushWrites(vk.device,ws,is,bs);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pOfHist_.pipe);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pOfHist_.pl,0,1,&ds_pOfHist_,0,nullptr);
        uint32_t strataW = std::max(1u, (ofW_ / 4u) / 3u);
        vkCmdDispatch(cmd,(strataW+31u)/32u,16,9); barrier(cmd);
    }
    {
        VkDescriptorSet ds_pOfDiv_ = allocDs(vk.device, slot, pOfDiv_.dsl);
        std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
        writeImgB(ws,is,ds_pOfDiv_,0,UAV_T,VK_NULL_HANDLE,ofScdHist_.view,GEN);
        writeImgB(ws,is,ds_pOfDiv_,1,UAV_T,VK_NULL_HANDLE,ofScdPrevHist_.view,GEN);
        writeImgB(ws,is,ds_pOfDiv_,2,UAV_T,VK_NULL_HANDLE,ofScdTemp_.view,GEN);
        writeImgB(ws,is,ds_pOfDiv_,3,UAV_T,VK_NULL_HANDLE,ofScdOut_.view,GEN);
        writeBufB(ws,bs,ds_pOfDiv_,4,CB,ofCb_[slot].buffer,sizeof(OfCB));
        flushWrites(vk.device,ws,is,bs);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pOfDiv_.pipe);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pOfDiv_.pl,0,1,&ds_pOfDiv_,0,nullptr);
        vkCmdDispatch(cmd,9,3,1); barrier(cmd);
    }
    // OF Coarse-to-fine Pyramid Search (levels 6 -> 0)
    int finalOfIdx = 0;
    for (int level = 6; level >= 0; --level) {
        bool isOddLvl = (level & 1) != 0;
        int idxA = ((currO != 0) != isOddLvl) ? 1 : 0;
        int idxB = 1 - idxA;
        const VkDeviceSize ofOff = (VkDeviceSize)level * 256;

        // Search
        {
        VkDescriptorSet ds_pOfAdv_ = allocDs(vk.device, slot, pOfAdv_.dsl);
            std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
            writeImgB(ws,is,ds_pOfAdv_,0,SRV_T,VK_NULL_HANDLE,ofInputViews_[currO][level],GEN);
            writeImgB(ws,is,ds_pOfAdv_,1,SRV_T,VK_NULL_HANDLE,ofInputViews_[prevO][level],GEN);
            writeImgB(ws,is,ds_pOfAdv_,2,UAV_T,VK_NULL_HANDLE,ofPyrVec_[idxA][level].view,GEN);
            writeImgB(ws,is,ds_pOfAdv_,3,UAV_T,VK_NULL_HANDLE,ofScdOut_.view,GEN);
            writeBufB(ws,bs,ds_pOfAdv_,4,CB,ofCb_[slot].buffer,sizeof(OfCB),ofOff);
            flushWrites(vk.device,ws,is,bs);
            uint32_t lw = std::max(1u, ofW_ >> level), lh = std::max(1u, ofH_ >> level);
            uint32_t dx = (((lw + 3u) / 4u) * 16u + 63u) / 64u;
            uint32_t dy = (lh + 15u) / 16u;
            vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pOfAdv_.pipe);
            vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pOfAdv_.pl,0,1,&ds_pOfAdv_,0,nullptr);
            vkCmdDispatch(cmd,dx,dy,1); barrier(cmd);
        }
        // Filter
        {
        VkDescriptorSet ds_pOfFilt_ = allocDs(vk.device, slot, pOfFilt_.dsl);
            std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
            writeImgB(ws,is,ds_pOfFilt_,0,SRV_T,VK_NULL_HANDLE,ofPyrVec_[idxA][level].view,GEN);
            writeImgB(ws,is,ds_pOfFilt_,1,UAV_T,VK_NULL_HANDLE,ofPyrVec_[idxB][level].view,GEN);
            writeBufB(ws,bs,ds_pOfFilt_,2,CB,ofCb_[slot].buffer,sizeof(OfCB),ofOff);
            flushWrites(vk.device,ws,is,bs);
            vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pOfFilt_.pipe);
            vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pOfFilt_.pl,0,1,&ds_pOfFilt_,0,nullptr);
            vkCmdDispatch(cmd,(ofVecW_[level]+7u)/8u,(ofVecH_[level]+7u)/8u,1); barrier(cmd);
        }
        if (level > 0) {
        VkDescriptorSet ds_pOfScale_ = allocDs(vk.device, slot, pOfScale_.dsl);
            std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
            writeImgB(ws,is,ds_pOfScale_,0,SRV_T,VK_NULL_HANDLE,ofInputViews_[currO][level],GEN);
            writeImgB(ws,is,ds_pOfScale_,1,SRV_T,VK_NULL_HANDLE,ofInputViews_[prevO][level],GEN);
            writeImgB(ws,is,ds_pOfScale_,2,SRV_T,VK_NULL_HANDLE,ofPyrVec_[idxB][level].view,GEN);
            writeImgB(ws,is,ds_pOfScale_,3,UAV_T,VK_NULL_HANDLE,ofPyrVec_[idxB][level-1].view,GEN);
            writeImgB(ws,is,ds_pOfScale_,4,UAV_T,VK_NULL_HANDLE,ofScdOut_.view,GEN);
            writeBufB(ws,bs,ds_pOfScale_,5,CB,ofCb_[slot].buffer,sizeof(OfCB),ofOff);
            flushWrites(vk.device,ws,is,bs);
            vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pOfScale_.pipe);
            vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pOfScale_.pl,0,1,&ds_pOfScale_,0,nullptr);
            vkCmdDispatch(cmd,(ofVecW_[level-1]+3u)/4u,(ofVecH_[level-1]+3u)/4u,4); barrier(cmd);
        } else {
            finalOfIdx = idxB;
        }
    }

    // 2) Official AMD Frame Interpolation (10 passes!)
    FiCB fcb{};
    fcb.renderSize[0] = (int32_t)renderW; fcb.renderSize[1] = (int32_t)renderH;
    fcb.displaySize[0] = (int32_t)outW;   fcb.displaySize[1] = (int32_t)outH;
    fcb.displaySizeRcp[0] = 1.0f / std::max(1u, outW); fcb.displaySizeRcp[1] = 1.0f / std::max(1u, outH);
    fcb.cameraNear = camNear; fcb.cameraFar = camFar;
    fcb.upscalerTargetSize[0] = (int32_t)outW; fcb.upscalerTargetSize[1] = (int32_t)outH;
    fcb.Mode = 0; fcb.reset = reset ? 1 : 0;
    buildDepthParams(fcb.fDeviceToViewDepth, camNear, camFar, (float)renderW / std::max(1.0f, (float)renderH), camFovV);
    fcb.deltaTime = clampf(dtSec * 1000.0f, 1.0f, 100.0f);
    fcb.HUDLessAttachedFactor = 0;
    fcb.distortionFieldSize[0] = 1; fcb.distortionFieldSize[1] = 1;
    fcb.opticalFlowScale[0] = 1.0f / std::max(1.0f, (float)ofW_);
    fcb.opticalFlowScale[1] = 1.0f / std::max(1.0f, (float)ofH_);
    fcb.opticalFlowBlockSize = 8;
    fcb.dispatchFlags = 0;
    fcb.maxRenderSize[0] = (int32_t)renderW; fcb.maxRenderSize[1] = (int32_t)renderH;
    fcb.opticalFlowHalfResMode = 0; fcb.NumInstances = 1;
    fcb.interpolationRectBase[0] = 0; fcb.interpolationRectBase[1] = 0;
    fcb.interpolationRectSize[0] = (int32_t)outW; fcb.interpolationRectSize[1] = (int32_t)outH;
    fcb.backBufferTransferFunction = 0;
    fcb.minMaxLuminance[0] = 0.0f; fcb.minMaxLuminance[1] = 1.0f;
    fcb.fTanHalfFOV = std::tan(0.5f * camFovV);
    fcb.fJitter[0] = jitterPx.x; fcb.fJitter[1] = jitterPx.y;
    fcb.fMotionVectorScale[0] = 1.0f; fcb.fMotionVectorScale[1] = 1.0f;
    std::memcpy(fiCb_[slot].mapped, &fcb, sizeof(fcb));

    uint32_t rGx = (renderW+7u)/8u, rGy = (renderH+7u)/8u;
    uint32_t oGx = (outW+7u)/8u,    oGy = (outH+7u)/8u;
    auto addFiS = [&](std::vector<VkWriteDescriptorSet>& ws, std::vector<VkDescriptorImageInfo>& is, VkDescriptorSet ds) {
        writeImgB(ws, is, ds, 1000, VK_DESCRIPTOR_TYPE_SAMPLER, sampLinear_, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED);
    };

    // FI Setup
    {
        VkDescriptorSet ds_pFiSetup_ = allocDs(vk.device, slot, pFiSetup_.dsl);
        std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
        writeImgB(ws,is,ds_pFiSetup_,0,SRV_T,VK_NULL_HANDLE,ofScdOut_.view,GEN);
        writeImgB(ws,is,ds_pFiSetup_,1,UAV_T,VK_NULL_HANDLE,fiGameMvfX_.view,GEN);
        writeImgB(ws,is,ds_pFiSetup_,2,UAV_T,VK_NULL_HANDLE,fiGameMvfY_.view,GEN);
        writeImgB(ws,is,ds_pFiSetup_,3,UAV_T,VK_NULL_HANDLE,fiOfMvfX_.view,GEN);
        writeImgB(ws,is,ds_pFiSetup_,4,UAV_T,VK_NULL_HANDLE,fiOfMvfY_.view,GEN);
        writeImgB(ws,is,ds_pFiSetup_,5,UAV_T,VK_NULL_HANDLE,fiDisocc_.view,GEN);
        writeBufB(ws,bs,ds_pFiSetup_,6,SRV_B,fiCounters_.buffer,16);
        writeBufB(ws,bs,ds_pFiSetup_,7,CB,fiCb_[slot].buffer,sizeof(FiCB));
        addFiS(ws,is,ds_pFiSetup_);
        flushWrites(vk.device,ws,is,bs);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFiSetup_.pipe);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFiSetup_.pl,0,1,&ds_pFiSetup_,0,nullptr);
        vkCmdDispatch(cmd,rGx,rGy,1); barrier(cmd);
    }
    // FI Reconstruct & Dilate
    {
        VkDescriptorSet ds_pFiRecDil_ = allocDs(vk.device, slot, pFiRecDil_.dsl);
        std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
        writeImgB(ws,is,ds_pFiRecDil_,0,SRV_T,VK_NULL_HANDLE,ffxMv_.view,GEN);
        writeImgB(ws,is,ds_pFiRecDil_,1,SRV_T,VK_NULL_HANDLE,depthIn.view,depthIn.layout);
        writeImgB(ws,is,ds_pFiRecDil_,2,UAV_T,VK_NULL_HANDLE,fsrRecPrevD_.view,GEN);
        writeImgB(ws,is,ds_pFiRecDil_,3,UAV_T,VK_NULL_HANDLE,fsrDilMv_.view,GEN);
        writeImgB(ws,is,ds_pFiRecDil_,4,UAV_T,VK_NULL_HANDLE,fsrDilDepth_.view,GEN);
        writeBufB(ws,bs,ds_pFiRecDil_,5,CB,fiCb_[slot].buffer,sizeof(FiCB));
        addFiS(ws,is,ds_pFiRecDil_);
        flushWrites(vk.device,ws,is,bs);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFiRecDil_.pipe);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFiRecDil_.pl,0,1,&ds_pFiRecDil_,0,nullptr);
        vkCmdDispatch(cmd,rGx,rGy,1); barrier(cmd);
    }
    // FI Reconstruct Previous Depth
    clearImgU(cmd, vk, fiRecDepthInterp_, 0x3F800000u); barrier(cmd);
    {
        VkDescriptorSet ds_pFiRecPrevD_ = allocDs(vk.device, slot, pFiRecPrevD_.dsl);
        std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
        writeImgB(ws,is,ds_pFiRecPrevD_,0,SRV_T,VK_NULL_HANDLE,fsrDilMv_.view,GEN);
        writeImgB(ws,is,ds_pFiRecPrevD_,1,SRV_T,VK_NULL_HANDLE,fsrDilDepth_.view,GEN);
        writeImgB(ws,is,ds_pFiRecPrevD_,2,SRV_T,VK_NULL_HANDLE,currBackbuf.view,currBackbuf.layout);
        writeImgB(ws,is,ds_pFiRecPrevD_,3,SRV_T,VK_NULL_HANDLE,defDistortion_.view,SRO);
        writeImgB(ws,is,ds_pFiRecPrevD_,4,UAV_T,VK_NULL_HANDLE,fiRecDepthInterp_.view,GEN);
        writeBufB(ws,bs,ds_pFiRecPrevD_,5,CB,fiCb_[slot].buffer,sizeof(FiCB));
        addFiS(ws,is,ds_pFiRecPrevD_);
        flushWrites(vk.device,ws,is,bs);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFiRecPrevD_.pipe);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFiRecPrevD_.pl,0,1,&ds_pFiRecPrevD_,0,nullptr);
        vkCmdDispatch(cmd,rGx,rGy,1); barrier(cmd);
    }
    // FI Game Motion Vector Field
    {
        VkDescriptorSet ds_pFiGameMvf_ = allocDs(vk.device, slot, pFiGameMvf_.dsl);
        std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
        writeImgB(ws,is,ds_pFiGameMvf_,0,SRV_T,VK_NULL_HANDLE,fsrDilMv_.view,GEN);
        writeImgB(ws,is,ds_pFiGameMvf_,1,SRV_T,VK_NULL_HANDLE,fsrDilDepth_.view,GEN);
        writeImgB(ws,is,ds_pFiGameMvf_,2,SRV_T,VK_NULL_HANDLE,prevBackbuf.view,prevBackbuf.layout);
        writeImgB(ws,is,ds_pFiGameMvf_,3,SRV_T,VK_NULL_HANDLE,currBackbuf.view,currBackbuf.layout);
        writeImgB(ws,is,ds_pFiGameMvf_,4,SRV_T,VK_NULL_HANDLE,defDistortion_.view,SRO);
        writeImgB(ws,is,ds_pFiGameMvf_,5,UAV_T,VK_NULL_HANDLE,fiGameMvfX_.view,GEN);
        writeImgB(ws,is,ds_pFiGameMvf_,6,UAV_T,VK_NULL_HANDLE,fiGameMvfY_.view,GEN);
        writeBufB(ws,bs,ds_pFiGameMvf_,7,CB,fiCb_[slot].buffer,sizeof(FiCB));
        addFiS(ws,is,ds_pFiGameMvf_);
        flushWrites(vk.device,ws,is,bs);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFiGameMvf_.pipe);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFiGameMvf_.pl,0,1,&ds_pFiGameMvf_,0,nullptr);
        vkCmdDispatch(cmd,rGx,rGy,1); barrier(cmd);
    }
    // FI Game Vector Field Inpainting Pyramid
    uint32_t gTg[2], gOff[2], gWg[2];
    ffxSpdSetupLocal(gTg, gOff, gWg, renderW, renderH);
    InpPyrCB gpcb{gWg[1], gWg[0], {gOff[0], gOff[1]}};
    std::memcpy((uint8_t*)fiPyrCb_[slot].mapped + 0, &gpcb, sizeof(gpcb));
    {
        VkDescriptorSet ds_pFiGamePyr_ = allocDs(vk.device, slot, pFiGamePyr_.dsl);
        std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
        writeImgB(ws,is,ds_pFiGamePyr_,0,SRV_T,VK_NULL_HANDLE,fiGameMvfX_.view,GEN);
        writeImgB(ws,is,ds_pFiGamePyr_,1,SRV_T,VK_NULL_HANDLE,fiGameMvfY_.view,GEN);
        writeBufB(ws,bs,ds_pFiGamePyr_,2,SRV_B,fiCounters_.buffer,16);
        for (uint32_t m=0;m<13;++m) writeImgB(ws,is,ds_pFiGamePyr_,3+m,UAV_T,VK_NULL_HANDLE,fiInpViews_[m],GEN);
        writeBufB(ws,bs,ds_pFiGamePyr_,16,CB,fiCb_[slot].buffer,sizeof(FiCB));
        writeBufB(ws,bs,ds_pFiGamePyr_,17,CB,fiPyrCb_[slot].buffer,sizeof(InpPyrCB),0);
        addFiS(ws,is,ds_pFiGamePyr_);
        flushWrites(vk.device,ws,is,bs);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFiGamePyr_.pipe);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFiGamePyr_.pl,0,1,&ds_pFiGamePyr_,0,nullptr);
        vkCmdDispatch(cmd,gTg[0],gTg[1],1); barrier(cmd);
    }
    // FI Optical Flow Vector Field
    {
        VkDescriptorSet ds_pFiOfMvf_ = allocDs(vk.device, slot, pFiOfMvf_.dsl);
        std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
        writeImgB(ws,is,ds_pFiOfMvf_,0,SRV_T,VK_NULL_HANDLE,ofPyrVec_[finalOfIdx][0].view,GEN);
        writeImgB(ws,is,ds_pFiOfMvf_,1,SRV_T,VK_NULL_HANDLE,ofConf_.view,GEN);
        writeImgB(ws,is,ds_pFiOfMvf_,2,SRV_T,VK_NULL_HANDLE,fsrDilDepth_.view,GEN);
        writeImgB(ws,is,ds_pFiOfMvf_,3,SRV_T,VK_NULL_HANDLE,prevBackbuf.view,prevBackbuf.layout);
        writeImgB(ws,is,ds_pFiOfMvf_,4,SRV_T,VK_NULL_HANDLE,currBackbuf.view,currBackbuf.layout);
        writeImgB(ws,is,ds_pFiOfMvf_,6,UAV_T,VK_NULL_HANDLE,fiOfMvfX_.view,GEN);
        writeImgB(ws,is,ds_pFiOfMvf_,7,UAV_T,VK_NULL_HANDLE,fiOfMvfY_.view,GEN);
        writeBufB(ws,bs,ds_pFiOfMvf_,8,CB,fiCb_[slot].buffer,sizeof(FiCB));
        addFiS(ws,is,ds_pFiOfMvf_);
        flushWrites(vk.device,ws,is,bs);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFiOfMvf_.pipe);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFiOfMvf_.pl,0,1,&ds_pFiOfMvf_,0,nullptr);
        vkCmdDispatch(cmd,(ofVecW_[0]+7u)/8u,(ofVecH_[0]+7u)/8u,1); barrier(cmd);
    }
    // FI Disocclusion Mask
    {
        VkDescriptorSet ds_pFiDisocc_ = allocDs(vk.device, slot, pFiDisocc_.dsl);
        std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
        writeImgB(ws,is,ds_pFiDisocc_,0,SRV_T,VK_NULL_HANDLE,fiGameMvfX_.view,GEN);
        writeImgB(ws,is,ds_pFiDisocc_,1,SRV_T,VK_NULL_HANDLE,fiGameMvfY_.view,GEN);
        writeImgB(ws,is,ds_pFiDisocc_,2,SRV_T,VK_NULL_HANDLE,fsrRecPrevD_.view,GEN);
        writeImgB(ws,is,ds_pFiDisocc_,3,SRV_T,VK_NULL_HANDLE,fsrDilDepth_.view,GEN);
        writeImgB(ws,is,ds_pFiDisocc_,4,SRV_T,VK_NULL_HANDLE,fiRecDepthInterp_.view,GEN);
        writeImgB(ws,is,ds_pFiDisocc_,5,SRV_T,VK_NULL_HANDLE,fiInpPyr_.view,GEN);
        writeImgB(ws,is,ds_pFiDisocc_,6,SRV_T,VK_NULL_HANDLE,defDistortion_.view,SRO);
        writeImgB(ws,is,ds_pFiDisocc_,7,UAV_T,VK_NULL_HANDLE,fiDisocc_.view,GEN);
        writeBufB(ws,bs,ds_pFiDisocc_,8,CB,fiCb_[slot].buffer,sizeof(FiCB));
        addFiS(ws,is,ds_pFiDisocc_);
        flushWrites(vk.device,ws,is,bs);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFiDisocc_.pipe);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFiDisocc_.pl,0,1,&ds_pFiDisocc_,0,nullptr);
        vkCmdDispatch(cmd,rGx,rGy,1); barrier(cmd);
    }
    // FI Interpolate:
    //  - 2x (numInterps=1, k=0) & center of 4x (numInterps=3, k=1): stock unmodified AMD ffx_fi_interpolate + inpainting (t=0.50)
    //  - 3x (t=1/3, 2/3) & 4x sides (t=1/4, 3/4): mfg_interp.comp consuming AMD's real OF v5 + game MV field + disocc mask
    for (int k = 0; k < numInterps; ++k) {
        GpuImage& target = outMids[k];
        bool useStockAmd = (numInterps == 1) || (numInterps == 3 && k == 1) || (pMfgInterp_.pipe == VK_NULL_HANDLE);
        if (useStockAmd) {
            {
                VkDescriptorSet ds_pFiPass_ = allocDs(vk.device, slot, pFiPass_.dsl);
                std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
                writeImgB(ws,is,ds_pFiPass_,0,SRV_T,VK_NULL_HANDLE,fiGameMvfX_.view,GEN);
                writeImgB(ws,is,ds_pFiPass_,1,SRV_T,VK_NULL_HANDLE,fiGameMvfY_.view,GEN);
                writeImgB(ws,is,ds_pFiPass_,2,SRV_T,VK_NULL_HANDLE,fiOfMvfX_.view,GEN);
                writeImgB(ws,is,ds_pFiPass_,3,SRV_T,VK_NULL_HANDLE,fiOfMvfY_.view,GEN);
                writeImgB(ws,is,ds_pFiPass_,4,SRV_T,VK_NULL_HANDLE,prevBackbuf.view,prevBackbuf.layout);
                writeImgB(ws,is,ds_pFiPass_,5,SRV_T,VK_NULL_HANDLE,currBackbuf.view,currBackbuf.layout);
                writeImgB(ws,is,ds_pFiPass_,6,SRV_T,VK_NULL_HANDLE,fiDisocc_.view,GEN);
                writeImgB(ws,is,ds_pFiPass_,7,SRV_T,VK_NULL_HANDLE,fiInpPyr_.view,GEN);
                writeBufB(ws,bs,ds_pFiPass_,8,SRV_B,fiCounters_.buffer,16);
                writeImgB(ws,is,ds_pFiPass_,9,UAV_T,VK_NULL_HANDLE,target.view,GEN);
                writeBufB(ws,bs,ds_pFiPass_,10,CB,fiCb_[slot].buffer,sizeof(FiCB));
                addFiS(ws,is,ds_pFiPass_);
                flushWrites(vk.device,ws,is,bs);
                vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFiPass_.pipe);
                vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFiPass_.pl,0,1,&ds_pFiPass_,0,nullptr);
                vkCmdDispatch(cmd,oGx,oGy,1); barrier(cmd);
            }
            // FI Inpainting Pyramid + Inpainting -> final target in-place!
            vkCmdFillBuffer(cmd, fiCounters_.buffer, 0, 8, 0); barrier(cmd);
            uint32_t iTg[2], iOff[2], iWg[2];
            ffxSpdSetupLocal(iTg, iOff, iWg, outW, outH);
            InpPyrCB ipcb{iWg[1], iWg[0], {iOff[0], iOff[1]}};
            std::memcpy((uint8_t*)fiPyrCb_[slot].mapped + 256, &ipcb, sizeof(ipcb));
            {
                VkDescriptorSet ds_pFiInpPyr_ = allocDs(vk.device, slot, pFiInpPyr_.dsl);
                std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
                writeImgB(ws,is,ds_pFiInpPyr_,0,SRV_T,VK_NULL_HANDLE,target.view,GEN);
                writeBufB(ws,bs,ds_pFiInpPyr_,1,SRV_B,fiCounters_.buffer,16);
                for (uint32_t m=0;m<13;++m) writeImgB(ws,is,ds_pFiInpPyr_,2+m,UAV_T,VK_NULL_HANDLE,fiInpViews_[m],GEN);
                writeBufB(ws,bs,ds_pFiInpPyr_,15,CB,fiCb_[slot].buffer,sizeof(FiCB));
                writeBufB(ws,bs,ds_pFiInpPyr_,16,CB,fiPyrCb_[slot].buffer,sizeof(InpPyrCB),256);
                addFiS(ws,is,ds_pFiInpPyr_);
                flushWrites(vk.device,ws,is,bs);
                vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFiInpPyr_.pipe);
                vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFiInpPyr_.pl,0,1,&ds_pFiInpPyr_,0,nullptr);
                vkCmdDispatch(cmd,iTg[0],iTg[1],1); barrier(cmd);
            }
            {
                VkDescriptorSet ds_pFiInp_ = allocDs(vk.device, slot, pFiInp_.dsl);
                std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
                writeImgB(ws,is,ds_pFiInp_,0,SRV_T,VK_NULL_HANDLE,ofScdOut_.view,GEN);
                writeImgB(ws,is,ds_pFiInp_,1,SRV_T,VK_NULL_HANDLE,fiInpPyr_.view,GEN);
                writeImgB(ws,is,ds_pFiInp_,2,SRV_T,VK_NULL_HANDLE,currBackbuf.view,currBackbuf.layout);
                writeImgB(ws,is,ds_pFiInp_,3,SRV_T,VK_NULL_HANDLE,currBackbuf.view,currBackbuf.layout);
                writeImgB(ws,is,ds_pFiInp_,7,UAV_T,VK_NULL_HANDLE,target.view,GEN);
                writeBufB(ws,bs,ds_pFiInp_,8,CB,fiCb_[slot].buffer,sizeof(FiCB));
                addFiS(ws,is,ds_pFiInp_);
                flushWrites(vk.device,ws,is,bs);
                vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFiInp_.pipe);
                vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pFiInp_.pl,0,1,&ds_pFiInp_,0,nullptr);
                vkCmdDispatch(cmd,oGx,oGy,1); barrier(cmd);
            }
        } else {
            float t = (float)(k + 1) / (float)(numInterps + 1);
            const VkDescriptorType SAMP_C = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            VkDescriptorSet dsM = allocDs(vk.device, slot, pMfgInterp_.dsl);
            std::vector<VkWriteDescriptorSet> ws; std::vector<VkDescriptorImageInfo> is; std::vector<VkDescriptorBufferInfo> bs;
            writeImgB(ws,is,dsM,0,SAMP_C,sampPoint_,fiGameMvfX_.view,GEN);
            writeImgB(ws,is,dsM,1,SAMP_C,sampPoint_,fiGameMvfY_.view,GEN);
            writeImgB(ws,is,dsM,2,SAMP_C,sampPoint_,fiOfMvfX_.view,GEN);
            writeImgB(ws,is,dsM,3,SAMP_C,sampPoint_,fiOfMvfY_.view,GEN);
            writeImgB(ws,is,dsM,4,SAMP_C,sampLinear_,prevBackbuf.view,prevBackbuf.layout);
            writeImgB(ws,is,dsM,5,SAMP_C,sampLinear_,currBackbuf.view,currBackbuf.layout);
            writeImgB(ws,is,dsM,6,SAMP_C,sampLinear_,fiDisocc_.view,GEN);
            writeImgB(ws,is,dsM,7,UAV_T,VK_NULL_HANDLE,target.view,GEN);
            flushWrites(vk.device,ws,is,bs);
            float pc[8] = {t, (float)renderW, (float)renderH, (float)outW,
                           (float)outH, (float)ofVecW_[0], (float)ofVecH_[0], reset ? 1.0f : 0.0f};
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pMfgInterp_.pipe);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pMfgInterp_.pl, 0, 1, &dsM, 0, nullptr);
            vkCmdPushConstants(cmd, pMfgInterp_.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), pc);
            vkCmdDispatch(cmd, oGx, oGy, 1); barrier(cmd);
        }
    }
    for (int k = 0; k < numInterps; ++k) {
        vk.transitionImage(cmd, outMids[k].image, VK_IMAGE_ASPECT_COLOR_BIT, GEN, SRO, 0, 1, 0, 1);
        outMids[k].layout = SRO;
    }
}

void FfxAndSgsr::destroy(VkContext& vk) {
    destroyTargets(vk);
    destroyPass(vk, pMv_);
    destroyPass(vk, pSgsrConv_); destroyPass(vk, pSgsrAct_); destroyPass(vk, pSgsrUp_);
    destroyPass(vk, pFsrPrep_); destroyPass(vk, pFsrLumaPyr_); destroyPass(vk, pFsrScPyr_); destroyPass(vk, pFsrSc_);
    destroyPass(vk, pFsrReact_); destroyPass(vk, pFsrInstab_); destroyPass(vk, pFsrAcc_); destroyPass(vk, pFsrRcas_);
    destroyPass(vk, pOfPrep_); destroyPass(vk, pOfPyr_); destroyPass(vk, pOfHist_); destroyPass(vk, pOfDiv_);
    destroyPass(vk, pOfAdv_); destroyPass(vk, pOfFilt_); destroyPass(vk, pOfScale_);
    destroyPass(vk, pFiSetup_); destroyPass(vk, pFiRecPrevD_); destroyPass(vk, pFiRecDil_); destroyPass(vk, pFiGameMvf_);
    destroyPass(vk, pFiGamePyr_); destroyPass(vk, pFiOfMvf_); destroyPass(vk, pFiDisocc_); destroyPass(vk, pFiPass_);
    destroyPass(vk, pFiInpPyr_); destroyPass(vk, pFiInp_); destroyPass(vk, pMfgInterp_);

    for (int i = 0; i < 2; ++i) {
        vk.destroyBuffer(sgsrCb_[i]); vk.destroyBuffer(fsrCb_[i]); vk.destroyBuffer(fsrSpdCb_[i]); vk.destroyBuffer(fsrRcasCb_[i]);
        vk.destroyBuffer(ofCb_[i]); vk.destroyBuffer(ofSpdCb_[i]); vk.destroyBuffer(fiCb_[i]); vk.destroyBuffer(fiPyrCb_[i]);
        if (dsPool_[i]) { vkDestroyDescriptorPool(vk.device, dsPool_[i], nullptr); dsPool_[i] = VK_NULL_HANDLE; }
    }
    vk.destroyBuffer(fiCounters_);
    vk.destroyImage(lanczosLut_); vk.destroyImage(defReactive_); vk.destroyImage(defExposure_); vk.destroyImage(defDistortion_);
    if (sampPoint_) { vkDestroySampler(vk.device, sampPoint_, nullptr); sampPoint_ = VK_NULL_HANDLE; }
    if (sampLinear_) { vkDestroySampler(vk.device, sampLinear_, nullptr); sampLinear_ = VK_NULL_HANDLE; }
    sgsrReady_ = fsrReady_ = fgReady_ = false;
}

} // namespace apex
