#include <cstdio>
#include <algorithm>
#include "ApexRenderer.h"
#include <cstring>
#include <cmath>
#include <array>

namespace apex {

// Exact WebGL2 TOD_PRESETS (alpine_gt_3d_v2.html:1039-1120)
const TodPreset kTodPresets[4] = {
    {"GOLDEN",
     Vec3{-0.72f, 0.24f, -0.65f}.normalized(), {1.00f, 0.78f, 0.50f}, 3.10f,
     {0.10f, 0.28f, 0.62f}, {0.96f, 0.66f, 0.42f}, {0.22f, 0.19f, 0.14f}, {0.46f, 0.54f, 0.74f},
     {0.80f, 0.65f, 0.54f}, 0.00054f,
     {1.00f, 0.92f, 0.82f}, {0.28f, 0.34f, 0.50f}, 0.52f, 0.00f, 0.92f, 1.00f, 0.35f, 0.42f},
    {"ALPINE DAY",
     Vec3{ 0.42f, 0.74f, -0.52f}.normalized(), {1.00f, 0.96f, 0.88f}, 2.75f,
     {0.06f, 0.25f, 0.68f}, {0.52f, 0.72f, 0.92f}, {0.16f, 0.22f, 0.14f}, {0.44f, 0.58f, 0.82f},
     {0.56f, 0.71f, 0.88f}, 0.00062f,
     {0.98f, 0.98f, 0.99f}, {0.40f, 0.50f, 0.68f}, 0.42f, 0.00f, 0.80f, 0.95f, 0.00f, 0.18f},
    {"SUNSET",
     Vec3{ 0.78f, 0.11f, -0.61f}.normalized(), {1.00f, 0.46f, 0.22f}, 2.80f,
     {0.11f, 0.14f, 0.38f}, {0.98f, 0.42f, 0.28f}, {0.18f, 0.10f, 0.10f}, {0.42f, 0.34f, 0.56f},
     {0.68f, 0.39f, 0.35f}, 0.00105f,
     {1.00f, 0.64f, 0.42f}, {0.22f, 0.18f, 0.34f}, 0.54f, 0.18f, 1.04f, 0.88f, 1.25f, 0.48f},
    {"BLUE HOUR",
     Vec3{-0.68f, 0.03f,  0.73f}.normalized(), {0.95f, 0.48f, 0.36f}, 0.65f,
     {0.02f, 0.05f, 0.16f}, {0.18f, 0.24f, 0.42f}, {0.05f, 0.07f, 0.11f}, {0.16f, 0.22f, 0.38f},
     {0.11f, 0.15f, 0.27f}, 0.00118f,
     {0.34f, 0.30f, 0.44f}, {0.06f, 0.08f, 0.16f}, 0.48f, 0.95f, 1.28f, 0.78f, 2.60f, 0.18f},
};

const WeatherPreset kWeatherPresets[5] = {
    {"CLEAR", 0.00f, 0.00f, 1.00f, 0.00f, 1.00f, 1.00f, 0, false, false},
    {"RAIN",  0.94f, 0.00f, 1.55f, 0.38f, 0.34f, 0.84f, 1, false, false},
    {"STORM", 1.00f, 0.00f, 2.05f, 0.48f, 0.18f, 0.74f, 2, false, true },
    {"FOG",   0.26f, 0.00f, 3.25f, 0.18f, 0.68f, 0.95f, 0, false, false},
    {"SNOW",  0.22f, 0.92f, 1.65f, 0.28f, 0.74f, 0.78f, 0, true,  false},
};

bool ApexRenderer::init(VkContext& vk, const PlatformIO& io, const TrackData& track,
                        WorldMeshes& world, ForestMeshes& forest, CarMeshes& carMeshes, JetMeshes& jetMeshes,
                        const TextureSet& tex) {
    hdrFmt_ = vk.hdrSupported ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM;
    hdrColorFmt_ = (vk.hdrSupported && vk.b10g11r11Supported) ? VK_FORMAT_B10G11R11_UFLOAT_PACK32 : hdrFmt_;
    VkFormat cubeFmt = hdrColorFmt_;
    if (cubeFmt != hdrFmt_) {
        VkImageFormatProperties ifp{};
        if (vkGetPhysicalDeviceImageFormatProperties(vk.physicalDevice, cubeFmt, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT, &ifp) != VK_SUCCESS) {
            cubeFmt = hdrFmt_;
        }
    }
    gbufNormFmt_ = vk.hdrSupported ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM;
    cubeMips_ = vk.hdrMipSupported ? 6u : 1u;
    computeReady_ = vk.hdrSupported && vk.storageHdrSupported;
    vrsSupported_ = vk.vrsSupported;
    vrsAttSupported_ = vk.vrsAttachmentSupported;

    uint32_t rng = 987654u;
    auto rnd = [&]() { rng = rng * 1664525u + 1013904223u; return (float)(rng & 0xFFFFFFu) / (float)0x1000000u; };
    for (int i = 0; i < 24; ++i) {
        Vec3 s{rnd() * 2.0f - 1.0f, rnd() * 2.0f - 1.0f, rnd()};
        s = s.normalized();
        float scale = (float)(i % 12) / 12.0f;
        scale = lerpf(0.12f, 1.0f, scale * scale);
        s = s * (rnd() * scale);
        ssaoSamples_[i] = {s.x, s.y, s.z, 0.0f};
    }

    // Init pure world-space proxy buffer + HW BLAS/TLAS + conservative CPU occlusion culler
    occ_.cacheWorld(track, world.extraProxies);
    rt_.initProxyBuffer(vk, track, world);
    if (vk.rtSupported) {
        rt_.init(vk, world, forest, carMeshes, jetMeshes, tex);
    }
    // Free transient CPU vertex/index copies immediately after RT geometry SSBO packing!
    world.releaseCpuData();
    forest.releaseCpuData();
    carMeshes.releaseCpuData();
    jetMeshes.releaseCpuData();

    // Persistent Rubber Tire Skid Mark Ring Buffer (host-coherent QuantVertex + uint32 indices)
    {
        skidVb_ = vk.createBuffer(sizeof(QuantVertex) * kMaxSkidQuads * 4u, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
        skidIb_ = vk.createBuffer(sizeof(uint32_t) * kMaxSkidQuads * 6u, VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
        if (skidVb_.mapped && skidIb_.mapped) {
            std::memset(skidVb_.mapped, 0, sizeof(QuantVertex) * kMaxSkidQuads * 4u);
            auto* idxPtr = static_cast<uint32_t*>(skidIb_.mapped);
            for (uint32_t i = 0; i < kMaxSkidQuads; ++i) {
                uint32_t v = i * 4u, k = i * 6u;
                idxPtr[k+0] = v+0; idxPtr[k+1] = v+1; idxPtr[k+2] = v+2;
                idxPtr[k+3] = v+0; idxPtr[k+4] = v+2; idxPtr[k+5] = v+3;
            }
        }
    }

    // Dynamic breakable guardrail index buffer (only rewritten when brokenBarrierCount changes!)
    if (!world.railAllIndices.empty()) {
        VkDeviceSize rSz = world.railAllIndices.size() * sizeof(uint32_t);
        railDynIb_ = vk.createBuffer(rSz, VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
        if (railDynIb_.mapped) {
            std::memcpy(railDynIb_.mapped, world.railAllIndices.data(), rSz);
            railDynIdxCount_ = (uint32_t)world.railAllIndices.size();
            lastBrokenBarriers_ = 0;
        }
        railIdxScratch_.reserve(world.railAllIndices.size());
    }

    // GPU-driven Compute Particle SSBOs (4096 particles + compacted alive indices + VkDrawIndirectCommand + 256-slot spawn ring!)
    if (computeReady_) {
        partBuf_ = vk.createBuffer(sizeof(GpuParticle) * kMaxGpuParticles,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false);
        aliveIdxBuf_ = vk.createBuffer(sizeof(uint32_t) * kMaxGpuParticles,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false);
        indirectCmdBuf_ = vk.createBuffer(sizeof(uint32_t) * 4,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false);
        spawnBuf_ = vk.createBuffer(sizeof(GpuParticle) * kMaxGpuSpawns,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
        spawnScratch_.reserve(kMaxGpuSpawns);
        if (partBuf_.buffer && aliveIdxBuf_.buffer && indirectCmdBuf_.buffer && spawnBuf_.mapped) {
            VkCommandBuffer pcmd = vk.beginOneShot();
            // Fill particle pool with 0xFF (NaN/negative age < 0 -> mark dead cleanly via host copy? Wait: use -1.0f float pattern = 0xBF800000!)
            vkCmdFillBuffer(pcmd, partBuf_.buffer, 0, sizeof(GpuParticle) * kMaxGpuParticles, 0xBF800000u);
            uint32_t initCmd[4] = {6u, 0u, 0u, 0u};
            vkCmdUpdateBuffer(pcmd, indirectCmdBuf_.buffer, 0, sizeof(initCmd), initCmd);
            vk.endOneShot(pcmd);
        }
    }

    if (!createLayoutsAndDescriptors(vk)) return false;
    if (!createRenderPasses(vk)) return false;
    if (!createPipelines(vk, io)) return false;

    // Init official Qualcomm SGSR2 (3-pass CS) & official AMD FidelityFX FSR 3.1.4 (Upscaler + OF + FI + MFG)
    ffx_.init(vk, io, dslUbo_);

    uint8_t skyPx[4] = {120, 150, 200, 0};
    dummyRefl_ = vk.uploadTextureRGBA8(skyPx, 1, 1, false, false);
    dummyCube_ = vk.createImage(1, 1, VK_FORMAT_R8G8B8A8_UNORM,
        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT, 1, 6, true);
    dummyVoxel3D_ = vk.createImage3D(1, 1, 1, VK_FORMAT_R16G16B16A16_SFLOAT,
        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    if (computeReady_) {
        voxelA_ = vk.createImage3D(kVxX, kVxY, kVxZ, VK_FORMAT_R16G16B16A16_SFLOAT,
            VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
        voxelB_ = vk.createImage3D(kVxX, kVxY, kVxZ, VK_FORMAT_R16G16B16A16_SFLOAT,
            VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    }
    vxgiReady_ = (pipeVxInject_ != VK_NULL_HANDLE && pipeVxDiff_ != VK_NULL_HANDLE &&
                  voxelA_.image != VK_NULL_HANDLE && voxelB_.image != VK_NULL_HANDLE);
    gpuPartsReady_ = (pipePartSim_ != VK_NULL_HANDLE && pipePartDraw_ != VK_NULL_HANDLE &&
                      partBuf_.buffer && aliveIdxBuf_.buffer && indirectCmdBuf_.buffer && spawnBuf_.mapped);
    VkImageUsageFlags cubeUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (cubeMips_ > 1) cubeUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    envCube_ = vk.createImage(kCubeSz, kCubeSz, cubeFmt, cubeUsage, VK_IMAGE_ASPECT_COLOR_BIT, cubeMips_, 6, true);
    cubeDepth_ = vk.createImage(kCubeSz, kCubeSz, vk.depthFormat,
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, 1, 1, false, true);

    VkCommandBuffer cmd = vk.beginOneShot();
    vk.transitionImage(cmd, dummyCube_.image, VK_IMAGE_ASPECT_COLOR_BIT,
                       VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, 1, 0, 6);
    VkClearColorValue cCol{{0.35f, 0.45f, 0.62f, 1.0f}};
    VkImageSubresourceRange rng6{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 6};
    vkCmdClearColorImage(cmd, dummyCube_.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cCol, 1, &rng6);
    vk.transitionImage(cmd, dummyCube_.image, VK_IMAGE_ASPECT_COLOR_BIT,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, 1, 0, 6);
    vk.transitionImage(cmd, envCube_.image, VK_IMAGE_ASPECT_COLOR_BIT,
                       VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, cubeMips_, 0, 6);
    VkClearColorValue zCol{{0.0f, 0.0f, 0.0f, 0.0f}};
    VkImageSubresourceRange rng1{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    auto clearToRead = [&](const GpuImage& im) {
        if (!im.image) return;
        vk.transitionImage(cmd, im.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        vkCmdClearColorImage(cmd, im.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zCol, 1, &rng1);
        vk.transitionImage(cmd, im.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    };
    clearToRead(dummyVoxel3D_);
    clearToRead(voxelA_);
    clearToRead(voxelB_);
    vk.endOneShot(cmd);

    for (int f = 0; f < 6; ++f) {
        cubeFaceViews_[f] = vk.createImageView(envCube_.image, cubeFmt, VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, f, 1, false);
        VkImageView atts[2] = {cubeFaceViews_[f], cubeDepth_.view};
        VkFramebufferCreateInfo fci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fci.renderPass = rpCube_; fci.attachmentCount = 2; fci.pAttachments = atts;
        fci.width = kCubeSz; fci.height = kCubeSz; fci.layers = 1;
        vkCreateFramebuffer(vk.device, &fci, nullptr, &cubeFbs_[f]);
    }

    createTargets(vk, vk.swapExtent.width, vk.swapExtent.height, 1, 1.0f, 0);
    APEX_LOGI("ApexRenderer ready (HDR=%d R11G11B10=%d, HW-RT=%d PT=%d CS-RT=%d VXGI=%d, FSR3=%d SGSR2=%d FG=%d MFG=%d, TEX=%s)",
              vk.hdrSupported ? 1 : 0, (hdrColorFmt_ == VK_FORMAT_B10G11R11_UFLOAT_PACK32) ? 1 : 0,
              rt_.ready() ? 1 : 0, ptReady() ? 1 : 0, computeReady_ ? 1 : 0, vxgiReady_ ? 1 : 0,
              ffx_.fsr3Ready() ? 1 : 0, ffx_.sgsr2Ready() ? 1 : 0, ffx_.fgReady() ? 1 : 0, ffx_.mfgReady() ? 1 : 0,
              vk.texFormatLabel());
    return true;
}

bool ApexRenderer::createLayoutsAndDescriptors(VkContext& vk) {
    auto mkDsl = [&](const std::vector<VkDescriptorSetLayoutBinding>& b) {
        VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        ci.bindingCount = (uint32_t)b.size(); ci.pBindings = b.data();
        VkDescriptorSetLayout l = VK_NULL_HANDLE;
        vkCreateDescriptorSetLayout(vk.device, &ci, nullptr, &l);
        return l;
    };
    dslUbo_ = mkDsl({{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_ALL_GRAPHICS | VK_SHADER_STAGE_COMPUTE_BIT, nullptr}});
    auto mkTexDsl = [&](uint32_t n) {
        std::vector<VkDescriptorSetLayoutBinding> b;
        for (uint32_t i = 0; i < n; ++i) b.push_back({i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr});
        return mkDsl(b);
    };
    dslPbrTex_ = mkTexDsl(15); // 0..12 + binding 13 = uVoxelTex (3D VXGI!) + binding 14 = uBakedLightmap (<=16 Vulkan min!)
    dslInstTex_ = mkTexDsl(9); // 0..7 + binding 8 = uLeafTex (realistic leaf cutout!)
    dslToon_ = mkDsl({
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 9, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
    });
    dslPost1_ = mkTexDsl(1);
    dslPost2_ = mkTexDsl(2);
    dslPost3_ = mkTexDsl(3);
    dslPost4_ = mkTexDsl(4);

    const auto CS = VK_SHADER_STAGE_COMPUTE_BIT;
    dslRtComp_ = mkDsl({
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr}, // depth
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr}, // normal
        {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr}, // world terrainHeightTex (NO SSR!)
        {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr}, // envCube
        {4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, CS, nullptr},          // rtReflRaw out
        {5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, CS, nullptr},         // proxy SSBO (128 objs)
    });
    dslPtTrace_ = mkDsl({
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr}, // depth
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr}, // normal
        {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr}, // envCube
        {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr}, // prev spec hist
        {4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr}, // prev GI hist
        {5, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, CS, nullptr},          // out spec hist
        {6, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, CS, nullptr},          // out GI hist
    });
    dslDenoise_ = mkDsl({
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr},
        {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr},
        {3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, CS, nullptr},
    });
    dslVxInject_ = mkDsl({
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr}, // terrainHeightTex
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr}, // shadowMap
        {2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, CS, nullptr},          // voxelA out
        {3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, CS, nullptr},         // proxy SSBO (128 objs)
    });
    dslVxDiff_ = mkDsl({
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr}, // voxelA in
        {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, CS, nullptr},          // voxelB out
    });
    dslPartSim_ = mkDsl({
        {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, CS, nullptr}, // ParticleBuf
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, CS, nullptr}, // AliveIdxBuf
        {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, CS, nullptr}, // IndirectCmdBuf
        {3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, CS, nullptr}, // SpawnBuf
    });
    dslPartDraw_ = mkDsl({
        {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr}, // ParticleBuf
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr}, // AliveIdxBuf
    });

    auto mkPl = [&](const std::vector<VkDescriptorSetLayout>& sets, uint32_t pushSz, VkShaderStageFlags pStage = VK_SHADER_STAGE_ALL_GRAPHICS) {
        VkPushConstantRange pcr{pStage, 0, pushSz};
        VkPipelineLayoutCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        ci.setLayoutCount = (uint32_t)sets.size(); ci.pSetLayouts = sets.data();
        if (pushSz > 0) { ci.pushConstantRangeCount = 1; ci.pPushConstantRanges = &pcr; }
        VkPipelineLayout pl = VK_NULL_HANDLE;
        vkCreatePipelineLayout(vk.device, &ci, nullptr, &pl);
        return pl;
    };
    plPbr_ = mkPl({dslUbo_, dslPbrTex_}, sizeof(DrawPush));
    plInst_ = mkPl({dslUbo_, dslInstTex_}, sizeof(DrawPush));
    if (rt_.ready()) {
        plPbrRt_    = mkPl({dslUbo_, dslPbrTex_, rt_.dsl()}, sizeof(DrawPush));
        plInstRt_   = mkPl({dslUbo_, dslInstTex_, rt_.dsl()}, sizeof(DrawPush));
        plRtCompHw_ = mkPl({dslUbo_, dslRtComp_, rt_.dsl()}, 0, CS);
        plPtTrace_  = mkPl({dslUbo_, dslPtTrace_, rt_.dsl()}, 0, CS);
    }
    plShadow_ = mkPl({dslUbo_}, sizeof(DrawPush));
    plGbuf_ = mkPl({dslUbo_}, sizeof(DrawPush));
    plFx_ = mkPl({dslUbo_}, sizeof(DrawPush));
    plPost1_ = mkPl({dslUbo_, dslPost1_}, 16);
    plPost2_ = mkPl({dslUbo_, dslPost2_}, 16);
    plPost3_ = mkPl({dslUbo_, dslPost3_}, 16);
    plPost4_ = mkPl({dslUbo_, dslPost4_}, 16);
    plUI_ = mkPl({dslUbo_, dslPost2_}, 16);
    plToon_ = mkPl({dslUbo_, dslToon_}, sizeof(DrawPush));
    plRtComp_ = mkPl({dslUbo_, dslRtComp_}, 0, CS);
    plDenoise_ = mkPl({dslUbo_, dslDenoise_}, 16, CS);
    plVxInject_ = mkPl({dslUbo_, dslVxInject_}, 0, CS);
    plVxDiff_ = mkPl({dslVxDiff_}, 0, CS);
    plPartSim_ = mkPl({dslPartSim_}, 48, CS);
    plPartDraw_ = mkPl({dslUbo_, dslPartDraw_}, 0);

    auto allocSet = [&](VkDescriptorSetLayout l) {
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = vk.descPool; ai.descriptorSetCount = 1; ai.pSetLayouts = &l;
        VkDescriptorSet s = VK_NULL_HANDLE;
        vkAllocateDescriptorSets(vk.device, &ai, &s);
        return s;
    };
    auto mkUbo = [&](GpuBuffer& b, VkDescriptorSet& s) {
        b = vk.createBuffer(sizeof(GlobalUBO), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
        s = allocSet(dslUbo_);
        VkDescriptorBufferInfo bi{b.buffer, 0, sizeof(GlobalUBO)};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = s; w.dstBinding = 0; w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; w.pBufferInfo = &bi;
        vkUpdateDescriptorSets(vk.device, 1, &w, 0, nullptr);
    };
    for (int i = 0; i < VkContext::kMaxFramesInFlight; ++i) {
        mkUbo(uboMainBuf_[i], dsUboMain_[i]);
        mkUbo(uboReflBuf_[i], dsUboRefl_[i]);
    }
    for (int f = 0; f < 6; ++f) mkUbo(uboCubeBuf_[f], dsUboCube_[f]);

    dsPbrRoad_ = allocSet(dslPbrTex_); dsPbrConc_ = allocSet(dslPbrTex_);
    dsPbrRail_ = allocSet(dslPbrTex_); dsPbrWhite_ = allocSet(dslPbrTex_); dsPbrTrim_ = allocSet(dslPbrTex_);
    dsPbrCity_ = allocSet(dslPbrTex_); dsPbrJungle_ = allocSet(dslPbrTex_); dsPbrAirport_ = allocSet(dslPbrTex_);
    dsPbrReflSafe_ = allocSet(dslPbrTex_); dsPbrCubeSafe_ = allocSet(dslPbrTex_);
    dsInst_ = allocSet(dslInstTex_);
    dsToon_ = allocSet(dslToon_);
    dsSky_ = allocSet(dslPost2_); dsSsao_ = allocSet(dslPost3_);
    dsBlurH_ = allocSet(dslPost3_); dsBlurV_ = allocSet(dslPost3_);
    dsSsr_ = allocSet(dslPost3_); dsSsrComp_ = allocSet(dslPost1_);
    dsCloud_ = allocSet(dslPost2_); dsCloudComp_ = allocSet(dslPost1_);
    dsVol_ = allocSet(dslPost3_); dsVolComp_ = allocSet(dslPost1_);
    dsBright_ = allocSet(dslPost1_); dsBrightFsr_ = allocSet(dslPost1_); dsBrightSgsr_ = allocSet(dslPost1_);
    dsBloomH_ = allocSet(dslPost1_); dsBloomV_ = allocSet(dslPost1_);
    dsBloom2H_ = allocSet(dslPost1_); dsBloom2V_ = allocSet(dslPost1_);
    dsComp_ = allocSet(dslPost4_); dsCompFsr_ = allocSet(dslPost4_); dsCompSgsr_ = allocSet(dslPost4_);
    dsUI_ = allocSet(dslPost2_);
    dsBlitFg_[0] = allocSet(dslPost1_); dsBlitFg_[1] = allocSet(dslPost1_);
    for (int k = 0; k < 3; ++k) dsBlitMid_[k] = allocSet(dslPost1_);
    dsRtComp_ = allocSet(dslRtComp_); dsDenoise_ = allocSet(dslDenoise_);
    dsVxInject_ = allocSet(dslVxInject_); dsVxDiff_ = allocSet(dslVxDiff_);
    for (int k = 0; k < 2; ++k) {
        dsPtTrace_[k]    = allocSet(dslPtTrace_);
        dsPtDenoiseS_[k] = allocSet(dslDenoise_);
        dsPtDenoiseG_[k] = allocSet(dslDenoise_);
    }
    if (partBuf_.buffer && aliveIdxBuf_.buffer && indirectCmdBuf_.buffer && spawnBuf_.buffer) {
        dsPartSim_ = allocSet(dslPartSim_);
        dsPartDraw_ = allocSet(dslPartDraw_);
        VkDescriptorBufferInfo sBi[4] = {
            {partBuf_.buffer, 0, partBuf_.size},
            {aliveIdxBuf_.buffer, 0, aliveIdxBuf_.size},
            {indirectCmdBuf_.buffer, 0, indirectCmdBuf_.size},
            {spawnBuf_.buffer, 0, spawnBuf_.size},
        };
        VkWriteDescriptorSet sw[4]{};
        for (int i = 0; i < 4; ++i) {
            sw[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            sw[i].dstSet = dsPartSim_; sw[i].dstBinding = i; sw[i].descriptorCount = 1;
            sw[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; sw[i].pBufferInfo = &sBi[i];
        }
        vkUpdateDescriptorSets(vk.device, 4, sw, 0, nullptr);
        VkWriteDescriptorSet dw[2]{};
        for (int i = 0; i < 2; ++i) {
            dw[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            dw[i].dstSet = dsPartDraw_; dw[i].dstBinding = i; dw[i].descriptorCount = 1;
            dw[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; dw[i].pBufferInfo = &sBi[i];
        }
        vkUpdateDescriptorSets(vk.device, 2, dw, 0, nullptr);
    }
    return true;
}

bool ApexRenderer::createRenderPasses(VkContext& vk) {
    VkFormat cubeFmt = hdrColorFmt_;
    if (cubeFmt != hdrFmt_) {
        VkImageFormatProperties ifp{};
        if (vkGetPhysicalDeviceImageFormatProperties(vk.physicalDevice, cubeFmt, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT, &ifp) != VK_SUCCESS) {
            cubeFmt = hdrFmt_;
        }
    }
    rpShadow_ = vk.createRenderPass(VK_FORMAT_UNDEFINED, false, VK_IMAGE_LAYOUT_UNDEFINED,
                                    vk.depthFormat, true, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, false, true);
    rpGbuf_ = vk.createRenderPass(gbufNormFmt_, true, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                  vk.depthFormat, true, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, true);
    rpPost_ = vk.createRenderPass(hdrFmt_, true, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                  VK_FORMAT_UNDEFINED, false, VK_IMAGE_LAYOUT_UNDEFINED, true, false);
    rpHdrPost_ = vk.createRenderPass(hdrColorFmt_, true, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                     VK_FORMAT_UNDEFINED, false, VK_IMAGE_LAYOUT_UNDEFINED, true, false);
    rpHdrClear_ = vk.createRenderPassWithVrs(hdrColorFmt_, vk.depthFormat, true, true,
                                             VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_UNDEFINED);
    rpHdrLoad_ = vk.createRenderPassWithVrs(hdrColorFmt_, vk.depthFormat, false, false,
                                            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    // Keep vrsAttSupported_ synced in case RenderPass2 fell back
    vrsAttSupported_ = vk.vrsAttachmentSupported;
    // TBDR optimization: transient depth attachments in planar refl & cubemap passes use DONT_CARE storeOp!
    rpRefl_ = vk.createRenderPass(hdrColorFmt_, true, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                  vk.depthFormat, true, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, true, true,
                                  VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_UNDEFINED, true);
    rpCube_ = vk.createRenderPass(cubeFmt, true, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                  vk.depthFormat, true, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, true, true,
                                  VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_UNDEFINED, true);
    rpSceneOut_ = vk.createRenderPass(VK_FORMAT_R8G8B8A8_UNORM, true, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                      VK_FORMAT_UNDEFINED, false, VK_IMAGE_LAYOUT_UNDEFINED, true, false);
    return true;
}

bool ApexRenderer::createPipelines(VkContext& vk, const PlatformIO& io) {
    auto mk = [&](PipelineDesc d) { return vk.createPipeline(io, d); };
    const auto FF = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    pipeShadow_ = mk({rpShadow_, plShadow_, "shadow.vert.spv", nullptr, VertexLayout::Mesh3D, VK_CULL_MODE_NONE, FF, true, true, VK_COMPARE_OP_LESS, true, 1.35f, 2.25f, false, BlendMode::Opaque});
    pipeShadowInst_ = mk({rpShadow_, plShadow_, "shadow_inst.vert.spv", nullptr, VertexLayout::Instanced3D, VK_CULL_MODE_BACK_BIT, FF, true, true, VK_COMPARE_OP_LESS, true, 3.0f, 6.0f, false, BlendMode::Opaque});
    pipeGbuf_ = mk({rpGbuf_, plGbuf_, "gbuf.vert.spv", "gbuf.frag.spv", VertexLayout::Mesh3D});
    pipeGbufInst_ = mk({rpGbuf_, plGbuf_, "gbuf_inst.vert.spv", "gbuf.frag.spv", VertexLayout::Instanced3D});
    pipeSsao_ = mk({rpPost_, plPost3_, "full.vert.spv", "ssao.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, false, false});
    pipeBlur_ = mk({rpPost_, plPost3_, "full.vert.spv", "blur.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, false, false});
    pipeSsr_ = mk({rpPost_, plPost3_, "full.vert.spv", "ssr.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, false, false});
    pipeSsrComp_ = mk({rpHdrLoad_, plPost1_, "full.vert.spv", "ssr_comp.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, false, false, VK_COMPARE_OP_ALWAYS, false, 0, 0, true, BlendMode::Alpha});

    pipePbrMain_ = mk({rpHdrClear_, plPbr_, "pbr.vert.spv", "pbr.frag.spv", VertexLayout::Mesh3D});
    { PipelineDesc td{rpHdrClear_, plPbr_, "pbr.vert.spv", "pbr.frag.spv", VertexLayout::Mesh3D}; td.fragSpecMatMode = 1; pipePbrTerrain_ = mk(td); }
    pipePbrRefl_ = mk({rpRefl_, plPbr_, "pbr.vert.spv", "pbr.frag.spv", VertexLayout::Mesh3D});
    pipePbrCube_ = mk({rpCube_, plPbr_, "pbr.vert.spv", "pbr.frag.spv", VertexLayout::Mesh3D});
    { PipelineDesc wd{rpHdrLoad_, plPbr_, "pbr.vert.spv", "pbr.frag.spv", VertexLayout::Mesh3D, VK_CULL_MODE_NONE, FF, true, false, VK_COMPARE_OP_LESS, false, 0, 0, true, BlendMode::Alpha}; wd.fragSpecMatMode = 4; pipeWaterMain_ = mk(wd); }
    { PipelineDesc gd{rpHdrLoad_, plPbr_, "pbr.vert.spv", "pbr.frag.spv", VertexLayout::Mesh3D, VK_CULL_MODE_BACK_BIT, FF, true, false, VK_COMPARE_OP_LESS, false, 0, 0, true, BlendMode::Alpha}; gd.fragSpecMatMode = 3; pipeCarGlass_ = mk(gd); }
    pipeInstMain_ = mk({rpHdrClear_, plInst_, "inst.vert.spv", "inst.frag.spv", VertexLayout::Instanced3D});
    pipeInstGrass_ = mk({rpHdrClear_, plInst_, "inst.vert.spv", "inst.frag.spv", VertexLayout::Instanced3D, VK_CULL_MODE_NONE});
    pipeInstRefl_ = mk({rpRefl_, plInst_, "inst.vert.spv", "inst.frag.spv", VertexLayout::Instanced3D});
    pipeInstCube_ = mk({rpCube_, plInst_, "inst.vert.spv", "inst.frag.spv", VertexLayout::Instanced3D});

    if (rt_.ready()) {
        pipePbrMainRt_   = mk({rpHdrClear_, plPbrRt_, "pbr.vert.spv", "pbr_rt.frag.spv", VertexLayout::Mesh3D});
        pipeWaterMainRt_ = mk({rpHdrLoad_,  plPbrRt_, "pbr.vert.spv", "pbr_rt.frag.spv", VertexLayout::Mesh3D, VK_CULL_MODE_NONE, FF, true, false, VK_COMPARE_OP_LESS, false, 0, 0, true, BlendMode::Alpha});
        pipeInstMainRt_  = mk({rpHdrClear_, plInstRt_, "inst.vert.spv", "inst_rt.frag.spv", VertexLayout::Instanced3D});
        pipeInstGrassRt_ = mk({rpHdrClear_, plInstRt_, "inst.vert.spv", "inst_rt.frag.spv", VertexLayout::Instanced3D, VK_CULL_MODE_NONE});
        if (computeReady_) {
            pipeRtReflHw_  = vk.createComputePipeline(io, "rt_refl_hw.comp.spv", plRtCompHw_);
            pipePtTraceHw_ = vk.createComputePipeline(io, "pt_trace_hw.comp.spv", plPtTrace_);
        }
    }
    if (computeReady_) {
        pipeRtReflCs_  = vk.createComputePipeline(io, "rt_refl_cs.comp.spv", plRtComp_);
        pipeRtDenoise_ = vk.createComputePipeline(io, "rt_denoise.comp.spv", plDenoise_);
        pipeVxInject_  = vk.createComputePipeline(io, "voxel_inject.comp.spv", plVxInject_);
        pipeVxDiff_    = vk.createComputePipeline(io, "voxel_diffuse.comp.spv", plVxDiff_);
        pipePartSim_   = vk.createComputePipeline(io, "particles_sim.comp.spv", plPartSim_);
        pipePartDraw_  = mk({rpHdrLoad_, plPartDraw_, "particles.vert.spv", "particles.frag.spv", VertexLayout::None,
                             VK_CULL_MODE_NONE, FF, true, false, VK_COMPARE_OP_LESS, false, 0, 0, true, BlendMode::PremultAlpha, 0});
        vxgiReady_ = (pipeVxInject_ != VK_NULL_HANDLE && pipeVxDiff_ != VK_NULL_HANDLE &&
                      voxelA_.image != VK_NULL_HANDLE && voxelB_.image != VK_NULL_HANDLE);
        gpuPartsReady_ = (pipePartSim_ != VK_NULL_HANDLE && pipePartDraw_ != VK_NULL_HANDLE &&
                          partBuf_.buffer && aliveIdxBuf_.buffer && indirectCmdBuf_.buffer && spawnBuf_.mapped);
        if (!pipeRtReflCs_ || !pipeRtDenoise_) {
            APEX_LOGW("Compute RT pipelines failed; disabling compute RT.");
            computeReady_ = false;
        }
    }

    pipeSkyMain_ = mk({rpHdrClear_, plPost2_, "cloudcomp.vert.spv", "sky.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, true, false, VK_COMPARE_OP_LESS_OR_EQUAL});
    pipeSkyRefl_ = mk({rpRefl_, plPost2_, "cloudcomp.vert.spv", "sky.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, true, false, VK_COMPARE_OP_LESS_OR_EQUAL});
    pipeSkyCube_ = mk({rpCube_, plPost2_, "cloudcomp.vert.spv", "sky.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, true, false, VK_COMPARE_OP_LESS_OR_EQUAL});
    pipeCloud_ = mk({rpPost_, plPost2_, "full.vert.spv", "cloud.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, false, false});
    pipeCloudComp_ = mk({rpHdrLoad_, plPost1_, "cloudcomp.vert.spv", "copy.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, true, false, VK_COMPARE_OP_LESS_OR_EQUAL, false, 0, 0, true, BlendMode::PremultAlpha});
    pipeVolFog_ = mk({rpHdrPost_, plPost3_, "full.vert.spv", "volfog.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, false, false});
    pipeVolComp_ = mk({rpHdrLoad_, plPost1_, "full.vert.spv", "copy.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, false, false, VK_COMPARE_OP_ALWAYS, false, 0, 0, true, BlendMode::Additive});
    pipeFxAlpha_ = mk({rpHdrLoad_, plFx_, "fx.vert.spv", "fx.frag.spv", VertexLayout::Mesh3D, VK_CULL_MODE_NONE, FF, true, false, VK_COMPARE_OP_LESS, false, 0, 0, true, BlendMode::Alpha});
    pipeFxAdd_   = mk({rpHdrLoad_, plFx_, "fx.vert.spv", "fx.frag.spv", VertexLayout::Mesh3D, VK_CULL_MODE_NONE, FF, true, false, VK_COMPARE_OP_LESS, false, 0, 0, true, BlendMode::Additive});
    pipeBright_ = mk({rpHdrPost_, plPost1_, "full.vert.spv", "bright.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, false, false});
    pipeGauss_  = mk({rpHdrPost_, plPost1_, "full.vert.spv", "gauss.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, false, false});
    pipeComp_   = mk({vk.presentRenderPass, plPost4_, "full.vert.spv", "comp.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, false, false});
    pipeCompFg_ = mk({rpSceneOut_, plPost4_, "full.vert.spv", "comp.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, false, false});
    pipeBlitSwap_ = mk({vk.presentRenderPass, plPost1_, "full.vert.spv", "copy_opaque.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, false, false});
    pipeUI_ = mk({vk.presentRenderPass, plUI_, "ui.vert.spv", "ui.frag.spv", VertexLayout::UI2D, VK_CULL_MODE_NONE, FF, false, false, VK_COMPARE_OP_ALWAYS, false, 0, 0, true, BlendMode::Alpha});
    pipeToon_        = mk({rpHdrClear_, plToon_, "hoyotoon.vert.spv", "hoyotoon.frag.spv", VertexLayout::Mesh3D, VK_CULL_MODE_NONE, FF});
    pipeToonOutline_ = mk({rpHdrClear_, plToon_, "hoyotoon_outline.vert.spv", "hoyotoon_outline.frag.spv", VertexLayout::Mesh3D, VK_CULL_MODE_FRONT_BIT, FF});

    bool ok = pipeShadow_ && pipeShadowInst_ && pipeGbuf_ && pipeGbufInst_ &&
              pipeSsao_ && pipeBlur_ && pipeSsr_ && pipeSsrComp_ &&
              pipePbrMain_ && pipePbrRefl_ && pipePbrCube_ && pipeWaterMain_ &&
              pipeInstMain_ && pipeInstGrass_ && pipeInstRefl_ && pipeInstCube_ &&
              pipeSkyMain_ && pipeSkyRefl_ && pipeSkyCube_ &&
              pipeCloud_ && pipeCloudComp_ && pipeVolFog_ && pipeVolComp_ &&
              pipeFxAlpha_ && pipeFxAdd_ && pipeBright_ && pipeGauss_ &&
              pipeComp_ && pipeCompFg_ && pipeBlitSwap_ && pipeUI_;
    if (!ok) APEX_LOGE("One or more Vulkan pipelines failed to create!");
    {
        VkPhysicalDeviceProperties pdp{};
        vkGetPhysicalDeviceProperties(vk.physicalDevice, &pdp);
        tsPeriodNs_ = pdp.limits.timestampPeriod;
        if (tsPeriodNs_ > 0.0f) {
            VkQueryPoolCreateInfo qci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            qci.queryType = VK_QUERY_TYPE_TIMESTAMP;
            qci.queryCount = 16 * VkContext::kMaxFramesInFlight;
            if (vkCreateQueryPool(vk.device, &qci, nullptr, &tsQueryPool_) != VK_SUCCESS) tsQueryPool_ = VK_NULL_HANDLE;
        }
    }
    return ok;
}

static VkFramebuffer mkFb(VkDevice dev, VkRenderPass rp, const std::vector<VkImageView>& views, uint32_t w, uint32_t h) {
    VkFramebufferCreateInfo fci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fci.renderPass = rp; fci.attachmentCount = (uint32_t)views.size(); fci.pAttachments = views.data();
    fci.width = w; fci.height = h; fci.layers = 1;
    VkFramebuffer fb = VK_NULL_HANDLE;
    vkCreateFramebuffer(dev, &fci, nullptr, &fb);
    return fb;
}

void ApexRenderer::createTargets(VkContext& vk, uint32_t outW, uint32_t outH, int quality, float resScale, int upMode, bool halfResAoRefl) {
    outW_ = std::max(outW, 64u);
    outH_ = std::max(outH, 64u);
    float fScale = clampf(resScale, 0.50f, 1.00f);
    if (upMode == 0 && resScale >= 0.999f) {
        // Smart mobile cap: keeps native 2712x1220 screens at crisp 540p/720p/900p internal 3D while UI stays native!
        float maxH = (quality == 0) ? 680.0f : (quality == 1 ? 860.0f : 1080.0f);
        fScale = clampf(std::min(1.0f, maxH / std::max((float)outH_, 1.0f)), 0.50f, 1.00f);
    }
    W_ = std::max((uint32_t)std::round(outW_ * fScale), 64u);
    H_ = std::max((uint32_t)std::round(outH_ * fScale), 64u);
    uint32_t arDiv = halfResAoRefl ? 2u : 1u;
    aoW_ = std::max(W_ / arDiv, 32u); aoH_ = std::max(H_ / arDiv, 32u);
    reflW_ = std::max(W_ / arDiv, 32u); reflH_ = std::max(H_ / arDiv, 32u);
    cloudW_ = std::max(W_ / (quality >= 2 ? 3u : 4u), 32u);
    cloudH_ = std::max(H_ / (quality >= 2 ? 3u : 4u), 32u);
    bW_ = std::max(outW_ / 4, 32u); bH_ = std::max(outH_ / 4, 32u);
    b2W_ = std::max(outW_ / 8, 16u); b2H_ = std::max(outH_ / 8, 16u);
    smapSz_ = quality >= 2 ? 2048u : (quality == 1 ? 1536u : 1024u);

    shadowImg_ = vk.createImage(smapSz_, smapSz_, vk.depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
    gbufNorm_  = vk.createImage(W_, H_, gbufNormFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    gbufDepth_ = vk.createImage(W_, H_, vk.depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
    ssaoRaw_   = vk.createImage(aoW_, aoH_, hdrFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    blurH_     = vk.createImage(aoW_, aoH_, hdrFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    blurV_     = vk.createImage(aoW_, aoH_, hdrFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    reflCol_   = vk.createImage(reflW_, reflH_, hdrColorFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    reflDepth_ = vk.createImage(reflW_, reflH_, vk.depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, 1, 1, false, true);
    ssrCol_    = vk.createImage(reflW_, reflH_, hdrFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    hdrCol_    = vk.createImage(W_, H_, hdrColorFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    hdrDepth_  = vk.createImage(W_, H_, vk.depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
    if (vrsAttSupported_) {
        uint32_t vw = (W_ + vk.vrsTexelSize.width - 1u) / vk.vrsTexelSize.width;
        uint32_t vh = (H_ + vk.vrsTexelSize.height - 1u) / vk.vrsTexelSize.height;
        vrsImg_ = vk.createImage(std::max(1u, vw), std::max(1u, vh), VK_FORMAT_R8_UINT,
            VK_IMAGE_USAGE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            VK_IMAGE_ASPECT_COLOR_BIT);
    }
    cloudCol_  = vk.createImage(cloudW_, cloudH_, hdrFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    volCol_    = vk.createImage(cloudW_, cloudH_, hdrColorFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    brightCol_ = vk.createImage(bW_, bH_, hdrColorFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    bloomH_    = vk.createImage(bW_, bH_, hdrColorFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    bloomV_    = vk.createImage(bW_, bH_, hdrColorFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    bloom2H_   = vk.createImage(b2W_, b2H_, hdrColorFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    bloom2V_   = vk.createImage(b2W_, b2H_, hdrColorFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);

    VkImageUsageFlags stUse = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | (computeReady_ ? VK_IMAGE_USAGE_STORAGE_BIT : 0);
    rtReflRaw_ = vk.createImage(reflW_, reflH_, hdrFmt_, stUse, VK_IMAGE_ASPECT_COLOR_BIT);
    rtReflCol_ = vk.createImage(reflW_, reflH_, hdrFmt_, stUse, VK_IMAGE_ASPECT_COLOR_BIT);
    ptGiCol_   = vk.createImage(reflW_, reflH_, hdrFmt_, stUse, VK_IMAGE_ASPECT_COLOR_BIT);
    for (int k = 0; k < 2; ++k) {
        ptSpecHist_[k] = vk.createImage(reflW_, reflH_, hdrFmt_, stUse, VK_IMAGE_ASPECT_COLOR_BIT);
        ptGiHist_[k]   = vk.createImage(reflW_, reflH_, hdrFmt_, stUse, VK_IMAGE_ASPECT_COLOR_BIT);
    }
    fgImg_[0] = vk.createImage(outW_, outH_, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    fgImg_[1] = vk.createImage(outW_, outH_, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    for (int k = 0; k < 3; ++k) {
        fgMid_[k] = vk.createImage(outW_, outH_, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | (computeReady_ ? VK_IMAGE_USAGE_STORAGE_BIT : 0), VK_IMAGE_ASPECT_COLOR_BIT);
    }

    ffx_.resize(vk, W_, H_, outW_, outH_);

    VkCommandBuffer cmd = vk.beginOneShot();
    VkClearColorValue zc{{0,0,0,0}};
    VkImageSubresourceRange r1{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    auto clearToRead = [&](GpuImage& im) {
        vk.transitionImage(cmd, im.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        vkCmdClearColorImage(cmd, im.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zc, 1, &r1);
        vk.transitionImage(cmd, im.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        im.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    };
    vk.transitionImage(cmd, shadowImg_.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    vk.transitionImage(cmd, gbufDepth_.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    gbufDepth_.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    vk.transitionImage(cmd, blurV_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    vk.transitionImage(cmd, ssaoRaw_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    vk.transitionImage(cmd, blurH_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    vk.transitionImage(cmd, brightCol_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    vk.transitionImage(cmd, bloomH_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    vk.transitionImage(cmd, bloomV_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    vk.transitionImage(cmd, bloom2H_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    vk.transitionImage(cmd, bloom2V_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    vk.transitionImage(cmd, reflCol_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    vk.transitionImage(cmd, ssrCol_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    vk.transitionImage(cmd, hdrCol_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    vk.transitionImage(cmd, cloudCol_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    vk.transitionImage(cmd, volCol_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    clearToRead(rtReflRaw_); clearToRead(rtReflCol_);
    clearToRead(ptGiCol_); clearToRead(ptSpecHist_[0]); clearToRead(ptSpecHist_[1]); clearToRead(ptGiHist_[0]); clearToRead(ptGiHist_[1]);
    clearToRead(fgImg_[0]); clearToRead(fgImg_[1]);
    for (int k = 0; k < 3; ++k) clearToRead(fgMid_[k]);
    if (vrsAttSupported_ && vrsImg_.image) {
        vk.transitionImage(cmd, vrsImg_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                           VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR);
        vrsImg_.layout = VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR;
    }
    vk.endOneShot(cmd);

    if (vrsAttSupported_ && vrsImg_.image) {
        updateVrsMap(vk, vrsAppliedOn_);
    }

    fbShadow_ = mkFb(vk.device, rpShadow_, {shadowImg_.view}, smapSz_, smapSz_);
    fbGbuf_   = mkFb(vk.device, rpGbuf_, {gbufNorm_.view, gbufDepth_.view}, W_, H_);
    fbSsao_   = mkFb(vk.device, rpPost_, {ssaoRaw_.view}, aoW_, aoH_);
    fbBlurH_  = mkFb(vk.device, rpPost_, {blurH_.view}, aoW_, aoH_);
    fbBlurV_  = mkFb(vk.device, rpPost_, {blurV_.view}, aoW_, aoH_);
    fbRefl_   = mkFb(vk.device, rpRefl_, {reflCol_.view, reflDepth_.view}, reflW_, reflH_);
    fbSsr_    = mkFb(vk.device, rpPost_, {ssrCol_.view}, reflW_, reflH_);
    if (vrsAttSupported_ && vrsImg_.view) {
        fbHdr_ = mkFb(vk.device, rpHdrClear_, {hdrCol_.view, hdrDepth_.view, vrsImg_.view}, W_, H_);
    } else {
        fbHdr_ = mkFb(vk.device, rpHdrClear_, {hdrCol_.view, hdrDepth_.view}, W_, H_);
    }
    fbCloud_  = mkFb(vk.device, rpPost_, {cloudCol_.view}, cloudW_, cloudH_);
    fbVol_    = mkFb(vk.device, rpHdrPost_, {volCol_.view}, cloudW_, cloudH_);
    fbBright_  = mkFb(vk.device, rpHdrPost_, {brightCol_.view}, bW_, bH_);
    fbBloomH_  = mkFb(vk.device, rpHdrPost_, {bloomH_.view}, bW_, bH_);
    fbBloomV_  = mkFb(vk.device, rpHdrPost_, {bloomV_.view}, bW_, bH_);
    fbBloom2H_ = mkFb(vk.device, rpHdrPost_, {bloom2H_.view}, b2W_, b2H_);
    fbBloom2V_ = mkFb(vk.device, rpHdrPost_, {bloom2V_.view}, b2W_, b2H_);
    fbFg_[0]  = mkFb(vk.device, rpSceneOut_, {fgImg_[0].view}, outW_, outH_);
    fbFg_[1]  = mkFb(vk.device, rpSceneOut_, {fgImg_[1].view}, outW_, outH_);
    photoRbW_ = outW_; photoRbH_ = outH_;
    photoReadbackBuf_ = vk.createBuffer((VkDeviceSize)outW_ * outH_ * 4,
        VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
    prevValid_ = false;
    fgFrames_ = 0; fgValid_ = false; ptPing_ = 0;
    descriptorsInitialized_ = false;
}

void ApexRenderer::updateVrsMap(VkContext& vk, bool enableFoveated) {
    vrsAppliedOn_ = enableFoveated;
    if (!vrsAttSupported_ || !vrsImg_.image) return;
    uint32_t vw = vrsImg_.width, vh = vrsImg_.height;
    std::vector<uint8_t> map((size_t)vw * vh, 0x00);
    if (enableFoveated) {
        for (uint32_t y = 0; y < vh; ++y) {
            float ny = ((float)y + 0.5f) / (float)vh - 0.54f;
            for (uint32_t x = 0; x < vw; ++x) {
                float nx = ((float)x + 0.5f) / (float)vw - 0.50f;
                float r2 = (nx * nx) / (0.28f * 0.28f) + (ny * ny) / (0.28f * 0.28f);
                uint8_t rate = 0x00;
                if (r2 > 2.25f) {
                    rate = 0x05; // 2x2 outer sky/grass/HUD corners
                } else if (r2 > 1.0f) {
                    rate = (std::fabs(nx) > std::fabs(ny)) ? 0x04 : 0x01; // 2x1 / 1x2 mid-periphery
                }
                map[(size_t)y * vw + x] = rate;
            }
        }
    }
    GpuBuffer st = vk.createBuffer(map.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
    std::memcpy(st.mapped, map.data(), map.size());
    VkCommandBuffer cmd = vk.beginOneShot();
    vk.transitionImage(cmd, vrsImg_.image, VK_IMAGE_ASPECT_COLOR_BIT,
                       vrsImg_.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy rg{};
    rg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    rg.imageExtent = {vw, vh, 1};
    vkCmdCopyBufferToImage(cmd, st.buffer, vrsImg_.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &rg);
    vk.transitionImage(cmd, vrsImg_.image, VK_IMAGE_ASPECT_COLOR_BIT,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR);
    vrsImg_.layout = VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR;
    vk.endOneShot(cmd);
    vk.destroyBuffer(st);
}

void ApexRenderer::destroyTargets(VkContext& vk) {
    auto dfb = [&](VkFramebuffer& f) { if (f) { vkDestroyFramebuffer(vk.device, f, nullptr); f = VK_NULL_HANDLE; } };
    dfb(fbShadow_); dfb(fbGbuf_); dfb(fbSsao_); dfb(fbBlurH_); dfb(fbBlurV_);
    dfb(fbRefl_); dfb(fbSsr_); dfb(fbHdr_); dfb(fbCloud_); dfb(fbVol_);
    dfb(fbBright_); dfb(fbBloomH_); dfb(fbBloomV_); dfb(fbBloom2H_); dfb(fbBloom2V_); dfb(fbFg_[0]); dfb(fbFg_[1]);
    vk.destroyImage(shadowImg_); vk.destroyImage(gbufNorm_); vk.destroyImage(gbufDepth_);
    vk.destroyImage(ssaoRaw_); vk.destroyImage(blurH_); vk.destroyImage(blurV_);
    vk.destroyImage(reflCol_); vk.destroyImage(reflDepth_); vk.destroyImage(ssrCol_);
    vk.destroyImage(rtReflRaw_); vk.destroyImage(rtReflCol_);
    vk.destroyImage(ptGiCol_);
    vk.destroyImage(ptSpecHist_[0]); vk.destroyImage(ptSpecHist_[1]);
    vk.destroyImage(ptGiHist_[0]); vk.destroyImage(ptGiHist_[1]);
    vk.destroyImage(hdrCol_); vk.destroyImage(hdrDepth_); vk.destroyImage(vrsImg_);
    vk.destroyImage(cloudCol_); vk.destroyImage(volCol_);
    vk.destroyImage(brightCol_); vk.destroyImage(bloomH_); vk.destroyImage(bloomV_); vk.destroyImage(bloom2H_); vk.destroyImage(bloom2V_);
    vk.destroyImage(fgImg_[0]); vk.destroyImage(fgImg_[1]);
    for (int k = 0; k < 3; ++k) vk.destroyImage(fgMid_[k]);
    vk.destroyBuffer(photoReadbackBuf_);
    photoRbW_ = photoRbH_ = 0;
}

void ApexRenderer::resizeTargets(VkContext& vk, uint32_t outW, uint32_t outH, int quality, float resScale, int upMode, bool halfResAoRefl) {
    vkDeviceWaitIdle(vk.device);
    destroyTargets(vk);
    createTargets(vk, outW, outH, quality, resScale, upMode, halfResAoRefl);
}

void ApexRenderer::writeDescriptorSets(VkContext& vk, const TextureSet& tex, const WorldMeshes& world) {
    auto upd = [&](VkDescriptorSet dst, const std::vector<std::tuple<uint32_t, VkImageView, VkSampler, VkImageLayout>>& items) {
        std::vector<VkDescriptorImageInfo> infos(items.size());
        std::vector<VkWriteDescriptorSet> writes(items.size());
        for (size_t i = 0; i < items.size(); ++i) {
            infos[i] = {std::get<2>(items[i]), std::get<1>(items[i]), std::get<3>(items[i])};
            writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            writes[i].dstSet = dst; writes[i].dstBinding = std::get<0>(items[i]);
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[i].pImageInfo = &infos[i];
        }
        vkUpdateDescriptorSets(vk.device, (uint32_t)writes.size(), writes.data(), 0, nullptr);
    };
    const auto S = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    const auto D = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    const auto G = VK_IMAGE_LAYOUT_GENERAL;
    const GpuImage& voxSafe = vxgiReady_ ? voxelB_ : dummyVoxel3D_;
    VkImageView lmView = tex.lightmapTex.view ? tex.lightmapTex.view : tex.white.view;
    auto bindPbr = [&](VkDescriptorSet ds, const GpuImage& alb, const GpuImage& nrm, const GpuImage& rgh,
                       const GpuImage& cube, const GpuImage& refl, const GpuImage& rtRefl, const GpuImage& ptGi, const GpuImage& vox) {
        upd(ds, {
            {0, alb.view, vk.sampLinearRepeat, S}, {1, nrm.view, vk.sampLinearRepeat, S},
            {2, rgh.view, vk.sampLinearRepeat, S}, {3, tex.terrain.view, vk.sampLinearRepeat, S},
            {4, tex.rock.view, vk.sampLinearRepeat, S}, {5, shadowImg_.view, vk.sampNearestClamp, D},
            {6, blurV_.view, vk.sampLinearClamp, S}, {7, cube.view, vk.sampLinearClamp, S},
            {8, tex.rockNrm.view, vk.sampLinearRepeat, S}, {9, refl.view, vk.sampLinearClamp, S},
            {10, tex.noise256.view, vk.sampLinearRepeat, S}, {11, rtRefl.view, vk.sampLinearClamp, S},
            {12, ptGi.view, vk.sampLinearClamp, S}, {13, vox.view, vk.sampLinearClamp, S},
            {14, lmView, vk.sampLinearClamp, S},
        });
    };
    bindPbr(dsPbrRoad_,     tex.roadAlb,    tex.roadNrm,     tex.roadRgh,      envCube_,   reflCol_,   rtReflCol_, ptGiCol_,   voxSafe);
    bindPbr(dsPbrConc_,     tex.concrete,   tex.concreteNrm, tex.concreteRgh,  envCube_,   reflCol_,   rtReflCol_, ptGiCol_,   voxSafe);
    bindPbr(dsPbrTrim_,     tex.trimSheet,  tex.trimNrm,     tex.concreteRgh,  envCube_,   reflCol_,   rtReflCol_, ptGiCol_,   voxSafe);
    bindPbr(dsPbrRail_,     tex.guardrail,  tex.flatNrm,     tex.guardrailRgh, envCube_,   reflCol_,   rtReflCol_, ptGiCol_,   voxSafe);
    bindPbr(dsPbrCity_,     tex.cityAlb,    tex.cityNrm,     tex.cityRgh,      envCube_,   reflCol_,   rtReflCol_, ptGiCol_,   voxSafe);
    bindPbr(dsPbrJungle_,   tex.jungleAlb,  tex.jungleNrm,   tex.concreteRgh,  envCube_,   reflCol_,   rtReflCol_, ptGiCol_,   voxSafe);
    bindPbr(dsPbrAirport_,  tex.airportAlb, tex.airportNrm,  tex.concreteRgh,  envCube_,   reflCol_,   rtReflCol_, ptGiCol_,   voxSafe);
    bindPbr(dsPbrWhite_,    tex.white,      tex.flatNrm,     tex.white,        envCube_,   reflCol_,   rtReflCol_, ptGiCol_,   voxSafe);
    bindPbr(dsPbrReflSafe_, tex.roadAlb,    tex.roadNrm,     tex.roadRgh,      envCube_,   dummyRefl_, dummyRefl_, dummyRefl_, dummyVoxel3D_);
    bindPbr(dsPbrCubeSafe_, tex.roadAlb,    tex.roadNrm,     tex.roadRgh,      dummyCube_, dummyRefl_, dummyRefl_, dummyRefl_, dummyVoxel3D_);

    upd(dsInst_, {
        {0, tex.bark.view, vk.sampLinearRepeat, S}, {1, tex.barkNrm.view, vk.sampLinearRepeat, S},
        {2, tex.rockNrm.view, vk.sampLinearRepeat, S}, {3, shadowImg_.view, vk.sampNearestClamp, D},
        {4, blurV_.view, vk.sampLinearClamp, S}, {5, tex.noise256.view, vk.sampLinearRepeat, S},
        {6, voxSafe.view, vk.sampLinearClamp, S}, {7, lmView, vk.sampLinearClamp, S},
        {8, tex.leafCardTex.view, vk.sampLinearClamp, S},
    });
    {
        VkDescriptorImageInfo tArr[9] = {
            {vk.sampLinearRepeat, tex.toonBodyDiff.view, S},
            {vk.sampLinearRepeat, tex.toonBodyLm.view,   S},
            {vk.sampLinearClamp,  tex.toonBodyRamp.view, S},
            {vk.sampLinearRepeat, tex.toonHairDiff.view, S},
            {vk.sampLinearRepeat, tex.toonHairLm.view,   S},
            {vk.sampLinearClamp,  tex.toonHairRamp.view, S},
            {vk.sampLinearRepeat, tex.toonFaceDiff.view, S},
            {vk.sampLinearClamp,  tex.toonFaceSdf.view,  S},
            {vk.sampLinearClamp,  tex.toonMetalMap.view, S},
        };
        VkDescriptorImageInfo shInfo{vk.sampNearestClamp, shadowImg_.view, D};
        VkWriteDescriptorSet tw[2]{};
        tw[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, dsToon_, 0, 0, 9, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, tArr, nullptr, nullptr};
        tw[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, dsToon_, 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &shInfo, nullptr, nullptr};
        vkUpdateDescriptorSets(vk.device, 2, tw, 0, nullptr);
    }
    upd(dsSky_, {{0, tex.noise256.view, vk.sampLinearRepeat, S}, {1, tex.skyHdriTex.view, vk.sampLinearRepeat, S}});
    upd(dsSsao_, {{0, gbufDepth_.view, vk.sampNearestClamp, D}, {1, gbufNorm_.view, vk.sampNearestClamp, S}, {2, tex.noise256.view, vk.sampLinearRepeat, S}});
    upd(dsBlurH_, {{0, ssaoRaw_.view, vk.sampLinearClamp, S}, {1, gbufDepth_.view, vk.sampNearestClamp, D}, {2, gbufNorm_.view, vk.sampNearestClamp, S}});
    upd(dsBlurV_, {{0, blurH_.view, vk.sampLinearClamp, S}, {1, gbufDepth_.view, vk.sampNearestClamp, D}, {2, gbufNorm_.view, vk.sampNearestClamp, S}});
    upd(dsSsr_, {{0, hdrCol_.view, vk.sampLinearClamp, S}, {1, gbufDepth_.view, vk.sampNearestClamp, D}, {2, gbufNorm_.view, vk.sampNearestClamp, S}});
    upd(dsSsrComp_, {{0, ssrCol_.view, vk.sampLinearClamp, S}});
    upd(dsCloud_, {{0, gbufDepth_.view, vk.sampNearestClamp, D}, {1, tex.noise256.view, vk.sampLinearRepeat, S}});
    upd(dsCloudComp_, {{0, cloudCol_.view, vk.sampLinearClamp, S}});
    upd(dsVol_, {{0, gbufDepth_.view, vk.sampNearestClamp, D}, {1, shadowImg_.view, vk.sampNearestClamp, D}, {2, tex.noise256.view, vk.sampLinearRepeat, S}});
    upd(dsVolComp_, {{0, volCol_.view, vk.sampLinearClamp, S}});
    upd(dsBright_, {{0, hdrCol_.view, vk.sampLinearClamp, S}});
    if (ffx_.fsr3Ready()) {
        upd(dsBrightFsr_, {{0, ffx_.fsrOutput().view, vk.sampLinearClamp, S}});
        upd(dsCompFsr_, {{0, ffx_.fsrOutput().view, vk.sampLinearClamp, S}, {1, bloomV_.view, vk.sampLinearClamp, S}, {2, bloom2V_.view, vk.sampLinearClamp, S}, {3, gbufDepth_.view, vk.sampNearestClamp, D}});
    } else {
        upd(dsBrightFsr_, {{0, hdrCol_.view, vk.sampLinearClamp, S}});
        upd(dsCompFsr_, {{0, hdrCol_.view, vk.sampLinearClamp, S}, {1, bloomV_.view, vk.sampLinearClamp, S}, {2, bloom2V_.view, vk.sampLinearClamp, S}, {3, gbufDepth_.view, vk.sampNearestClamp, D}});
    }
    if (ffx_.sgsr2Ready()) {
        upd(dsBrightSgsr_, {{0, ffx_.sgsrOutput().view, vk.sampLinearClamp, S}});
        upd(dsCompSgsr_, {{0, ffx_.sgsrOutput().view, vk.sampLinearClamp, S}, {1, bloomV_.view, vk.sampLinearClamp, S}, {2, bloom2V_.view, vk.sampLinearClamp, S}, {3, gbufDepth_.view, vk.sampNearestClamp, D}});
    } else {
        upd(dsBrightSgsr_, {{0, hdrCol_.view, vk.sampLinearClamp, S}});
        upd(dsCompSgsr_, {{0, hdrCol_.view, vk.sampLinearClamp, S}, {1, bloomV_.view, vk.sampLinearClamp, S}, {2, bloom2V_.view, vk.sampLinearClamp, S}, {3, gbufDepth_.view, vk.sampNearestClamp, D}});
    }
    upd(dsBloomH_, {{0, brightCol_.view, vk.sampLinearClamp, S}});
    upd(dsBloomV_, {{0, bloomH_.view, vk.sampLinearClamp, S}});
    upd(dsBloom2H_, {{0, bloomV_.view, vk.sampLinearClamp, S}});
    upd(dsBloom2V_, {{0, bloom2H_.view, vk.sampLinearClamp, S}});
    upd(dsComp_, {{0, hdrCol_.view, vk.sampLinearClamp, S}, {1, bloomV_.view, vk.sampLinearClamp, S}, {2, bloom2V_.view, vk.sampLinearClamp, S}, {3, gbufDepth_.view, vk.sampNearestClamp, D}});
    upd(dsBlitFg_[0], {{0, fgImg_[0].view, vk.sampLinearClamp, S}});
    upd(dsBlitFg_[1], {{0, fgImg_[1].view, vk.sampLinearClamp, S}});
    for (int k = 0; k < 3; ++k) upd(dsBlitMid_[k], {{0, fgMid_[k].view, vk.sampLinearClamp, S}});
    upd(dsUI_, {{0, tex.fontAtlas.view, vk.sampLinearClamp, S}, {1, tex.satMap.view ? tex.satMap.view : tex.fontAtlas.view, vk.sampLinearClamp, S}});

    if (computeReady_) {
        // Pure world-space RT Compute Descriptor Set: binding 2 = terrainHeightTex (ZERO screen-space HDR!)
        VkDescriptorImageInfo ii[5]{
            {vk.sampNearestClamp, gbufDepth_.view, D},
            {vk.sampNearestClamp, gbufNorm_.view, S},
            {vk.sampLinearClamp, world.terrainHeightTex.view, S},
            {vk.sampLinearClamp, envCube_.view, S},
            {VK_NULL_HANDLE, rtReflRaw_.view, G},
        };
        VkDescriptorBufferInfo pBi{rt_.proxyBuffer().buffer, 0, sizeof(RtProxyObj) * RtContext::kMaxProxyObjs};
        VkWriteDescriptorSet rw[6]{};
        for (int i = 0; i < 4; ++i) {
            rw[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            rw[i].dstSet = dsRtComp_; rw[i].dstBinding = i; rw[i].descriptorCount = 1;
            rw[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; rw[i].pImageInfo = &ii[i];
        }
        rw[4] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        rw[4].dstSet = dsRtComp_; rw[4].dstBinding = 4; rw[4].descriptorCount = 1;
        rw[4].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; rw[4].pImageInfo = &ii[4];
        rw[5] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        rw[5].dstSet = dsRtComp_; rw[5].dstBinding = 5; rw[5].descriptorCount = 1;
        rw[5].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; rw[5].pBufferInfo = &pBi;
        vkUpdateDescriptorSets(vk.device, 6, rw, 0, nullptr);

        if (vxgiReady_) {
            VkDescriptorImageInfo vi[3]{
                {vk.sampLinearClamp, world.terrainHeightTex.view, S},
                {vk.sampNearestClamp, shadowImg_.view, D},
                {VK_NULL_HANDLE, voxelA_.view, G},
            };
            VkWriteDescriptorSet vw[4]{};
            vw[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            vw[0].dstSet = dsVxInject_; vw[0].dstBinding = 0; vw[0].descriptorCount = 1;
            vw[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; vw[0].pImageInfo = &vi[0];
            vw[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            vw[1].dstSet = dsVxInject_; vw[1].dstBinding = 1; vw[1].descriptorCount = 1;
            vw[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; vw[1].pImageInfo = &vi[1];
            vw[2] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            vw[2].dstSet = dsVxInject_; vw[2].dstBinding = 2; vw[2].descriptorCount = 1;
            vw[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; vw[2].pImageInfo = &vi[2];
            vw[3] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            vw[3].dstSet = dsVxInject_; vw[3].dstBinding = 3; vw[3].descriptorCount = 1;
            vw[3].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; vw[3].pBufferInfo = &pBi;
            vkUpdateDescriptorSets(vk.device, 4, vw, 0, nullptr);

            VkDescriptorImageInfo vd[2]{
                {vk.sampLinearClamp, voxelA_.view, S},
                {VK_NULL_HANDLE, voxelB_.view, G},
            };
            VkWriteDescriptorSet vdw[2]{};
            vdw[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            vdw[0].dstSet = dsVxDiff_; vdw[0].dstBinding = 0; vdw[0].descriptorCount = 1;
            vdw[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; vdw[0].pImageInfo = &vd[0];
            vdw[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            vdw[1].dstSet = dsVxDiff_; vdw[1].dstBinding = 1; vdw[1].descriptorCount = 1;
            vdw[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; vdw[1].pImageInfo = &vd[1];
            vkUpdateDescriptorSets(vk.device, 2, vdw, 0, nullptr);
        }

        auto writeDenoise = [&](VkDescriptorSet ds, const GpuImage& raw, const GpuImage& out) {
            VkDescriptorImageInfo di[4]{
                {vk.sampLinearClamp, raw.view, S},
                {vk.sampNearestClamp, gbufDepth_.view, D},
                {vk.sampNearestClamp, gbufNorm_.view, S},
                {VK_NULL_HANDLE, out.view, G},
            };
            VkWriteDescriptorSet dw[4]{};
            for (int i = 0; i < 4; ++i) {
                dw[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                dw[i].dstSet = ds; dw[i].dstBinding = i; dw[i].descriptorCount = 1;
                dw[i].descriptorType = (i == 3) ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                dw[i].pImageInfo = &di[i];
            }
            vkUpdateDescriptorSets(vk.device, 4, dw, 0, nullptr);
        };
        writeDenoise(dsDenoise_, rtReflRaw_, rtReflCol_);
        for (int curr = 0; curr < 2; ++curr) {
            int prev = 1 - curr;
            VkDescriptorImageInfo pi[7]{
                {vk.sampNearestClamp, gbufDepth_.view, D},
                {vk.sampNearestClamp, gbufNorm_.view, S},
                {vk.sampLinearClamp, envCube_.view, S},
                {vk.sampLinearClamp, ptSpecHist_[prev].view, S},
                {vk.sampLinearClamp, ptGiHist_[prev].view, S},
                {VK_NULL_HANDLE, ptSpecHist_[curr].view, G},
                {VK_NULL_HANDLE, ptGiHist_[curr].view, G},
            };
            VkWriteDescriptorSet pw[7]{};
            for (int i = 0; i < 7; ++i) {
                pw[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                pw[i].dstSet = dsPtTrace_[curr]; pw[i].dstBinding = i; pw[i].descriptorCount = 1;
                pw[i].descriptorType = (i >= 5) ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                pw[i].pImageInfo = &pi[i];
            }
            vkUpdateDescriptorSets(vk.device, 7, pw, 0, nullptr);
            writeDenoise(dsPtDenoiseS_[curr], ptSpecHist_[curr], rtReflCol_);
            writeDenoise(dsPtDenoiseG_[curr], ptGiHist_[curr], ptGiCol_);
        }
    }
    descriptorsInitialized_ = true;
}

void ApexRenderer::fillGlobalUBO(GlobalUBO& u, const RenderState& rs, const Mat4& vp, const Mat4& view,
                                 const Mat4& proj, const Mat4& lightVP, const Mat4& reflVP,
                                 const Vec3& eye, const CarState& car, const FitOptions& fit,
                                 const AdaptedCar* customCar, bool isCube, bool usePlanar, bool clipEnabled,
                                 bool rtHwActive, int activeRtMode, Vec2 jitNdc) {
    const auto& tod = kTodPresets[std::clamp(rs.todIdx, 0, 3)];
    const auto& wth = kWeatherPresets[std::clamp(rs.weatherIdx, 0, 4)];
    float lFlash = rs.lightningFlash;

    u.uViewProj = vp;
    Mat4::invert(vp, u.uInvVP);
    u.uView = view;
    u.uProj = proj;
    Mat4::invert(proj, u.uInvProj);
    u.uLightVP = lightVP;
    u.uReflVP = reflVP;
    u.uCamPosTime = {eye.x, eye.y, eye.z, rs.timeSec};
    u.uSunDirInt = {tod.sunDir, tod.sunIntensity * wth.sunMul + lFlash * 3.8f};
    Vec3 sunC = Vec3::lerp(tod.sunColor, {0.72f, 0.84f, 1.0f}, clampf(lFlash * 0.85f, 0.0f, 1.0f));
    u.uSunColorExp = {sunC, tod.exposure * (1.0f + lFlash * 0.28f)};
    float cov = clampf(tod.cloudCov + wth.cloudCovAdd, 0.0f, 0.96f);
    float ovMix = (wth.rainMode == 2) ? 0.92f : ((wth.rainMode == 1) ? 0.76f : clampf(wth.cloudCovAdd * 1.5f, 0.0f, 0.70f));
    float todLum = (rs.todIdx == 3) ? 0.24f : ((rs.todIdx == 2) ? 0.54f : ((rs.todIdx == 0) ? 0.78f : 1.00f));
    Vec3 ovZen = ((wth.rainMode == 2) ? Vec3{0.06f, 0.08f, 0.12f} : Vec3{0.12f, 0.15f, 0.21f}) * todLum;
    Vec3 ovHor = ((wth.rainMode == 2) ? Vec3{0.20f, 0.24f, 0.30f} : Vec3{0.34f, 0.39f, 0.46f}) * todLum;
    u.uZenithCov = {Vec3::lerp(tod.zenithColor, ovZen, ovMix), cov};
    u.uHorizonStar = {Vec3::lerp(tod.horizonColor, ovHor, ovMix), tod.starAlpha * clampf(1.0f - ovMix * 1.4f, 0.0f, 1.0f)};
    u.uGroundLamp = {tod.groundBounce, std::max(tod.lampPower, wth.rainMode > 0 ? 1.35f : 0.0f)};
    Vec3 ambCol = Vec3::lerp(tod.skyAmb, Vec3{0.30f, 0.35f, 0.43f} * todLum, ovMix * 0.75f);
    u.uSkyAmbBoost = {ambCol * (0.72f + 0.28f * wth.sunMul) + Vec3{0.28f, 0.34f, 0.48f} * lFlash, tod.ambientBoost * (wth.rainMode > 0 ? 0.88f : 1.0f)};
    Vec3 rainFog = (wth.snowFx ? Vec3{0.68f, 0.74f, 0.82f} : Vec3{0.36f, 0.41f, 0.48f}) * todLum;
    Vec3 fogC = Vec3::lerp(tod.fogColor, rainFog, clampf(wth.fogMul * 0.24f - 0.16f, 0.0f, 0.72f));
    u.uFogColorDens = {fogC + Vec3{0.3f, 0.35f, 0.45f} * lFlash, tod.fogDensity * wth.fogMul};
    u.uCloudLitVol = {Vec3::lerp(tod.cloudColor, {0.58f, 0.62f, 0.70f}, wth.cloudCovAdd), tod.volStrength * (wth.fogMul > 2.0f ? 1.45f : 1.0f)};
    float speedFx = car.boosting ? 1.0f : clampf((car.speed - 190.0f) / 110.0f, 0.0f, 0.65f);
    u.uCloudShadeSpd = {Vec3::lerp(tod.cloudShade, {0.14f, 0.16f, 0.22f}, wth.cloudCovAdd), rs.racing ? speedFx : 0.0f};

    float offX = customCar ? fit.offsetX : 0.0f;
    float offY = customCar ? fit.offsetY : 0.0f;
    float offZ = customCar ? fit.offsetZ : 0.0f;
    float sy = std::sin(car.yaw), cy = std::cos(car.yaw);
    float bodyX = car.x + cy*offX + sy*offZ;
    float bodyZ = car.z - sy*offX + cy*offZ;
    u.uCarPosWaterY = {bodyX, car.y, bodyZ, kLakeY};
    u.uCarFwdClipY = {sy, 0.0f, cy, kLakeY - 0.12f};
    u.uCarRightHalfW = {cy, 0.0f, -sy, customCar ? customCar->halfW : 0.96f};
    Vec3 hlL = customCar ? customCar->headlightLocal[0] : Vec3{-0.64f, 0.65f, 2.0f};
    Vec3 hlR = customCar ? customCar->headlightLocal[1] : Vec3{ 0.64f, 0.65f, 2.0f};
    u.uHlPos0HalfL = {bodyX + sy*hlL.z + cy*hlL.x, car.y + offY + hlL.y, bodyZ + cy*hlL.z - sy*hlL.x, customCar ? customCar->halfL : 2.15f};
    float boostGlow = (isCube || clipEnabled) ? 0.0f : std::max(car.boosting ? 1.0f : 0.0f, car.backfire);
    u.uHlPos1Boost = {bodyX + sy*hlR.z + cy*hlR.x, car.y + offY + hlR.y, bodyZ + cy*hlR.z - sy*hlR.x, boostGlow};
    Vec3 hlDir = Vec3{sy, -0.14f, cy}.normalized();
    u.uHlDirSkipCum = {hlDir, rs.cloudsOn ? 1.0f : 0.0f};
    u.uInvScreenFlags = {1.0f / W_, 1.0f / H_, 1.0f / smapSz_, (rs.aoOn && !isCube && !clipEnabled) ? 1.0f : 0.0f};
    float smallTaps = rs.quality == 2 ? 12.0f : (rs.quality == 1 ? 10.0f : 8.0f);
    float bigTaps   = rs.quality == 2 ? 12.0f : (rs.quality == 1 ? 8.0f  : 6.0f);
    float cSteps    = rs.quality == 2 ? 20.0f : (rs.quality == 1 ? 14.0f : 10.0f);
    float vSteps    = rs.quality == 2 ? 14.0f : (rs.quality == 1 ? 9.0f  : 6.0f);
    u.uRenderFlags = {isCube ? 1.0f : 0.0f, usePlanar ? 1.0f : 0.0f, clipEnabled ? 1.0f : 0.0f, smallTaps};
    u.uQualityParams = {bigTaps, cSteps, vSteps, rs.quality == 2 ? 4.0f : 3.0f};
    u.uScreenBlur = {(float)aoW_, (float)aoH_, 0.0f, 0.0f};
    std::memcpy(u.uSsaoSamples, ssaoSamples_, sizeof(ssaoSamples_));
    u.uWaterWakePosStr = {car.wakePos.x, car.wakePos.y, car.wakePos.z, car.wakeStrength};
    u.uRtParams = {rtHwActive ? 1.0f : 0.0f, (rs.ssrOn && !isCube && !clipEnabled) ? 1.0f : 0.0f, (float)rs.quality, car.waterDepth};
    u.uPrevVP = prevUnjitVP_;
    u.uJitterParams = {jitNdc.x, jitNdc.y, prevJitNdc_.x, prevJitNdc_.y};
    u.uFsrParams = {(float)W_, (float)H_, (float)outW_, (float)outH_};
    u.uPrevCarPosWet = {prevCarPos_.x, prevCarPos_.y, prevCarPos_.z, car.wetness};
    for (int i = 0; i < 6; ++i) u.uWakeNodes[i] = car.wakeNodes[i];
    u.uRtExtra = {(float)activeRtMode, (float)rs.upMode, (float)(frameCount_ & 1023u), prevValid_ ? 1.0f : 0.0f};
    u.uWeatherParams = {wth.roadWetness, wth.snowCover, (float)rs.weatherIdx, lFlash};
    float vxOx = std::floor((car.x - (float)kVxX * kVxCell * 0.5f) / kVxCell) * kVxCell;
    float vxOy = std::floor((car.y - 12.0f) / kVxCell) * kVxCell;
    float vxOz = std::floor((car.z - (float)kVxZ * kVxCell * 0.5f) / kVxCell) * kVxCell;
    u.uVoxelOriginSz = {vxOx, vxOy, vxOz, kVxCell};
    float bloomBoost = ((rs.todIdx == 3 || rs.todIdx == 2) ? 0.96f : (wth.rainMode > 0 ? 0.88f : 0.72f)) * clampf(rs.bloomStrength, 0.0f, 1.8f);
    u.uGradeVxParams = {(float)std::clamp(rs.gradeMode, 0, 3), (float)rs.todIdx, (rs.vxgiOn && vxgiReady_ && !rs.potatoMode) ? 1.0f : 0.0f, bloomBoost};
    float speedBlur = clampf((car.speed - 38.0f) / 165.0f + car.slip * 0.55f, 0.0f, 1.0f);
    bool onFootNow = (rs.player && rs.player->active);
    u.uMblurParams = {rs.potatoMode ? 0.0f : clampf(rs.motionBlur, 0.0f, 1.0f),
                      onFootNow ? 0.0f : speedBlur,
                      onFootNow ? 1.0f : 0.0f,
                      clampf(rs.clearcoatBoost, 0.0f, 1.8f)};
    u.uCustomGfxParams = {rs.potatoMode ? 0.0f : clampf(rs.waterDetail, 0.0f, 1.6f),
                          (rs.shadowOn && !rs.potatoMode) ? 1.0f : 0.0f,
                          (rs.bloomOn && !rs.potatoMode) ? 1.0f : 0.0f,
                          clampf(rs.exposureMul, 0.35f, 2.5f)};
}

static void bindAndDrawMesh(VkCommandBuffer cmd, const GpuMesh& m) {
    if (m.vertexCount == 0) return;
    VkDeviceSize off = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &m.vb.buffer, &off);
    if (m.indexed) {
        vkCmdBindIndexBuffer(cmd, m.ib.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cmd, m.indexCount, 1, 0, 0, 0);
    } else {
        vkCmdDraw(cmd, m.vertexCount, 1, 0, 0);
    }
}

void ApexRenderer::recordDrawForestCulled(VkCommandBuffer cmd, const ForestMeshes& forest,
                                          const Frustum& frustum, const Vec3& camPos,
                                          bool isShadow, bool isCube, bool isRefl,
                                          VkPipeline pipeStd, VkPipeline pipeGrass, VkPipelineLayout pl,
                                          bool drawGrassAndShrubs, float drawDistScale, float grassDensity) {
    constexpr float kKeepNear = 64.0f;
    float dMul = clampf(drawDistScale, 0.30f, 1.50f);
    float kLod1Dist = 175.0f * clampf(dMul, 0.45f, 1.25f);
    float kLod2Dist = 340.0f * clampf(dMul, 0.55f, 1.30f);
    float kPalmBoulderLod1Dist = 150.0f * clampf(dMul, 0.45f, 1.25f);
    constexpr float kPad = 14.0f;
    const bool trackStats = (!isShadow && !isCube && !isRefl);

    int lastKind = -999;
    int lastIsGrass = -999;
    VkBuffer lastVb = VK_NULL_HANDLE, lastIb = VK_NULL_HANDLE, lastInstBuf = VK_NULL_HANDLE;

    auto pushInstIfChanged = [&](int isGrass, int kind) {
        if (lastIsGrass == isGrass && lastKind == kind) return;
        lastIsGrass = isGrass; lastKind = kind;
        DrawPush pc{Mat4::identity(), {1,1,1,0}, {0,0,0,0.9f}, {0,0,0,0}, {0,0,isGrass,kind}};
        vkCmdPushConstants(cmd, pl, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
    };
    auto drawBatched = [&](const GpuMesh& mesh, const GpuBuffer& instBuf, uint32_t first, uint32_t count) {
        if (count == 0 || mesh.vertexCount == 0) return;
        if (lastVb != mesh.vb.buffer || lastInstBuf != instBuf.buffer) {
            VkBuffer bufs[2] = {mesh.vb.buffer, instBuf.buffer};
            VkDeviceSize offs[2] = {0, 0};
            vkCmdBindVertexBuffers(cmd, 0, 2, bufs, offs);
            lastVb = mesh.vb.buffer; lastInstBuf = instBuf.buffer;
        }
        if (mesh.indexed) {
            if (lastIb != mesh.ib.buffer) {
                vkCmdBindIndexBuffer(cmd, mesh.ib.buffer, 0, VK_INDEX_TYPE_UINT32);
                lastIb = mesh.ib.buffer;
            }
            vkCmdDrawIndexed(cmd, mesh.indexCount, count, 0, 0, first);
        } else {
            vkCmdDraw(cmd, mesh.vertexCount, count, 0, first);
        }
        if (trackStats) forestDrawCalls_++;
    };

    // Coalesce contiguous visible instance spans sharing the exact same LOD mesh into ONE draw call!
    auto drawChunkList = [&](const std::vector<ForestChunk>& chunks, const GpuInstancedMesh& lod0,
                             const GpuMesh* lod1, const GpuMesh* lod2,
                             int kind, float maxCullDist, float lod1Dist, float lod2Dist,
                             bool skipWhenLod2Only) {
        const GpuMesh* pendingMesh = nullptr;
        uint32_t pendingFirst = 0, pendingCount = 0;
        auto flush = [&]() {
            if (!pendingMesh || pendingCount == 0) return;
            if (trackStats) pushInstIfChanged(0, kind);
            drawBatched(*pendingMesh, lod0.instBuf, pendingFirst, pendingCount);
            pendingMesh = nullptr;
            pendingCount = 0;
        };
        for (const auto& ch : chunks) {
            Vec3 cp{clampf(camPos.x, ch.aabbMin.x, ch.aabbMax.x),
                    clampf(camPos.y, ch.aabbMin.y, ch.aabbMax.y),
                    clampf(camPos.z, ch.aabbMin.z, ch.aabbMax.z)};
            float d = (cp - camPos).len();
            if (d > maxCullDist) {
                if (trackStats) culledChunks_++;
                continue;
            }
            if (!isShadow && !isCube && d > kKeepNear && !frustum.intersectsAABB(ch.aabbMin, ch.aabbMax, kPad)) {
                if (trackStats) culledChunks_++;
                continue;
            }
            if (trackStats && d > kKeepNear && !occ_.isAABBVisible(ch.aabbMin, ch.aabbMax, camPos, kPad)) {
                occludedChunks_++;
                culledChunks_++;
                continue;
            }
            const bool useLod2 = (lod2 && lod2->vertexCount > 0 && d > lod2Dist);
            if (skipWhenLod2Only && useLod2) continue; // Trunks folded into cross-card impostor!
            const GpuMesh* useM = useLod2
                ? lod2
                : ((lod1 && lod1->vertexCount > 0 && (d > lod1Dist || isCube || isRefl || isShadow)) ? lod1 : &lod0.base);

            if (trackStats) { drawnChunks_++; forestChunksVisible_++; }
            if (pendingMesh == useM && (pendingFirst + pendingCount) == ch.first) {
                pendingCount += ch.count;
            } else {
                flush();
                pendingMesh = useM;
                pendingFirst = ch.first;
                pendingCount = ch.count;
            }
        }
        flush();
    };

    float maxTreeD = (isShadow ? 44.0f : (isCube ? 220.0f : 620.0f)) * dMul;
    // Skip pine/broad trunk draws beyond LOD2 threshold because cross-card impostors carry full silhouette!
    drawChunkList(forest.pineChunks, forest.pineTrunk, &forest.pineTrunkLod1, &forest.pineLod2, 1, maxTreeD, kLod1Dist, kLod2Dist, true);
    if (pipeGrass && !isShadow && !isCube && !isRefl) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeGrass);
        drawChunkList(forest.pineChunks, forest.pineCrown, &forest.pineCrownLod1, &forest.pineLod2, 3, maxTreeD, kLod1Dist, kLod2Dist, false);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeStd);
    } else {
        drawChunkList(forest.pineChunks, forest.pineCrown, &forest.pineCrownLod1, &forest.pineLod2, isShadow ? 0 : 3, maxTreeD, kLod1Dist, kLod2Dist, false);
    }
    drawChunkList(forest.broadChunks, forest.broadTrunk, &forest.broadTrunkLod1, &forest.broadLod2, 1, maxTreeD, kLod1Dist, kLod2Dist, true);
    if (pipeGrass && !isShadow && !isCube && !isRefl) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeGrass);
        drawChunkList(forest.broadChunks, forest.broadCrown, &forest.broadCrownLod1, &forest.broadLod2, 3, maxTreeD, kLod1Dist, kLod2Dist, false);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeStd);
    } else {
        drawChunkList(forest.broadChunks, forest.broadCrown, &forest.broadCrownLod1, &forest.broadLod2, isShadow ? 0 : 3, maxTreeD, kLod1Dist, kLod2Dist, false);
    }
    drawChunkList(forest.palmChunks, forest.palmTrunk, &forest.palmTrunkLod1, nullptr, 1, maxTreeD, kPalmBoulderLod1Dist, 9999.0f, false);
    drawChunkList(forest.palmChunks, forest.palmCrown, &forest.palmCrownLod1, nullptr, 0, maxTreeD, kPalmBoulderLod1Dist, 9999.0f, false);
    drawChunkList(forest.boulderChunks, forest.boulder, &forest.boulderLod1, nullptr, 2, (isShadow ? 120.0f : 480.0f) * dMul, kPalmBoulderLod1Dist, 9999.0f, false);
    if (drawGrassAndShrubs && !isCube && !isRefl && grassDensity > 0.03f) {
        drawChunkList(forest.shrubChunks, forest.shrub, nullptr, nullptr, 0, 260.0f * dMul, 9999.0f, 9999.0f, false);
        uint32_t gCount = (uint32_t)std::clamp((float)forest.grass.activeInstances * clampf(grassDensity, 0.0f, 1.0f), 0.0f, (float)forest.grass.activeInstances);
        if (pipeGrass && gCount > 0) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeGrass);
            pushInstIfChanged(1, 0);
            drawBatched(forest.grass.base, forest.grass.instBuf, 0, gCount);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeStd);
        }
    }
}

void ApexRenderer::recordDrawDriver(VkCommandBuffer cmd, VkPipelineLayout pl, VkDescriptorSet uboSet,
                                    const CarMeshes& cm, const PlayerState& plState,
                                    const RenderState& rs, bool gbufOrShadow, bool allowToon) {
    float swing = plState.moving ? std::sin(plState.walkPhase) * (plState.sprinting ? 0.62f : 0.42f) : 0.0f;
    float bob = plState.moving ? std::fabs(std::sin(plState.walkPhase)) * 0.045f : 0.0f;
    float swayRoll = plState.moving ? std::sin(plState.walkPhase * 0.5f) * 0.03f : 0.0f;
    Mat4 root = Mat4::fromPosYawPitchRoll(plState.x, plState.y + bob, plState.z, plState.yaw, 0.0f, swayRoll);
    if (cm.hasCitlali) {
        if (gbufOrShadow || !allowToon) {
            DrawPush pc{root, {0.82f, 0.72f, 0.88f, 0.05f}, {0,0,0,0.65f}, {0,0,0,0.0f}, {gbufOrShadow ? 0 : 3, 0, 0, 0}};
            vkCmdPushConstants(cmd, pl, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
            bindAndDrawMesh(cmd, cm.citlaliBody);
            bindAndDrawMesh(cmd, cm.citlaliHair);
            bindAndDrawMesh(cmd, cm.citlaliFace);
            return;
        }
        if (pipeToon_ && pipeToonOutline_) {
            Vec3 fwd{std::sin(plState.yaw), 0.0f, std::cos(plState.yaw)};
            Vec3 rgt{std::cos(plState.yaw), 0.0f, -std::sin(plState.yaw)};
            float walkAmp = plState.moving ? (plState.sprinting ? 1.05f : 0.72f) : 0.0f;
            auto drawToonPart = [&](const GpuMesh& mesh, int partId, bool outline) {
                if (mesh.indexCount == 0) return;
                DrawPush pc{root, {fwd.x, rs.charSpring.blinkAmt, fwd.z, 1.0f},
                            {rgt.x, rs.charSpring.bodyBounceY, rgt.z, plState.walkPhase},
                            {rs.charSpring.hairSwayX, rs.charSpring.hairSwayZ, rs.charSpring.skirtSwayZ, walkAmp},
                            {partId, outline ? 1 : 0, 0, 0}};
                vkCmdPushConstants(cmd, plToon_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
                bindAndDrawMesh(cmd, mesh);
            };
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeToonOutline_);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plToon_, 0, 1, &uboSet, 0, nullptr);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plToon_, 1, 1, &dsToon_, 0, nullptr);
            drawToonPart(cm.citlaliBody, 0, true);
            drawToonPart(cm.citlaliHair, 1, true);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeToon_);
            drawToonPart(cm.citlaliBody, 0, false);
            drawToonPart(cm.citlaliHair, 1, false);
            drawToonPart(cm.citlaliFace, 2, false);
            if (cm.citlaliFur.indexCount > 0) drawToonPart(cm.citlaliFur, 3, false);
            return;
        }
    }
    auto push = [&](const Mat4& m, Vec3 base, float metal, float rough, float cc = 0.0f, float mask = 0.25f) {
        DrawPush pc{m, {base, metal}, {0,0,0,rough}, {0,0,0, gbufOrShadow ? mask : cc}, {gbufOrShadow ? 0 : 3, 0, 0, 0}};
        vkCmdPushConstants(cmd, pl, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
    };
    // Torso (racing suit white/red)
    push(Mat4::mul(root, Mat4::fromPosYawPitchRoll(0.0f, 0.78f, 0.0f, 0, 0, 0)), {0.95f, 0.96f, 0.98f}, 0.08f, 0.56f, 0.0f, 0.15f);
    bindAndDrawMesh(cmd, cm.driverBody);
    // Helmet (glossy clearcoat racing white)
    push(Mat4::mul(root, Mat4::fromPosYawPitchRoll(0.0f, 1.54f, 0.0f, 0, 0, 0)), {0.96f, 0.97f, 1.0f}, 0.25f, 0.14f, 1.0f, 0.85f);
    bindAndDrawMesh(cmd, cm.driverHelmet);
    // Iridium tinted visor
    push(Mat4::mul(root, Mat4::fromPosYawPitchRoll(0.0f, 1.54f, 0.0f, 0, 0, 0)), {0.06f, 0.14f, 0.28f}, 0.92f, 0.06f, 1.0f, 0.95f);
    bindAndDrawMesh(cmd, cm.driverVisor);
    // Left & right legs
    push(Mat4::mul(root, Mat4::fromPosYawPitchRoll(-0.11f, 0.78f, 0.0f, 0,  swing, 0)), {0.16f, 0.18f, 0.22f}, 0.05f, 0.65f, 0.0f, 0.12f);
    bindAndDrawMesh(cmd, cm.driverLimb);
    push(Mat4::mul(root, Mat4::fromPosYawPitchRoll( 0.11f, 0.78f, 0.0f, 0, -swing, 0)), {0.16f, 0.18f, 0.22f}, 0.05f, 0.65f, 0.0f, 0.12f);
    bindAndDrawMesh(cmd, cm.driverLimb);
    // Left & right arms
    push(Mat4::mul(root, Mat4::fromPosYawPitchRoll(-0.225f, 1.32f, 0.0f, 0, -swing * 0.85f, 0, 0.72f, 0.72f, 0.72f)), {0.90f, 0.20f, 0.18f}, 0.08f, 0.56f, 0.0f, 0.12f);
    bindAndDrawMesh(cmd, cm.driverLimb);
    push(Mat4::mul(root, Mat4::fromPosYawPitchRoll( 0.225f, 1.32f, 0.0f, 0,  swing * 0.85f, 0, 0.72f, 0.72f, 0.72f)), {0.90f, 0.20f, 0.18f}, 0.08f, 0.56f, 0.0f, 0.12f);
    bindAndDrawMesh(cmd, cm.driverLimb);
}

void ApexRenderer::syncRailIndexBuffer(const WorldMeshes& world, const CarState& car) {
    if (!railDynIb_.mapped || world.railAllIndices.empty()) return;
    if (car.brokenBarrierCount == lastBrokenBarriers_) return;
    lastBrokenBarriers_ = car.brokenBarrierCount;
    if (car.brokenBarrierCount <= 0 || car.brokenRails.size() < (size_t)(kTrackN * 2)) {
        std::memcpy(railDynIb_.mapped, world.railAllIndices.data(), world.railAllIndices.size() * sizeof(uint32_t));
        railDynIdxCount_ = (uint32_t)world.railAllIndices.size();
        return;
    }
    railIdxScratch_.clear();
    for (const auto& rg : world.railRanges) {
        size_t fIdx = (size_t)rg.segIdx * 2u + (size_t)rg.sideIdx;
        if (fIdx < car.brokenRails.size() && car.brokenRails[fIdx] != 0) continue; // smashed rail vanishes cleanly!
        auto it0 = world.railAllIndices.begin() + rg.firstIndex;
        railIdxScratch_.insert(railIdxScratch_.end(), it0, it0 + rg.indexCount);
    }
    if (!railIdxScratch_.empty()) {
        std::memcpy(railDynIb_.mapped, railIdxScratch_.data(), railIdxScratch_.size() * sizeof(uint32_t));
    }
    railDynIdxCount_ = (uint32_t)railIdxScratch_.size();
}

void ApexRenderer::emitSkidQuad(const Vec3& p0, const Vec3& p1, float rx, float rz, float a0, float a1) {
    if (!skidVb_.mapped) return;
    const float hw = 0.19f;
    auto* dst = static_cast<QuantVertex*>(skidVb_.mapped) + (skidHead_ * 4u);
    dst[0] = quantizeVertex({p0.x - rx * hw, p0.y, p0.z - rz * hw, 0, 1, 0, 0.0f, a0, 1, 1, 1});
    dst[1] = quantizeVertex({p0.x + rx * hw, p0.y, p0.z + rz * hw, 0, 1, 0, 1.0f, a0, 1, 1, 1});
    dst[2] = quantizeVertex({p1.x + rx * hw, p1.y, p1.z + rz * hw, 0, 1, 0, 1.0f, a1, 1, 1, 1});
    dst[3] = quantizeVertex({p1.x - rx * hw, p1.y, p1.z - rz * hw, 0, 1, 0, 0.0f, a1, 1, 1, 1});
    skidHead_ = (skidHead_ + 1u) % kMaxSkidQuads;
    if (skidCount_ < kMaxSkidQuads) skidCount_++;
}

void ApexRenderer::drawActiveRail(VkCommandBuffer cmd, const WorldMeshes& world) {
    if (railDynIb_.buffer && railDynIdxCount_ > 0) {
        VkDeviceSize off = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &world.railMesh.vb.buffer, &off);
        vkCmdBindIndexBuffer(cmd, railDynIb_.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cmd, railDynIdxCount_, 1, 0, 0, 0);
    } else if (!railDynIb_.buffer) {
        bindAndDrawMesh(cmd, world.railMesh);
    }
}

void ApexRenderer::recordDrawJet(VkCommandBuffer cmd, VkPipelineLayout pl, const JetMeshes& jm,
                                 const JetState& jet, bool gbufOrShadow) {
    if (!jet.spawned || jm.body.indexCount == 0) return;
    Mat4 mJet = Mat4::fromPosYawPitchRoll(jet.x, jet.y, jet.z, jet.yaw, -jet.pitch, -jet.roll);
    auto push = [&](const Mat4& m, int mode, Vec3 base, float metal, float rough, Vec3 em, float cc, float mask) {
        DrawPush pc{m, {base, metal}, {0,0,0,rough}, {em, gbufOrShadow ? mask : cc}, {gbufOrShadow ? 0 : mode, 0, 0, 0}};
        vkCmdPushConstants(cmd, pl, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
    };
    // Airframe: tactical satin stealth metallic coat
    push(mJet, 2, {0.82f, 0.85f, 0.90f}, 0.68f, 0.28f, {0,0,0}, 0.72f, 0.82f);
    bindAndDrawMesh(cmd, jm.body);
    // Dark composite radar nosecone, serrated vectoring nozzles, missiles & intake interiors
    push(mJet, 3, {0.92f, 0.94f, 0.96f}, 0.42f, 0.48f, {0,0,0}, 0.25f, 0.35f);
    bindAndDrawMesh(cmd, jm.trim);
    // Visible cockpit interior (ejection seat, glareshield, pilot helmet)
    push(mJet, 3, {0.96f, 0.96f, 0.96f}, 0.12f, 0.58f, {0,0,0}, 0.15f, 0.15f);
    bindAndDrawMesh(cmd, jm.cockpit);
    // Retractable tricycle landing gear (retracted cleanly into bay when gearAnim < 0.08)
    if (jet.gearAnim > 0.08f) {
        Mat4 mGear = Mat4::mul(mJet, Mat4::fromPosYawPitchRoll(0.0f, (1.0f - jet.gearAnim) * 0.95f, 0.0f, 0, 0, 0, 1.0f, jet.gearAnim, 1.0f));
        push(mGear, 3, {0.90f, 0.92f, 0.94f}, 0.55f, 0.42f, {0,0,0}, 0.10f, 0.25f);
        bindAndDrawMesh(cmd, jm.gear);
    }
    // Gold/iridium stealth reflective bubble canopy
    push(mJet, 3, {0.72f, 0.54f, 0.16f}, 0.94f, 0.04f, {0,0,0}, 1.00f, 0.98f);
    bindAndDrawMesh(cmd, jm.canopy);
    if (!gbufOrShadow) {
        push(mJet, 5, {1.0f, 0.16f, 0.10f}, 0.0f, 0.1f, {2.8f, 0.24f, 0.14f}, 0.0f, 0.0f);
        bindAndDrawMesh(cmd, jm.navRed);
        push(mJet, 5, {0.10f, 1.0f, 0.34f}, 0.0f, 0.1f, {0.20f, 2.8f, 0.55f}, 0.0f, 0.0f);
        bindAndDrawMesh(cmd, jm.navGreen);
        push(mJet, 5, {0.96f, 0.98f, 1.0f}, 0.0f, 0.1f, {2.2f, 2.4f, 2.2f}, 0.0f, 0.0f);
        bindAndDrawMesh(cmd, jm.navWhite);
    }
}

void ApexRenderer::recordDrawCar(VkCommandBuffer cmd, VkPipelineLayout pl, const CarMeshes& cm, const AdaptedCar* customCar,
                                 const FitOptions& fit, const CarState& car, const RenderState& rs,
                                 int paintIdx, const Mat4& matCar, bool gbufOrShadow, bool skipGlass) {
    const auto& paint = kCarPaints[std::clamp(paintIdx, 0, 5)];
    const auto& tod = kTodPresets[std::clamp(rs.todIdx, 0, 3)];
    const auto& wth = kWeatherPresets[std::clamp(rs.weatherIdx, 0, 4)];
    float hlBoost = 2.1f + std::max(tod.lampPower, wth.rainMode > 0 ? 1.35f : 0.0f) * 1.9f;
    bool hazardPulse = (rs.player && rs.player->active) && (std::sin(rs.timeSec * 6.0f) > 0.1f);
    float tlBoost = (car.braking || hazardPulse) ? 4.1f : (1.18f + tod.lampPower * 1.05f);

    auto push = [&](const Mat4& m, int mode, Vec3 base, float metal, Vec3 flake, float rough, Vec3 em, float cc) {
        DrawPush pc{m, {base, metal}, {flake, rough}, {em, cc}, {mode, 0, 0, 0}};
        vkCmdPushConstants(cmd, pl, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
    };

    if (customCar) {
        float spinSign = fit.invertWheelSpin ? -1.0f : 1.0f;
        auto drawItem = [&](const CustomDrawItem& it, const Mat4& mm) {
            if (gbufOrShadow) {
                float mask = (it.role == 1 || it.role == 3) ? 0.92f : (it.role == 0 ? 0.80f : 0.10f);
                push(mm, 0, {1,1,1}, 0, {0,0,0}, 1, {0,0,0}, mask);
                bindAndDrawMesh(cmd, it.mesh);
                return;
            }
            if (it.role == 5) push(mm, 5, {1,0.97f,0.9f}, 0, {0,0,0}, 0.1f, {hlBoost, 0.95f*hlBoost, 0.82f*hlBoost}, 0);
            else if (it.role == 6) push(mm, 5, {0.82f,0.015f,0.012f}, 0, {0,0,0}, 0.16f, {tlBoost, 0.022f*tlBoost, 0.014f*tlBoost}, 0);
            else if (it.role == 1) { if (skipGlass) return; push(mm, 3, {0.008f,0.010f,0.015f}, 0.06f, {0,0,0}, 0.035f, {0,0,0}, 0.95f); }
            else if (it.role == 3) push(mm, 3, {0.85f,0.87f,0.90f}, 0.96f, {0,0,0}, 0.14f, {0,0,0}, 0.35f);
            else if (it.role == 2) push(mm, 3, {0.034f,0.037f,0.042f}, 0.08f, {0,0,0}, 0.35f, {0,0,0}, 0.28f);
            else if (fit.useSwatchPaint) push(mm, 2, paint.base, paint.metal, paint.flake, paint.rough, {0,0,0}, 1.0f);
            else push(mm, 2, it.baseColor, clampf(it.metallic,0.3f,0.9f), it.baseColor + Vec3{0.12f,0.12f,0.12f}, clampf(it.roughness,0.14f,0.42f), {0,0,0}, 1.0f);
            bindAndDrawMesh(cmd, it.mesh);
        };
        for (const auto& it : customCar->staticParts) drawItem(it, matCar);
        for (const auto& w : customCar->riggedWheels) {
            bool isF = fit.swapSteeringAxle ? !w.front : w.front;
            float st = isF ? car.steer * 0.55f : 0.0f;
            float sp = car.wheelSpin * spinSign * (customCar->wheelRadius / std::max(w.radius, 0.15f));
            Mat4 mw = Mat4::mul(matCar, Mat4::fromPosYawPitchRoll(w.pivot.x, w.pivot.y, w.pivot.z, st, sp, 0));
            for (const auto& wp : w.parts) drawItem(wp, mw);
        }
        return;
    }

    push(matCar, 2, paint.base, paint.metal, paint.flake, paint.rough, {0,0,0}, gbufOrShadow ? 0.92f : 1.0f); bindAndDrawMesh(cmd, cm.body);
    if (skipGlass && !gbufOrShadow && cm.cabin.indexCount > 0) {
        push(matCar, 3, {0.055f,0.058f,0.066f}, 0.05f, {0,0,0}, 0.86f, {0,0,0}, 0.0f);
        bindAndDrawMesh(cmd, cm.cabin);
    }
    if (skipGlass && !gbufOrShadow && cm.steerWheel.indexCount > 0) {
        Mat4 mSw = Mat4::mul(matCar, Mat4::fromPosYawPitchRoll(0.390f, 0.775f, 0.347f, 0.0f, 0.30f, -car.steer * 2.4f));
        push(mSw, 3, {0.10f,0.11f,0.12f}, 0.18f, {0,0,0}, 0.38f, {0,0,0}, 0.25f);
        bindAndDrawMesh(cmd, cm.steerWheel);
    }
    if (!skipGlass) {
        push(matCar, 3, {0.008f,0.010f,0.015f}, 0.06f, {0,0,0}, 0.035f, {0,0,0}, gbufOrShadow ? 0.92f : 0.95f);
        bindAndDrawMesh(cmd, cm.glass);
    }
    push(matCar, 3, {0.034f,0.037f,0.042f}, 0.08f, {0,0,0}, 0.34f, {0,0,0}, gbufOrShadow ? 0.18f : 0.28f); bindAndDrawMesh(cmd, cm.trim);
    push(matCar, 3, {0.85f,0.87f,0.90f}, 1.00f, {0,0,0}, 0.10f, {0,0,0}, gbufOrShadow ? 0.88f : 0.20f); bindAndDrawMesh(cmd, cm.chrome);
    push(matCar, 5, {1.0f,0.97f,0.90f}, 0.0f, {0,0,0}, 0.10f, {hlBoost, 0.95f*hlBoost, 0.82f*hlBoost}, 0.0f); bindAndDrawMesh(cmd, cm.head);
    push(matCar, 5, {0.82f,0.015f,0.012f}, 0.0f, {0,0,0}, 0.16f, {tlBoost, 0.022f*tlBoost, 0.014f*tlBoost}, 0.0f); bindAndDrawMesh(cmd, cm.tail);

    for (const auto& wo : cm.wheelOffsets) {
        float st = wo.front ? car.steer * 0.55f : 0.0f;
        Mat4 mw = cm.isBuiltInApxCar
            ? Mat4::mul(matCar, Mat4::fromPosYawPitchRoll(wo.x, wo.y, wo.z,
                  st + (wo.side < 0.0f ? kPi : 0.0f),
                  wo.side < 0.0f ? -car.wheelSpin : car.wheelSpin, 0.0f, 1.0f, 1.0f, 1.0f))
            : Mat4::mul(matCar, Mat4::fromPosYawPitchRoll(wo.x, wo.y, wo.z, st, car.wheelSpin, 0.0f, wo.side, 1, 1));
        push(mw, 3, {0.036f,0.038f,0.042f}, 0.00f, {0,0,0}, 0.88f, {0,0,0}, 0.0f); bindAndDrawMesh(cmd, cm.tire);
        push(mw, 3, {0.095f,0.102f,0.115f}, 0.82f, {0,0,0}, 0.26f, {0,0,0}, gbufOrShadow ? 0.45f : 0.12f); bindAndDrawMesh(cmd, cm.rim);
        if (!gbufOrShadow) {
            push(mw, 3, {0.88f,0.86f,0.82f}, 0.85f, {0,0,0}, 0.32f, {0,0,0}, 0.0f); bindAndDrawMesh(cmd, cm.brake);
        }
    }
}

void ApexRenderer::recordDrawCarGlass(VkCommandBuffer cmd, VkPipelineLayout pl, const CarMeshes& cm, const AdaptedCar* customCar,
                                      const CarState& /*car*/, const Mat4& matCar) {
    auto pushGlass = [&](const Mat4& m) {
        DrawPush pc{m, {{0.014f, 0.020f, 0.028f}, 0.03f}, {{0,0,0}, 0.04f}, {{0,0,0}, 0.95f}, {3, 0, 1, 0}};
        vkCmdPushConstants(cmd, pl, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
    };
    if (customCar) {
        for (const auto& it : customCar->staticParts) {
            if (it.role == 1) { pushGlass(matCar); bindAndDrawMesh(cmd, it.mesh); }
        }
        return;
    }
    if (cm.glass.indexCount > 0) {
        pushGlass(matCar);
        bindAndDrawMesh(cmd, cm.glass);
    }
}


void ApexRenderer::recordDrawWorld(VkCommandBuffer cmd, VkDescriptorSet uboSet, uint32_t frameIdx,
                                   const WorldMeshes& world, const ForestMeshes& forest,
                                   const CarMeshes& cm, const JetMeshes& jm, const AdaptedCar* customCar,
                                   const FitOptions& fit, const CarState& car, const RenderState& rs,
                                   const std::vector<TrafficCar>& traffic, const Mat4& matCar,
                                   const Frustum& frustum, bool isCube, bool isRefl, bool useRtHw,
                                   const std::vector<RemotePeer>* remotePeers) {
    bool rtOk = useRtHw && rt_.ready() && pipePbrMainRt_ && pipeInstMainRt_ && !isCube && !isRefl;
    VkPipelineLayout plPbr = rtOk ? plPbrRt_ : plPbr_;
    VkPipelineLayout plInst = rtOk ? plInstRt_ : plInst_;
    VkPipeline pipePbr = isCube ? pipePbrCube_ : (isRefl ? pipePbrRefl_ : (rtOk ? pipePbrMainRt_ : pipePbrMain_));
    VkPipeline pipeInst = isCube ? pipeInstCube_ : (isRefl ? pipeInstRefl_ : (rtOk ? pipeInstMainRt_ : pipeInstMain_));
    VkPipeline pipeGrass = rtOk ? pipeInstGrassRt_ : pipeInstGrass_;
    VkPipeline pipeSky = isCube ? pipeSkyCube_ : (isRefl ? pipeSkyRefl_ : pipeSkyMain_);
    VkDescriptorSet dsBase = isCube ? dsPbrCubeSafe_ : (isRefl ? dsPbrReflSafe_ : dsPbrRoad_);
    Mat4 id = Mat4::identity();
    auto pushPbr = [&](const Mat4& m, int mode, float metal, float rough, Vec3 em = {0,0,0}, float cc = 0.0f, Vec3 base = {1,1,1}) {
        DrawPush pc{m, {base, metal}, {0,0,0,rough}, {em, cc}, {mode,0,0,0}};
        vkCmdPushConstants(cmd, plPbr, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
    };

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipePbr);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 0, 1, &uboSet, 0, nullptr);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 1, 1, &dsBase, 0, nullptr);
    if (rtOk) {
        VkDescriptorSet rtDs = rt_.descriptorSet(frameIdx);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 2, 1, &rtDs, 0, nullptr);
    }

    pushPbr(id, 0, 0.02f, 0.92f); bindAndDrawMesh(cmd, world.roadMesh);
    if (world.subRoadsMesh.indexCount > 0) bindAndDrawMesh(cmd, world.subRoadsMesh);

    if (!isCube && !isRefl) vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 1, 1, &dsPbrJungle_, 0, nullptr);
    pushPbr(id, 0, 0.0f, 0.88f); bindAndDrawMesh(cmd, world.jungleRoadMesh);
    if (world.subDirtMesh.indexCount > 0) bindAndDrawMesh(cmd, world.subDirtMesh);

    if (!isCube && !isRefl) vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 1, 1, &dsPbrAirport_, 0, nullptr);
    pushPbr(id, 0, 0.02f, 0.84f); bindAndDrawMesh(cmd, world.airportRunwayMesh);

    if (!isCube && !isRefl) vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 1, 1, &dsPbrConc_, 0, nullptr);
    pushPbr(id, 0, 0.0f, 0.96f); bindAndDrawMesh(cmd, world.airportApronMesh);

    // Architectural trim surfaces (viaduct box girders, piers, gallery roof, city podiums, colonnades, curbs) share ONE 8-band PBR trim sheet!
    if (!isCube && !isRefl) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 1, 1, &dsPbrTrim_, 0, nullptr);
        pushPbr(id, 8, 0.12f, 0.92f);
    } else {
        pushPbr(id, 0, 0.0f, 0.96f);
    }
    bindAndDrawMesh(cmd, world.concMesh);
    bindAndDrawMesh(cmd, world.cityPlazaMesh);

    if (!isCube && !isRefl) vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 1, 1, &dsPbrCity_, 0, nullptr);
    pushPbr(id, 6, 0.82f, 0.14f); bindAndDrawMesh(cmd, world.cityFacadeMesh);
    pushPbr(id, 7, 0.15f, 0.10f); bindAndDrawMesh(cmd, world.cityBillboardMesh);

    if (!isCube && !isRefl) vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 1, 1, &dsPbrRail_, 0, nullptr);
    pushPbr(id, 0, 0.72f, 0.34f); drawActiveRail(cmd, world);
    if (!isCube && !isRefl) vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 1, 1, &dsPbrWhite_, 0, nullptr);
    pushPbr(id, 0, 0.74f, 0.32f); bindAndDrawMesh(cmd, world.lampPostMesh);
    if (world.propsMesh.indexCount > 0) { pushPbr(id, 0, 0.08f, 0.80f); bindAndDrawMesh(cmd, world.propsMesh); }
    if (world.trainTrackMesh.indexCount > 0) {
        pushPbr(id, 0, 0.24f, 0.72f);
        bindAndDrawMesh(cmd, world.trainTrackMesh);
    }
    if (rs.hasTrain && world.trainLocoMesh.indexCount > 0) {
        const AlpineTrainState& tr = rs.train;
        pushPbr(tr.cars[0].model, 0, 0.42f, 0.28f);
        bindAndDrawMesh(cmd, world.trainLocoMesh);
        for (int ti = 1; ti < AlpineTrainState::kCarCount; ++ti) {
            pushPbr(tr.cars[ti].model, 0, 0.34f, 0.32f);
            bindAndDrawMesh(cmd, world.trainCoachMesh);
        }
        if (world.trainGlowMesh.indexCount > 0) {
            DrawPush gpc{tr.cars[0].model, {1.0f, 0.94f, 0.76f, 0.0f}, {0,0,0,0.2f}, {2.8f, 2.4f, 1.6f, 0.0f}, {0, 0, 0, 0}};
            vkCmdPushConstants(cmd, plPbr, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &gpc);
            bindAndDrawMesh(cmd, world.trainGlowMesh);
        }
    }

    // Spinning shattered barrier debris chunks
    if (!car.debris.empty() && !isCube) {
        for (const auto& db : car.debris) {
            Mat4 md = Mat4::fromPosYawPitchRoll(db.x, db.y, db.z, db.ry, db.rx, db.rz);
            pushPbr(md, 3, 0.78f, 0.32f, {0,0,0}, 0.25f, {0.72f, 0.75f, 0.80f});
            bindAndDrawMesh(cmd, cm.railDebris);
        }
    }

    // RT Showcase Architectural Landmarks (Mirror Plaza chrome arches + curtain walls + LEDs, Gallery ribs, Glass Overlook!)
    pushPbr(id, 3, 0.98f, 0.02f, {0,0,0}, 1.00f, {0.95f, 0.97f, 1.00f}); bindAndDrawMesh(cmd, world.showcaseChromeMesh);
    pushPbr(id, 3, 0.98f, 0.02f, {0,0,0}, 1.00f, {0.80f, 0.88f, 0.96f}); bindAndDrawMesh(cmd, world.showcaseGlassMesh);
    pushPbr(id, 5, 0.0f,  0.10f, {1.4f, 1.5f, 1.6f}, 0.0f, {0.2f, 0.2f, 0.2f}); bindAndDrawMesh(cmd, world.showcaseGlowMesh);

    float lp = 0.65f + std::max(kTodPresets[rs.todIdx].lampPower, kWeatherPresets[rs.weatherIdx].rainMode > 0 ? 1.15f : 0.0f) * 2.2f;
    pushPbr(id, 5, 0.0f, 0.1f, {1.0f*lp, 0.82f*lp, 0.48f*lp}); bindAndDrawMesh(cmd, world.lampBulbMesh);

    // 4x4 Frustum + Occlusion culled Terrain chunks (with generous guard band!)
    pushPbr(id, 1, 0.0f, 0.92f);
    for (int c = 0; c < 16; ++c) {
        const auto& tc = world.terrainChunks[c];
        if (!isCube && !frustum.intersectsAABB(tc.aabbMin, tc.aabbMax, 28.0f)) {
            if (!isRefl) culledChunks_++;
            continue;
        }
        if (!isCube && !isRefl && !occ_.isAABBVisible(tc.aabbMin, tc.aabbMax, rs.camPos, 28.0f)) {
            occludedChunks_++;
            culledChunks_++;
            continue;
        }
        if (!isRefl && !isCube) drawnChunks_++;
        bindAndDrawMesh(cmd, tc.mesh);
    }

    // Instanced Forest, Palms, Boulders, Shrubs & Grass (Spatial Frustum Culling + LOD0/LOD1 + Potato/Custom Dist & Density!)
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeInst);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plInst, 0, 1, &uboSet, 0, nullptr);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plInst, 1, 1, &dsInst_, 0, nullptr);
    if (rtOk) {
        VkDescriptorSet rtDs = rt_.descriptorSet(frameIdx);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plInst, 2, 1, &rtDs, 0, nullptr);
    }
    recordDrawForestCulled(cmd, forest, frustum, rs.camPos, false, isCube, isRefl, pipeInst, pipeGrass, plInst,
                           !rs.potatoMode && rs.grassDensity > 0.03f, rs.drawDistScale, rs.potatoMode ? 0.0f : rs.grassDensity);

    // Player Car, Driver Avatar (On-Foot Free Explore), Remote Multiplayer Peers & AI Traffic
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipePbr);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 0, 1, &uboSet, 0, nullptr);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 1, 1, isCube ? &dsPbrCubeSafe_ : (isRefl ? &dsPbrReflSafe_ : &dsPbrWhite_), 0, nullptr);
    if (rtOk) {
        VkDescriptorSet rtDs = rt_.descriptorSet(frameIdx);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 2, 1, &rtDs, 0, nullptr);
    }
    const bool seeThroughPlayerGlass = false; // Opaque dark-tinted privacy glass (matches SU7 Ultra)
    if (!isCube) recordDrawCar(cmd, plPbr, cm, customCar, fit, car, rs, rs.paintIdx, matCar, false, seeThroughPlayerGlass);
    // Render active character seated inside the racing cabin when driving (visible through Fresnel glass)
    if (seeThroughPlayerGlass && (!rs.player || !rs.player->active) && !(rs.jet && rs.jet->active)) {
        const bool drawToon = cm.hasCitlali && pipeToon_ && pipeToonOutline_;
        Vec3 rgt{matCar.m[0], matCar.m[1], matCar.m[2]};
        Vec3 upv{matCar.m[4], matCar.m[5], matCar.m[6]};
        Vec3 fwd{matCar.m[8], matCar.m[9], matCar.m[10]};
        Vec3 dPos = Vec3{car.x, car.y, car.z} + rgt * (0.390f) + upv * (-0.631f) + fwd * (-0.193f);
        PlayerState seatedPl{};
        seatedPl.active = true;
        seatedPl.x = dPos.x; seatedPl.y = dPos.y; seatedPl.z = dPos.z;
        seatedPl.yaw = car.yaw;
        float clipFloorY = car.y + 0.387f;
        recordDrawDriver(cmd, plPbr, uboSet, cm, seatedPl, rs, false, drawToon);
        if (drawToon) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipePbr);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 0, 1, &uboSet, 0, nullptr);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 1, 1, &dsPbrWhite_, 0, nullptr);
            if (rtOk) {
                VkDescriptorSet rtDs = rt_.descriptorSet(frameIdx);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 2, 1, &rtDs, 0, nullptr);
            }
        }
    }
    if (!isCube && rs.player && rs.player->active && !rs.player->firstPerson) {
        const bool drawToon = !isRefl && cm.hasCitlali && pipeToon_ && pipeToonOutline_;
        recordDrawDriver(cmd, plPbr, uboSet, cm, *rs.player, rs, false, drawToon);
        if (drawToon) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipePbr);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 0, 1, &uboSet, 0, nullptr);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 1, 1, &dsPbrWhite_, 0, nullptr);
            if (rtOk) {
                VkDescriptorSet rtDs = rt_.descriptorSet(frameIdx);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 2, 1, &rtDs, 0, nullptr);
            }
        }
    }
    if (!isCube && rs.jet && rs.jet->spawned) {
        recordDrawJet(cmd, plPbr, jm, *rs.jet, false);
    }
    if (!isCube && remotePeers) {
        FitOptions noFit{};
        for (const auto& rp : *remotePeers) {
            if (!rp.active) continue;
            CarState rc{};
            rc.x = rp.rx; rc.y = rp.ry; rc.z = rp.rz;
            rc.yaw = rp.ryaw; rc.pitch = rp.rpitch; rc.roll = rp.rroll;
            rc.steer = rp.rsteer; rc.wheelSpin = rp.wheelSpin;
            rc.boosting = rp.boosting; rc.braking = rp.braking;
            Mat4 mPeer = Mat4::fromPosYawPitchRoll(rc.x, rc.y, rc.z, rc.yaw, -rc.pitch, rc.roll);
            recordDrawCar(cmd, plPbr, cm, nullptr, noFit, rc, rs, rp.paintIdx, mPeer, false);
        }
    }
    float tfMaxDist = 380.0f * clampf(rs.drawDistScale, 0.35f, 1.4f);
    for (const auto& tc : traffic) {
        if (std::hypot(tc.pos.x - car.x, tc.pos.z - car.z) > tfMaxDist) continue;
        Mat4 mt = Mat4::fromPosYawPitchRoll(tc.pos.x, tc.pos.y, tc.pos.z, tc.yaw, -tc.pitch, 0, 0.95f, 0.98f, 0.95f);
        DrawPush pc{mt, {tc.color, 0.65f}, {tc.color + Vec3{0.12f,0.12f,0.12f}, 0.22f}, {0,0,0,0.92f}, {2,0,0,0}};
        vkCmdPushConstants(cmd, plPbr, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
        bindAndDrawMesh(cmd, cm.trafficVariantCount > 0 ? cm.trafficVariants[0] : cm.tfBody);
        pc.uBaseMetal = {0.05f,0.07f,0.10f,0.25f}; pc.uFlakeRough = {0,0,0,0.04f}; pc.uEmissiveCC = {0,0,0,1.0f}; pc.uFlags[0] = 3;
        vkCmdPushConstants(cmd, plPbr, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
        bindAndDrawMesh(cmd, cm.tfGlass);
    }

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeSky);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost2_, 0, 1, &uboSet, 0, nullptr);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost2_, 1, 1, &dsSky_, 0, nullptr);
    vkCmdDraw(cmd, 3, 1, 0, 0);
}

void ApexRenderer::presentImageWithUI(VkCommandBuffer cmd, VkContext& vk, uint32_t swapImgIdx,
                                      VkDescriptorSet blitDs, const HudRenderer& hud) {
    VkClearValue cv{}; cv.color = {{0,0,0,1}};
    VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    bi.renderPass = vk.presentRenderPass; bi.framebuffer = vk.swapFramebuffers[swapImgIdx];
    bi.renderArea = {{0,0},{vk.swapExtent.width, vk.swapExtent.height}};
    bi.clearValueCount = 1; bi.pClearValues = &cv;
    vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport vp{0, 0, (float)vk.swapExtent.width, (float)vk.swapExtent.height, 0.0f, 1.0f};
    VkRect2D sc{{0,0},{vk.swapExtent.width, vk.swapExtent.height}};
    vkCmdSetViewport(cmd, 0, 1, &vp);
    vkCmdSetScissor(cmd, 0, 1, &sc);

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeBlitSwap_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 1, 1, &blitDs, 0, nullptr);
    vkCmdDraw(cmd, 3, 1, 0, 0);

    if (hud.activeVerts > 0) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeUI_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plUI_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plUI_, 1, 1, &dsUI_, 0, nullptr);
        float invSc[4] = {1.0f / vk.swapExtent.width, 1.0f / vk.swapExtent.height, 0, 0};
        vkCmdPushConstants(cmd, plUI_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, 16, invSc);
        VkDeviceSize off = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &hud.vertexBuf.buffer, &off);
        vkCmdDraw(cmd, hud.activeVerts, 1, 0, 0);
    }
    vkCmdEndRenderPass(cmd);
}

void ApexRenderer::renderGeneratedPresent(VkContext& vk, uint32_t swapImgIdx, int slot, const HudRenderer& hud) {
    if (!descriptorsInitialized_) return;
    // slot 0..2 = fgMid_[slot] (interpolated frames), slot < 0 = fgImg_[fgCur_] (real frame!)
    VkDescriptorSet ds = (slot >= 0 && slot < 3) ? dsBlitMid_[slot] : dsBlitFg_[fgCur_];
    presentImageWithUI(vk.cmds[vk.frameIdx], vk, swapImgIdx, ds, hud);
}

bool ApexRenderer::copyFgMidToSwapchain(VkContext& vk, uint32_t swapImgIdx, int midIdx, const HudRenderer& hud) {
    if (!fgValid_ || !ffx_.fgReady() || !descriptorsInitialized_) return false;
    int idx = std::clamp(midIdx, 0, std::max(0, lastFgCount_ - 1));
    presentImageWithUI(vk.cmds[vk.frameIdx], vk, swapImgIdx, dsBlitMid_[idx], hud);
    return true;
}

bool ApexRenderer::readbackPhotoRGBA(VkContext& vk, std::vector<uint8_t>& outRgba, uint32_t& outW, uint32_t& outH) {
    if (!fgImg_[0].image || outW_ == 0 || outH_ == 0) return false;
    outW = outW_;
    outH = outH_;
    return vk.readbackImageRGBA(fgImg_[0].image, outW_, outH_, fgImg_[0].layout, VK_FORMAT_R8G8B8A8_UNORM, outRgba);
}

bool ApexRenderer::readPhotoReadbackBuffer(std::vector<uint8_t>& outRgba, uint32_t& outW, uint32_t& outH) const {
    if (!photoReadbackBuf_.mapped || photoRbW_ == 0 || photoRbH_ == 0) return false;
    const size_t sz = (size_t)photoRbW_ * photoRbH_ * 4;
    outRgba.resize(sz);
    std::memcpy(outRgba.data(), photoReadbackBuf_.mapped, sz);
    outW = photoRbW_;
    outH = photoRbH_;
    return true;
}

void ApexRenderer::renderFrame(VkContext& vk, uint32_t swapImgIdx,
                               const RenderState& rs,
                               const CarState& car,
                               const FitOptions& fit,
                               const AdaptedCar* customCar,
                               const std::vector<TrafficCar>& traffic,
                               const std::vector<SmokePuff>& smoke,
                               const WorldMeshes& world,
                               const ForestMeshes& forest,
                               const CarMeshes& cm,
                               const JetMeshes& jm,
                               const TextureSet& tex,
                               const HudRenderer& hud,
                               const std::vector<RemotePeer>* remotePeers) {
    if (!descriptorsInitialized_) writeDescriptorSets(vk, tex, world);
    if (vrsAttSupported_ && rs.vrsOn != vrsAppliedOn_) {
        updateVrsMap(vk, rs.vrsOn);
    }
    frameCount_++;
    culledChunks_ = 0;
    drawnChunks_ = 0;
    occludedChunks_ = 0;
    forestDrawCalls_ = 0;
    forestChunksVisible_ = 0;
    VkCommandBuffer cmd = vk.cmds[vk.frameIdx];
    const auto& tod = kTodPresets[std::clamp(rs.todIdx, 0, 3)];
    const auto& wth = kWeatherPresets[std::clamp(rs.weatherIdx, 0, 4)];

    int activeRtMode = rs.rtMode;
    if (activeRtMode == 3 && !ptReady()) {
        activeRtMode = (rt_.ready() && pipePbrMainRt_ && pipeWaterMainRt_) ? 1 : (computeReady_ ? 2 : 0);
    }
    if (activeRtMode == 1 && (!rt_.ready() || !pipePbrMainRt_ || !pipeWaterMainRt_)) {
        activeRtMode = computeReady_ ? 2 : 0;
    }
    if (activeRtMode == 2 && !computeReady_) activeRtMode = 0;
    bool rtHwActive = (activeRtMode == 1 || activeRtMode == 3);

    bool useFsr3  = (rs.upMode == 1 && ffx_.fsr3Ready());
    bool useSgsr2 = (rs.upMode == 2 && ffx_.sgsr2Ready());
    bool useUp    = useFsr3 || useSgsr2;
    bool useFg    = ((rs.fgMult >= 2 || rs.frameGenOn) && ffx_.fgReady());

    auto setVP = [&](uint32_t w, uint32_t h) {
        VkViewport vp{0, 0, (float)w, (float)h, 0.0f, 1.0f};
        VkRect2D sc{{0,0},{w,h}};
        vkCmdSetViewport(cmd, 0, 1, &vp);
        vkCmdSetScissor(cmd, 0, 1, &sc);
    };
    auto beginRp = [&](VkRenderPass rp, VkFramebuffer fb, uint32_t w, uint32_t h, Vec4 clearCol, bool hasColor, bool hasDepth) {
        VkClearValue cvs[2]{}; uint32_t cc = 0;
        if (hasColor) { cvs[cc].color = {{clearCol.x, clearCol.y, clearCol.z, clearCol.w}}; cc++; }
        if (hasDepth) { cvs[cc].depthStencil = {1.0f, 0}; cc++; }
        VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        bi.renderPass = rp; bi.framebuffer = fb;
        bi.renderArea = {{0,0},{w,h}}; bi.clearValueCount = cc; bi.pClearValues = cvs;
        vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
        setVP(w, h);
    };

    float aspect = (float)outW_ / std::max(1.0f, (float)outH_);
    Mat4 projUnjit = Mat4::perspectiveVK(rs.camFov, aspect, 0.25f, 1600.0f);
    Mat4 proj = projUnjit;
    Vec2 jitPx{0.0f, 0.0f}, jitNdc{0.0f, 0.0f};
    if (useUp) {
        jitPx = FfxAndSgsr::haltonJitterPx(frameCount_, W_, outW_);
        jitNdc.x = jitPx.x * (2.0f / (float)W_);
        jitNdc.y = jitPx.y * (2.0f / (float)H_);
        proj.m[8] += jitNdc.x;
        proj.m[9] += jitNdc.y;
    } else if (std::fabs(rs.photoJitNdc.x) > 1e-6f || std::fabs(rs.photoJitNdc.y) > 1e-6f) {
        jitNdc = rs.photoJitNdc;
        proj.m[8] += jitNdc.x;
        proj.m[9] += jitNdc.y;
    }
    Vec3 camFwdRaw = (rs.camTarget - rs.camPos).normalized();
    Vec3 camUp{0.0f, 1.0f, 0.0f};
    if (std::fabs(rs.camRoll) > 1e-4f) {
        Vec3 rightV = Vec3::cross(camFwdRaw, camUp).normalized();
        camUp = (camUp * std::cos(rs.camRoll) + rightV * std::sin(rs.camRoll)).normalized();
    }
    Mat4 view = Mat4::lookAt(rs.camPos, rs.camTarget, camUp);
    Mat4 vp = Mat4::mul(proj, view);
    Mat4 vpUnjit = Mat4::mul(projUnjit, view);

    // Wide guard-band culling frustum (+40% FOV!) so quick camera turns NEVER expose missing sides!
    Mat4 cullProj = Mat4::perspectiveVK(std::min(rs.camFov * 1.40f, 2.15f), aspect, 0.1f, 1750.0f);
    Frustum cullFrustum = Frustum::fromVP(Mat4::mul(cullProj, view));
    occ_.buildFrame(vpUnjit, rs.camPos);

    float snapX = std::round(car.x / 0.25f) * 0.25f;
    float snapY = std::round(car.y / 0.25f) * 0.25f;
    float snapZ = std::round(car.z / 0.25f) * 0.25f;
    Vec3 lEye = Vec3{snapX, snapY, snapZ} + tod.sunDir * 72.0f;
    Mat4 lView = Mat4::lookAt(lEye, {snapX, snapY, snapZ}, {0,1,0});
    Mat4 lProj = Mat4::orthoVK(-48, 48, -48, 48, 4.0f, 165.0f);
    Mat4 lightVP = Mat4::mul(lProj, lView);

    Vec3 reflEye{rs.camPos.x, 2.0f*kLakeY - rs.camPos.y, rs.camPos.z};
    Vec3 reflTgt{rs.camTarget.x, 2.0f*kLakeY - rs.camTarget.y, rs.camTarget.z};
    Mat4 rView = Mat4::lookAt(reflEye, reflTgt, {0,1,0});
    Mat4 reflVP = Mat4::mul(projUnjit, rView);
    Frustum reflFrustum = Frustum::fromVP(Mat4::mul(cullProj, rView));

    float offX = customCar ? fit.offsetX : 0.0f;
    float offY = customCar ? fit.offsetY : 0.0f;
    float offZ = customCar ? fit.offsetZ : 0.0f;
    float sy = std::sin(car.yaw), cy = std::cos(car.yaw);
    Mat4 matCar = Mat4::fromPosYawPitchRoll(car.x + cy*offX + sy*offZ, car.y + offY, car.z - sy*offX + cy*offZ,
                                            car.yaw, -car.pitch + car.suspPitch, car.roll + car.suspRoll);

    // Distance + facing check for planar water reflection (skipped far away, facing away, potato, or toggle off!)
    Vec3 camFwd = camFwdRaw;
    float lakeDx = kLakeCX - rs.camPos.x, lakeDz = kLakeCZ - rs.camPos.z;
    float lakeDist = std::hypot(lakeDx, lakeDz);
    bool facingLake = (lakeDist < 220.0f) || ((camFwd.x * lakeDx + camFwd.z * lakeDz) / std::max(lakeDist, 1.0f) > -0.35f);
    bool nearLake = (lakeDist < 280.0f) && facingLake;
    bool nearRiver = (rs.camPos.x > 100.0f && rs.camPos.x < 760.0f &&
                      std::fabs(rs.camPos.z - riverCenterZ(rs.camPos.x)) < 130.0f);
    bool needPlanar = rs.waterReflOn && !rs.potatoMode && (rs.camPos.y > kLakeY + 0.05f) && (nearLake || nearRiver) && (!rtHwActive || nearRiver || lakeDist < 340.0f);

    if (rs.potatoMode) {
        activeRtMode = 0;
        rtHwActive = false;
    }

    fillGlobalUBO(*static_cast<GlobalUBO*>(uboMainBuf_[vk.frameIdx].mapped), rs, vp, view, proj, lightVP, reflVP,
                  rs.camPos, car, fit, customCar, false, needPlanar, false, rtHwActive, activeRtMode, jitNdc);
    if (needPlanar) {
        fillGlobalUBO(*static_cast<GlobalUBO*>(uboReflBuf_[vk.frameIdx].mapped), rs, reflVP, rView, projUnjit, lightVP, reflVP,
                      reflEye, car, fit, customCar, false, false, true, false, 0, {0,0});
    }

    // Sync dynamic breakable guardrail index buffer (zero overhead unless a rail breaks!)
    syncRailIndexBuffer(world, car);

    // Lay persistent rubber tire skid marks behind both rear tires during drifts, lockup brakes & wheelspin
    if (rs.racing && !car.inWater && !(rs.jet && rs.jet->active) && !(rs.player && rs.player->active)) {
        bool layingSkid = (car.drifting && car.slip > 0.34f && car.speed > 22.0f) || car.lockedBrakes;
        if (layingSkid) {
            float hw = customCar ? customCar->halfW * 0.82f : 0.88f;
            float rZ = customCar ? -customCar->halfL * 0.60f : -1.34f;
            float bx = car.x + cy * offX + sy * offZ;
            float bz = car.z - sy * offX + cy * offZ;
            Vec3 curL{bx + sy * rZ - cy * hw, car.y + 0.06f, bz + cy * rZ + sy * hw};
            Vec3 curR{bx + sy * rZ + cy * hw, car.y + 0.06f, bz + cy * rZ - sy * hw};
            float skA = clampf(std::max(car.slip * 1.45f, car.lockedBrakes ? 0.68f : 0.45f), 0.30f, 0.94f);
            if (hasLastSkid_) {
                float dL = std::hypot(curL.x - lastSkidL_.x, curL.z - lastSkidL_.z);
                if (dL > 0.36f && dL < 4.5f) {
                    emitSkidQuad(lastSkidL_, curL, cy, -sy, lastSkidAlpha_, skA);
                    emitSkidQuad(lastSkidR_, curR, cy, -sy, lastSkidAlpha_, skA);
                    lastSkidL_ = curL; lastSkidR_ = curR; lastSkidAlpha_ = skA;
                } else if (dL >= 4.5f) {
                    lastSkidL_ = curL; lastSkidR_ = curR; lastSkidAlpha_ = 0.0f;
                }
            } else {
                lastSkidL_ = curL; lastSkidR_ = curR; lastSkidAlpha_ = 0.0f;
                hasLastSkid_ = true;
            }
        } else {
            hasLastSkid_ = false;
        }
    } else {
        hasLastSkid_ = false;
    }

    // ---- PASS 0: BATCHED COMPUTE (TLAS + CS Proxy + GPU Indirect Particle Simulation!) ----
    if (rtHwActive) {
        rt_.updateTLAS(cmd, vk, vk.frameIdx, car, matCar, rs.paintIdx, traffic, forest, rs.quality, rs.player, rs.jet);
    }
    if (activeRtMode == 2 || (rs.vxgiOn && vxgiReady_ && !rs.potatoMode && ((frameCount_ & 3u) == 1u || cubeDirty_))) {
        rt_.updateProxyScene(car, rs.paintIdx, traffic, forest, rs.player, rs.jet);
    }
    if (gpuPartsReady_) {
        spawnScratch_.clear();
        auto rndP = [&]() { partRng_ = partRng_ * 1664525u + 1013904223u; return (float)(partRng_ & 0xFFFFFFu) / (float)0x1000000u; };
        float ageGate = std::max(rs.frameDtSec, 0.025f) * 1.25f;
        if (rs.smokeDensity > 0.02f) {
            for (const auto& sp : smoke) {
                if (sp.age > ageGate || spawnScratch_.size() >= kMaxGpuSpawns) continue;
                float gKind = (sp.kind == 1) ? 1.0f : ((sp.kind == 5) ? 2.0f : 0.0f);
                float baseA = (sp.kind == 1) ? 0.48f : ((sp.kind == 2) ? 0.24f : ((sp.kind == 3) ? 0.54f : ((sp.kind == 5) ? 1.0f : 0.46f)));
                float s0 = (sp.kind == 5) ? (sp.size * 1.1f) : (sp.size * 0.68f);
                float s1 = (sp.kind == 5) ? (sp.size * 0.35f) : (sp.size * 1.85f);
                spawnScratch_.push_back({
                    {sp.x, sp.y, sp.z, 0.0f},
                    {sp.vx, sp.vy, sp.vz, std::max(sp.life, 0.20f)},
                    {sp.r, sp.g, sp.b, gKind},
                    {s0, s1, baseA, rndP()}
                });
            }
        }
        // Controlled GPU drift tire smoke only during real high-angle drifts (every 2nd frame)
        if (rs.racing && !car.inWater && rs.smokeDensity > 0.05f &&
            car.drifting && car.slip > 0.38f && (frameCount_ % 2u == 0u) &&
            !(rs.jet && rs.jet->active) && !(rs.player && rs.player->active)) {
            float hw = customCar ? customCar->halfW * 0.84f : 0.89f;
            float rZ = customCar ? -customCar->halfL * 0.62f : -1.36f;
            float bx = car.x + cy * offX + sy * offZ;
            float bz = car.z - sy * offX + cy * offZ;
            float dScale = clampf(rs.smokeDensity, 0.4f, 1.5f);
            for (float s : {-hw, hw}) {
                if (spawnScratch_.size() >= kMaxGpuSpawns) break;
                float jx = (rndP() - 0.5f) * 0.28f;
                float jz = (rndP() - 0.5f) * 0.28f;
                float px = bx + sy * rZ + cy * s + jx;
                float pz = bz + cy * rZ - sy * s + jz;
                float py = car.y + 0.20f + rndP() * 0.14f;
                Vec3 vel{-sy * (1.0f + rndP() * 1.4f) + (rndP() - 0.5f) * 1.2f,
                         0.65f + rndP() * 0.65f,
                         -cy * (1.0f + rndP() * 1.4f) + (rndP() - 0.5f) * 1.2f};
                float s0 = (0.48f + rndP() * 0.28f) * dScale;
                float s1 = (1.55f + rndP() * 0.85f) * dScale;
                float a  = clampf((0.32f + car.slip * 0.26f) * dScale, 0.25f, 0.62f);
                spawnScratch_.push_back({{px, py, pz, 0.0f}, {vel.x, vel.y, vel.z, 0.95f + rndP() * 0.55f}, {0.94f, 0.95f, 0.97f, 0.0f}, {s0, s1, a, rndP()}});
            }
        }
        // Fighter Jet GPU afterburner plasma trails & wingtip condensation contrails!
        if (rs.jet && rs.jet->spawned && rs.jet->active && spawnScratch_.size() + 8 < kMaxGpuSpawns) {
            Mat4 mJet = Mat4::fromPosYawPitchRoll(rs.jet->x, rs.jet->y, rs.jet->z, rs.jet->yaw, -rs.jet->pitch, -rs.jet->roll);
            auto xform = [&](float lx, float ly, float lz) -> Vec3 {
                return {
                    mJet.m[0]*lx + mJet.m[4]*ly + mJet.m[8]*lz  + mJet.m[12],
                    mJet.m[1]*lx + mJet.m[5]*ly + mJet.m[9]*lz  + mJet.m[13],
                    mJet.m[2]*lx + mJet.m[6]*ly + mJet.m[10]*lz + mJet.m[14]
                };
            };
            Vec3 backDir{-mJet.m[8], -mJet.m[9], -mJet.m[10]};
            if (rs.jet->flamePulse > 0.08f) {
                for (float side : {-0.72f, 0.72f}) {
                    Vec3 nz = xform(side, 1.74f, -7.25f);
                    Vec3 vP = backDir * (62.0f + rs.jet->flamePulse * 92.0f) + Vec3{(rndP()-0.5f)*2.2f, (rndP()-0.5f)*2.2f, (rndP()-0.5f)*2.2f};
                    Vec3 col = rs.jet->afterburner ? Vec3{1.0f, 0.56f, 0.22f} : Vec3{0.45f, 0.74f, 1.0f};
                    spawnScratch_.push_back({{nz.x, nz.y, nz.z, 0.0f}, {vP.x, vP.y, vP.z, 0.065f + rndP()*0.045f}, {col.x, col.y, col.z, 3.0f}, {0.42f, 0.14f, 0.62f, rndP()}});
                }
            }
            if (!rs.jet->onGround && rs.jet->speedMs > 58.0f) {
                for (float side : {-5.55f, 5.55f}) {
                    Vec3 wt = xform(side, 1.76f, -3.35f);
                    spawnScratch_.push_back({{wt.x, wt.y, wt.z, 0.0f}, {(rndP()-0.5f)*0.6f, (rndP()-0.5f)*0.4f, (rndP()-0.5f)*0.6f, 1.45f}, {0.95f, 0.97f, 1.0f, 4.0f}, {0.16f, 0.72f, 0.24f, rndP()}});
                }
            }
        }
        uint32_t spawnN = (uint32_t)spawnScratch_.size();
        if (spawnN > 0) {
            std::memcpy(spawnBuf_.mapped, spawnScratch_.data(), spawnN * sizeof(GpuParticle));
        }
        // Reset instanceCount in VkDrawIndirectCommand to 0 before atomicAdd compaction
        uint32_t zero = 0;
        vkCmdUpdateBuffer(cmd, indirectCmdBuf_.buffer, 4, 4, &zero);
        VkBufferMemoryBarrier bbPre{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        bbPre.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        bbPre.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        bbPre.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bbPre.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bbPre.buffer = indirectCmdBuf_.buffer; bbPre.offset = 0; bbPre.size = 16;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 1, &bbPre, 0, nullptr);

        Vec3 focusPos = (rs.jet && rs.jet->active) ? Vec3{rs.jet->x, rs.jet->y, rs.jet->z}
                      : ((rs.player && rs.player->active) ? Vec3{rs.player->x, rs.player->y, rs.player->z}
                                                          : Vec3{car.x, car.y, car.z});
        struct SimPC { Vec4 a, b, c; } spc{};
        spc.a = {clampf(rs.frameDtSec, 0.001f, 0.05f), rs.timeSec, (float)spawnCursor_, (float)spawnN};
        spc.b = {focusPos.x, focusPos.y, focusPos.z, (rs.todIdx >= 2) ? 1.0f : 0.0f};
        float motes = (wth.rainMode == 0 && !wth.snowFx && !rs.potatoMode) ? (rs.quality == 0 ? 32.0f : 64.0f) : 0.0f;
        spc.c = {rs.smokeDensity, motes, 0.65f, 0.35f};

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipePartSim_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plPartSim_, 0, 1, &dsPartSim_, 0, nullptr);
        vkCmdPushConstants(cmd, plPartSim_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(SimPC), &spc);
        vkCmdDispatch(cmd, (kMaxGpuParticles + 63u) / 64u, 1, 1);

        VkBufferMemoryBarrier bbPost[3]{};
        bbPost[0] = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, partBuf_.buffer, 0, partBuf_.size};
        bbPost[1] = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, aliveIdxBuf_.buffer, 0, aliveIdxBuf_.size};
        bbPost[2] = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_INDIRECT_COMMAND_READ_BIT, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, indirectCmdBuf_.buffer, 0, 16};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
                             0, 0, nullptr, 3, bbPost, 0, nullptr);
        spawnCursor_ = (spawnCursor_ + spawnN) % (kMaxGpuParticles - 128u);
    }

    // ---- PASS 1: LIVE ENVIRONMENT CUBEMAP (throttled: ULT 2, HIGH 3, BAL 4, POTATO 12!) ----
    static const struct { Vec3 d, u; } kCubeDirs[6] = {
        {{1,0,0},{0,-1,0}}, {{-1,0,0},{0,-1,0}}, {{0,1,0},{0,0,1}},
        {{0,-1,0},{0,0,-1}}, {{0,0,1},{0,-1,0}}, {{0,0,-1},{0,-1,0}}
    };
    const uint32_t tsBase = (uint32_t)vk.frameIdx * 16u;
    auto tsMark = [&](uint32_t slot) {
        if (tsQueryPool_) vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, tsQueryPool_, tsBase + slot);
    };
    if (tsQueryPool_) {
        if (tsHasData_[vk.frameIdx]) {
            uint64_t qRes[10]{};
            if (vkGetQueryPoolResults(vk.device, tsQueryPool_, tsBase, 10, sizeof(qRes), qRes, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
                auto ms = [&](int a, int b) -> float {
                    return (qRes[b] >= qRes[a]) ? (float)((double)(qRes[b] - qRes[a]) * (double)tsPeriodNs_ * 1e-6) : 0.0f;
                };
                static float sTot = 0, sCb = 0, sSh = 0, sVx = 0, sGb = 0, sRf = 0, sMn = 0, sFx = 0, sPp = 0, sCm = 0;
                sTot = sTot * 0.85f + ms(0, 9) * 0.15f;
                sCb  = sCb  * 0.85f + ms(0, 1) * 0.15f;
                sSh  = sSh  * 0.85f + ms(1, 2) * 0.15f;
                sVx  = sVx  * 0.85f + ms(2, 3) * 0.15f;
                sGb  = sGb  * 0.85f + ms(3, 4) * 0.15f;
                sRf  = sRf  * 0.85f + ms(4, 5) * 0.15f;
                sMn  = sMn  * 0.85f + ms(5, 6) * 0.15f;
                sFx  = sFx  * 0.85f + ms(6, 7) * 0.15f;
                sPp  = sPp  * 0.85f + ms(7, 8) * 0.15f;
                sCm  = sCm  * 0.85f + ms(8, 9) * 0.15f;
                std::snprintf(gpuTimingLine_, sizeof(gpuTimingLine_),
                              "GPU:%.1f CB:%.1f SH:%.1f VX:%.1f GB:%.1f RF:%.1f MN:%.1f FX:%.1f PP:%.1f CM:%.1f",
                              sTot, sCb, sSh, sVx, sGb, sRf, sMn, sFx, sPp, sCm);
            }
        }
        vkCmdResetQueryPool(cmd, tsQueryPool_, tsBase, 16);
        tsMark(0);
    }
    Mat4 cProj = Mat4::perspectiveVK(kPi * 0.5f, 1.0f, 0.4f, 1500.0f);
    Vec3 cEye = (rs.jet && rs.jet->active) ? Vec3{rs.jet->x, rs.jet->y + 2.2f, rs.jet->z} : Vec3{car.x, car.y + 1.15f, car.z};
    int cubeStride = (rs.potatoMode || rtHwActive) ? 16 : (rs.quality == 2 ? 5 : (rs.quality == 1 ? 8 : 10));
    static int sLastWthIdx = -1, sLastTodIdx = -1;
    if (sLastWthIdx != rs.weatherIdx || sLastTodIdx != rs.todIdx) {
        cubeDirty_ = true;
        sLastWthIdx = rs.weatherIdx;
        sLastTodIdx = rs.todIdx;
    }
    int startF = cubeDirty_ ? 0 : ((!rs.potatoMode && frameCount_ % cubeStride == 0) ? cubeCursor_ : -1);
    int endF = cubeDirty_ ? 6 : (startF >= 0 ? startF + 1 : -1);
    if (startF >= 0) {
        for (int f = startF; f < endF; ++f) {
            Mat4 cView = Mat4::lookAt(cEye, cEye + kCubeDirs[f].d, kCubeDirs[f].u);
            Mat4 cVP = Mat4::mul(cProj, cView);
            fillGlobalUBO(*static_cast<GlobalUBO*>(uboCubeBuf_[f].mapped), rs, cVP, cView, cProj, lightVP, reflVP,
                          cEye, car, fit, customCar, true, false, false, false, 0, {0,0});
            beginRp(rpCube_, cubeFbs_[f], kCubeSz, kCubeSz, {tod.fogColor, 1.0f}, true, true);
            recordDrawWorld(cmd, dsUboCube_[f], vk.frameIdx, world, forest, cm, jm, customCar, fit, car, rs, traffic, matCar, cullFrustum, true, false, false, remotePeers);
            vkCmdEndRenderPass(cmd);
        }
        if (cubeMips_ > 1 && (cubeDirty_ || endF == 6)) {
            vk.transitionImage(cmd, envCube_.image, VK_IMAGE_ASPECT_COLOR_BIT,
                               VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                               0, cubeMips_, 0, 6);
            vk.generateMipmaps(cmd, envCube_);
        }
        cubeDirty_ = false;
        cubeCursor_ = endF % 6;
    }

    tsMark(1);
    // ---- PASS 2: DIRECTIONAL SUN SHADOW MAP (ZERO tile clear/store when OFF or Potato Mode!) ----
    DrawPush shPc{Mat4::identity(), {1,1,1,0}, {0,0,0,0}, {0,0,0,0}, {0,0,0,0}};
    const bool runShadow = (rs.shadowOn && !rs.potatoMode);
    if (runShadow || !shadowCleared_) {
        beginRp(rpShadow_, fbShadow_, smapSz_, smapSz_, {0,0,0,0}, false, true);
        if (runShadow) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeShadow_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plShadow_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
        vkCmdPushConstants(cmd, plShadow_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &shPc);
        // Flat roads/runways never cast shadows (saves huge Mali vertex/tiler cost!)
        bindAndDrawMesh(cmd, world.concMesh);
        bindAndDrawMesh(cmd, world.cityPlazaMesh);
        bindAndDrawMesh(cmd, world.cityFacadeMesh);
        drawActiveRail(cmd, world);
        bindAndDrawMesh(cmd, world.lampPostMesh);
        if (world.propsMesh.indexCount > 0) bindAndDrawMesh(cmd, world.propsMesh);
        if (world.trainTrackMesh.indexCount > 0) bindAndDrawMesh(cmd, world.trainTrackMesh);
        if (rs.hasTrain && world.trainLocoMesh.indexCount > 0) {
            const AlpineTrainState& tr = rs.train;
            DrawPush tpc = shPc;
            tpc.uModel = tr.cars[0].model;
            vkCmdPushConstants(cmd, plShadow_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &tpc);
            bindAndDrawMesh(cmd, world.trainLocoMesh);
            for (int ti = 1; ti < AlpineTrainState::kCarCount; ++ti) {
                tpc.uModel = tr.cars[ti].model;
                vkCmdPushConstants(cmd, plShadow_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &tpc);
                bindAndDrawMesh(cmd, world.trainCoachMesh);
            }
            vkCmdPushConstants(cmd, plShadow_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &shPc);
        }
        bindAndDrawMesh(cmd, world.showcaseChromeMesh);
        bindAndDrawMesh(cmd, world.showcaseGlassMesh);
        recordDrawCar(cmd, plShadow_, cm, customCar, fit, car, rs, rs.paintIdx, matCar, true);
        if (rs.player && rs.player->active && !rs.player->firstPerson) {
            recordDrawDriver(cmd, plShadow_, dsUboMain_[vk.frameIdx], cm, *rs.player, rs, true, false);
        }
        if (rs.jet && rs.jet->spawned && std::hypot(rs.jet->x - car.x, rs.jet->z - car.z) < 95.0f) {
            recordDrawJet(cmd, plShadow_, jm, *rs.jet, true);
        }
        if (remotePeers) {
            FitOptions noFit{};
            for (const auto& rp : *remotePeers) {
                if (!rp.active) continue;
                CarState rc{}; rc.x = rp.rx; rc.y = rp.ry; rc.z = rp.rz;
                rc.yaw = rp.ryaw; rc.pitch = rp.rpitch; rc.roll = rp.rroll;
                Mat4 mPeer = Mat4::fromPosYawPitchRoll(rc.x, rc.y, rc.z, rc.yaw, -rc.pitch, rc.roll);
                recordDrawCar(cmd, plShadow_, cm, nullptr, noFit, rc, rs, rp.paintIdx, mPeer, true);
            }
        }
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeShadowInst_);
        recordDrawForestCulled(cmd, forest, cullFrustum, (rs.player && rs.player->active) ? Vec3{rs.player->x, rs.player->y, rs.player->z} : Vec3{car.x, car.y, car.z}, true, false, false, pipeShadowInst_, VK_NULL_HANDLE, plShadow_, false, rs.drawDistScale, 0.0f);
    }
    vkCmdEndRenderPass(cmd);
        shadowCleared_ = !runShadow;
    }

    tsMark(2);
    // ---- PASS 2b: 3D VOXEL RADIANCE CLIPMAP (VXGI 32x16x32 Inject + 3D Diffusion!) ----
    if (rs.vxgiOn && vxgiReady_ && !rs.potatoMode && ((frameCount_ & 3u) == 1u || cubeDirty_)) {
        vk.transitionImage(cmd, voxelA_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeVxInject_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plVxInject_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plVxInject_, 1, 1, &dsVxInject_, 0, nullptr);
        vkCmdDispatch(cmd, kVxX / 8u, kVxY / 4u, kVxZ / 8u);
        vk.transitionImage(cmd, voxelA_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

        vk.transitionImage(cmd, voxelB_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeVxDiff_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plVxDiff_, 0, 1, &dsVxDiff_, 0, nullptr);
        vkCmdDispatch(cmd, kVxX / 8u, kVxY / 4u, kVxZ / 8u);
        vk.transitionImage(cmd, voxelB_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }

    tsMark(3);
    // ---- PASS 3: G-BUFFER (full reflectivity masks + depth for SSAO, RT, Motion Blur, VolFog!) ----
    beginRp(rpGbuf_, fbGbuf_, W_, H_, {0.5f,0.5f,1.0f,0.0f}, true, true);
    const bool needGbuf = !rs.potatoMode && (rs.aoOn || activeRtMode > 0 || rs.ssrOn || rs.volFogOn || (useUp || useFg) || (rs.motionBlur > 0.02f));
    if (needGbuf) {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeGbuf_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plGbuf_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
    shPc.uEmissiveCC.w = 0.0f;
    vkCmdPushConstants(cmd, plGbuf_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &shPc);
    for (int c = 0; c < 16; ++c) {
        const auto& tc = world.terrainChunks[c];
        if (!cullFrustum.intersectsAABB(tc.aabbMin, tc.aabbMax, 28.0f)) continue;
        if (!occ_.isAABBVisible(tc.aabbMin, tc.aabbMax, rs.camPos, 28.0f)) continue;
        bindAndDrawMesh(cmd, tc.mesh);
    }
    shPc.uEmissiveCC.w = (wth.roadWetness > 0.1f) ? 0.78f : 0.10f;
    vkCmdPushConstants(cmd, plGbuf_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &shPc);
    bindAndDrawMesh(cmd, world.roadMesh);
    if (world.subRoadsMesh.indexCount > 0) bindAndDrawMesh(cmd, world.subRoadsMesh);
    bindAndDrawMesh(cmd, world.airportRunwayMesh);
    shPc.uEmissiveCC.w = (wth.roadWetness > 0.1f) ? 0.35f : 0.0f;
    vkCmdPushConstants(cmd, plGbuf_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &shPc);
    bindAndDrawMesh(cmd, world.jungleRoadMesh);
    if (world.subDirtMesh.indexCount > 0) bindAndDrawMesh(cmd, world.subDirtMesh);
    shPc.uEmissiveCC.w = 0.0f;
    vkCmdPushConstants(cmd, plGbuf_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &shPc);
    bindAndDrawMesh(cmd, world.concMesh);
    bindAndDrawMesh(cmd, world.cityPlazaMesh);
    bindAndDrawMesh(cmd, world.airportApronMesh);
    shPc.uEmissiveCC.w = 0.86f;
    vkCmdPushConstants(cmd, plGbuf_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &shPc);
    bindAndDrawMesh(cmd, world.cityFacadeMesh);
    shPc.uEmissiveCC.w = 0.72f;
    vkCmdPushConstants(cmd, plGbuf_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &shPc);
    drawActiveRail(cmd, world);
    shPc.uEmissiveCC.w = 0.64f;
    vkCmdPushConstants(cmd, plGbuf_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &shPc);
    bindAndDrawMesh(cmd, world.lampPostMesh);
    if (world.propsMesh.indexCount > 0) { shPc.uEmissiveCC.w = 0.08f; vkCmdPushConstants(cmd, plGbuf_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &shPc); bindAndDrawMesh(cmd, world.propsMesh); }
    shPc.uEmissiveCC.w = 0.99f;
    vkCmdPushConstants(cmd, plGbuf_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &shPc);
    bindAndDrawMesh(cmd, world.showcaseChromeMesh);
    shPc.uEmissiveCC.w = 0.98f;
    vkCmdPushConstants(cmd, plGbuf_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &shPc);
    bindAndDrawMesh(cmd, world.showcaseGlassMesh);
    recordDrawCar(cmd, plGbuf_, cm, customCar, fit, car, rs, rs.paintIdx, matCar, true);
    if (rs.player && rs.player->active && !rs.player->firstPerson) {
        recordDrawDriver(cmd, plGbuf_, dsUboMain_[vk.frameIdx], cm, *rs.player, rs, true, false);
    }
    if (rs.jet && rs.jet->spawned && std::hypot(rs.jet->x - rs.camPos.x, rs.jet->z - rs.camPos.z) < 360.0f) {
        recordDrawJet(cmd, plGbuf_, jm, *rs.jet, true);
    }
    for (const auto& tc : traffic) {
        if (std::hypot(tc.pos.x - car.x, tc.pos.z - car.z) > 320.0f * clampf(rs.drawDistScale, 0.35f, 1.4f)) continue;
        Mat4 mt = Mat4::fromPosYawPitchRoll(tc.pos.x, tc.pos.y, tc.pos.z, tc.yaw, -tc.pitch, 0, 0.95f, 0.98f, 0.95f);
        DrawPush tPc{mt, {1,1,1,0}, {0,0,0,1}, {0,0,0,0.84f}, {0,0,0,0}};
        vkCmdPushConstants(cmd, plGbuf_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &tPc);
        bindAndDrawMesh(cmd, cm.trafficVariantCount > 0 ? cm.trafficVariants[0] : cm.tfBody);
        tPc.uEmissiveCC.w = 0.95f;
        vkCmdPushConstants(cmd, plGbuf_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &tPc);
        bindAndDrawMesh(cmd, cm.tfGlass);
    }
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeGbufInst_);
    shPc.uEmissiveCC.w = 0.0f;
    vkCmdPushConstants(cmd, plGbuf_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &shPc);
    // Skip high-count forest trees in G-Buffer (huge Mali tiler win!)
    }
    vkCmdEndRenderPass(cmd);
    gbufDepth_.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;

    if (rs.aoOn && !rs.potatoMode) {
        beginRp(rpPost_, fbSsao_, aoW_, aoH_, {1,1,1,1}, true, false);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeSsao_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost3_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost3_, 1, 1, &dsSsao_, 0, nullptr);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRenderPass(cmd);

        Vec4 bDirH{1.0f / aoW_, 0.0f, 0.0f, 0.0f};
        beginRp(rpPost_, fbBlurH_, aoW_, aoH_, {1,1,1,1}, true, false);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeBlur_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost3_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost3_, 1, 1, &dsBlurH_, 0, nullptr);
        vkCmdPushConstants(cmd, plPost3_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, 16, &bDirH);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRenderPass(cmd);

        Vec4 bDirV{0.0f, 1.0f / aoH_, 0.0f, 0.0f};
        beginRp(rpPost_, fbBlurV_, aoW_, aoH_, {1,1,1,1}, true, false);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeBlur_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost3_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost3_, 1, 1, &dsBlurV_, 0, nullptr);
        vkCmdPushConstants(cmd, plPost3_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, 16, &bDirV);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRenderPass(cmd);
    }

    tsMark(4);
    // ---- PASS 3b: HALF-RES PLANAR WATER REFLECTION (always sync-safe for Mali AFBC!) ----
    if (needPlanar) {
        beginRp(rpRefl_, fbRefl_, reflW_, reflH_, {tod.fogColor, 1.0f}, true, true);
        recordDrawWorld(cmd, dsUboRefl_[vk.frameIdx], vk.frameIdx, world, forest, cm, jm, customCar, fit, car, rs, traffic, matCar, reflFrustum, false, true, false, remotePeers);
        vkCmdEndRenderPass(cmd);
    }

    // ---- PASS 3c: HALF-RES TRUE WORLD-SPACE RT REFLECTIONS OR 2-BOUNCE TEMPORAL HYBRID PATH TRACING ----
    if (computeReady_ && activeRtMode > 0) {
        uint32_t gx = (reflW_ + 7u) / 8u, gy = (reflH_ + 7u) / 8u;
        if (activeRtMode == 3 && pipePtTraceHw_) {
            int curr = 1 - ptPing_;
            vk.transitionImage(cmd, ptSpecHist_[curr].image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
            vk.transitionImage(cmd, ptGiHist_[curr].image,   VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipePtTraceHw_);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plPtTrace_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plPtTrace_, 1, 1, &dsPtTrace_[curr], 0, nullptr);
            VkDescriptorSet rtDs = rt_.descriptorSet(vk.frameIdx);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plPtTrace_, 2, 1, &rtDs, 0, nullptr);
            vkCmdDispatch(cmd, gx, gy, 1);

            vk.transitionImage(cmd, ptSpecHist_[curr].image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            vk.transitionImage(cmd, ptGiHist_[curr].image,   VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            vk.transitionImage(cmd, rtReflCol_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
            vk.transitionImage(cmd, ptGiCol_.image,   VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeRtDenoise_);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plDenoise_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
            // Denoise specular PT (stride=1.0, mode=0.0)
            float dSpec[4] = {1.0f, 0.0f, 0.0f, 0.0f};
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plDenoise_, 1, 1, &dsPtDenoiseS_[curr], 0, nullptr);
            vkCmdPushConstants(cmd, plDenoise_, VK_SHADER_STAGE_COMPUTE_BIT, 0, 16, dSpec);
            vkCmdDispatch(cmd, gx, gy, 1);
            // Denoise indirect diffuse GI (stride=2.0 a-trous, mode=1.0)
            float dGi[4] = {2.0f, 1.0f, 0.0f, 0.0f};
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plDenoise_, 1, 1, &dsPtDenoiseG_[curr], 0, nullptr);
            vkCmdPushConstants(cmd, plDenoise_, VK_SHADER_STAGE_COMPUTE_BIT, 0, 16, dGi);
            vkCmdDispatch(cmd, gx, gy, 1);
            vk.transitionImage(cmd, rtReflCol_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            vk.transitionImage(cmd, ptGiCol_.image,   VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            ptPing_ = curr;
        } else {
            vk.transitionImage(cmd, rtReflRaw_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
            if (activeRtMode == 1 && pipeRtReflHw_) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeRtReflHw_);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plRtCompHw_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plRtCompHw_, 1, 1, &dsRtComp_, 0, nullptr);
                VkDescriptorSet rtDs = rt_.descriptorSet(vk.frameIdx);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plRtCompHw_, 2, 1, &rtDs, 0, nullptr);
            } else {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeRtReflCs_);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plRtComp_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plRtComp_, 1, 1, &dsRtComp_, 0, nullptr);
            }
            vkCmdDispatch(cmd, gx, gy, 1);

            vk.transitionImage(cmd, rtReflRaw_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            vk.transitionImage(cmd, rtReflCol_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
            float dSpec[4] = {1.0f, 0.0f, 0.0f, 0.0f};
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeRtDenoise_);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plDenoise_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plDenoise_, 1, 1, &dsDenoise_, 0, nullptr);
            vkCmdPushConstants(cmd, plDenoise_, VK_SHADER_STAGE_COMPUTE_BIT, 0, 16, dSpec);
            vkCmdDispatch(cmd, gx, gy, 1);
            vk.transitionImage(cmd, rtReflCol_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }
    }

    tsMark(5);
    // ---- PASS 4: MAIN FORWARD HDR OPAQUE SCENE ----
    beginRp(rpHdrClear_, fbHdr_, W_, H_, {tod.fogColor, 1.0f}, true, true);
    recordDrawWorld(cmd, dsUboMain_[vk.frameIdx], vk.frameIdx, world, forest, cm, jm, customCar, fit, car, rs, traffic, matCar, cullFrustum, false, false, rtHwActive, remotePeers);
    vkCmdEndRenderPass(cmd);
    hdrCol_.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    if (activeRtMode == 0 && rs.ssrOn && !rs.potatoMode) {
        beginRp(rpPost_, fbSsr_, reflW_, reflH_, {0,0,0,0}, true, false);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeSsr_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost3_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost3_, 1, 1, &dsSsr_, 0, nullptr);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRenderPass(cmd);
    }

    if (rs.cloudsOn && !rs.potatoMode) {
        beginRp(rpPost_, fbCloud_, cloudW_, cloudH_, {0,0,0,0}, true, false);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeCloud_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost2_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost2_, 1, 1, &dsCloud_, 0, nullptr);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRenderPass(cmd);
    }

    if (rs.volFogOn && !rs.potatoMode) {
        beginRp(rpHdrPost_, fbVol_, cloudW_, cloudH_, {0,0,0,0}, true, false);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeVolFog_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost3_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost3_, 1, 1, &dsVol_, 0, nullptr);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRenderPass(cmd);
    }

    tsMark(6);
    // ---- PASS 5: COMPOSITE CLOUDS + VOLFOG + WATER + FX + WEATHER (RAIN/SNOW) ----
    beginRp(rpHdrLoad_, fbHdr_, W_, H_, {0,0,0,0}, false, false);
    if (rs.cloudsOn && !rs.potatoMode) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeCloudComp_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 1, 1, &dsCloudComp_, 0, nullptr);
        vkCmdDraw(cmd, 3, 1, 0, 0);
    }
    if (rs.volFogOn && !rs.potatoMode) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeVolComp_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 1, 1, &dsVolComp_, 0, nullptr);
        vkCmdDraw(cmd, 3, 1, 0, 0);
    }

    if (activeRtMode == 0 && rs.ssrOn && !rs.potatoMode) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeSsrComp_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 1, 1, &dsSsrComp_, 0, nullptr);
        vkCmdDraw(cmd, 3, 1, 0, 0);
    }

    {
        bool waterRt = rtHwActive && pipeWaterMainRt_;
        VkPipelineLayout wPl = waterRt ? plPbrRt_ : plPbr_;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, waterRt ? pipeWaterMainRt_ : pipeWaterMain_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, wPl, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, wPl, 1, 1, &dsPbrRoad_, 0, nullptr);
        if (waterRt) {
            VkDescriptorSet rtDs = rt_.descriptorSet(vk.frameIdx);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, wPl, 2, 1, &rtDs, 0, nullptr);
        }
        DrawPush wPc{Mat4::identity(), {1,1,1,0}, {0,0,0,0.08f}, {0,0,0,0}, {4,0,0,0}};
        vkCmdPushConstants(cmd, wPl, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &wPc);
        bindAndDrawMesh(cmd, world.lakeMesh);
        bindAndDrawMesh(cmd, world.riverMesh);

    }

    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plFx_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
    // Persistent rubber drift skid marks on road surface (single draw call)
    if (skidCount_ > 0 && skidVb_.buffer && skidIb_.buffer) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeFxAlpha_);
        DrawPush skPc{Mat4::identity(), {0.035f, 0.035f, 0.042f, 0.82f}, {0,0,0,0}, {0,0,0,0}, {0,0,9,0}};
        vkCmdPushConstants(cmd, plFx_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &skPc);
        VkDeviceSize off0 = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &skidVb_.buffer, &off0);
        vkCmdBindIndexBuffer(cmd, skidIb_.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cmd, skidCount_ * 6u, 1, 0, 0, 0);
    }
    float firePow = std::max(car.boosting ? 1.0f : 0.0f, car.backfire);
    if (firePow > 0.02f) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeFxAdd_);
        float ls = (car.boosting ? 1.15f : 0.55f) * (0.65f + 0.35f * firePow);
        for (int ei = 0; ei < 4; ++ei) {
            Vec3 ep = customCar ? customCar->exhaustLocal[ei] : Vec3{cm.exhaustXs[ei], 0.25f, -2.30f};
            float jit = 0.88f + 0.24f * std::sin(rs.timeSec * 73.0f + ep.x * 31.0f);
            DrawPush pc{Mat4::mul(matCar, Mat4::fromPosYawPitchRoll(ep.x, ep.y, ep.z, 0, 0, 0, 1, 1, ls*jit)),
                        {1.0f,0.62f,0.95f,firePow*0.82f}, {0,0,0,0}, {0,0,0,0}, {0,0,4,0}};
            vkCmdPushConstants(cmd, plFx_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
            bindAndDrawMesh(cmd, cm.flameOuter);
            pc.uModel = Mat4::mul(matCar, Mat4::fromPosYawPitchRoll(ep.x, ep.y, ep.z, 0, 0, 0, 0.92f, 0.92f, ls*0.86f*jit));
            pc.uBaseMetal = {0.55f,0.92f,1.25f,firePow};
            vkCmdPushConstants(cmd, plFx_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
            bindAndDrawMesh(cmd, cm.flameInner);
        }
    }
    if (tod.lampPower > 0.4f || wth.rainMode > 0) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeFxAdd_);
        float coneA = std::min(0.26f, std::max(tod.lampPower, wth.rainMode > 0 ? 1.2f : 0.0f) * 0.10f);
        for (int hi = 0; hi < 2; ++hi) {
            Vec3 hp = customCar ? customCar->headlightLocal[hi] : Vec3{hi == 0 ? -0.64f : 0.64f, 0.60f, 2.08f};
            DrawPush pc{Mat4::mul(matCar, Mat4::fromPosYawPitchRoll(hp.x, hp.y, hp.z + 0.06f, 0, 0.04f, 0)),
                        {1.0f,0.95f,0.82f,coneA}, {0,0,0,0}, {0,0,0,0}, {0,0,3,0}};
            vkCmdPushConstants(cmd, plFx_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
            bindAndDrawMesh(cmd, cm.cone);
        }
    }
    if (rs.corrMode) {
        Mat4 arrowM = Mat4::fromPosYawPitchRoll(car.x, car.y, car.z, car.yaw, -car.pitch, car.roll);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeFxAlpha_);
        DrawPush pc{arrowM, {0.04f,0.86f,0.68f,0.60f}, {0,0,0,0}, {0,0,0,0}, {0,0,0,0}};
        vkCmdPushConstants(cmd, plFx_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
        bindAndDrawMesh(cmd, cm.fwdArrow);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeFxAdd_);
        pc.uBaseMetal = {0.25f,1.0f,0.88f,0.95f}; pc.uFlags[2] = 2;
        vkCmdPushConstants(cmd, plFx_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
        bindAndDrawMesh(cmd, cm.fwdArrow);
    }
    if (rs.timeTrial && rs.racing && !world.checkpoints.empty()) {
        const auto& cp = world.checkpoints[car.nextCp];
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeFxAlpha_);
        DrawPush pc{Mat4::fromPosYawPitchRoll(cp.pos.x, cp.pos.y, cp.pos.z, cp.yaw, 0, 0),
                    {0.98f,0.75f,0.14f,0.42f}, {0,0,0,0}, {0,0,0,0}, {0,0,2,0}};
        vkCmdPushConstants(cmd, plFx_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
        bindAndDrawMesh(cmd, world.gateMesh);
    }
    // Fighter Jet twin HDR afterburner plasma cones & transonic Mach vapor cone!
    if (rs.jet && rs.jet->spawned) {
        Mat4 mJet = Mat4::fromPosYawPitchRoll(rs.jet->x, rs.jet->y, rs.jet->z, rs.jet->yaw, -rs.jet->pitch, -rs.jet->roll);
        if (rs.jet->flamePulse > 0.08f) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeFxAdd_);
            float jit = 0.88f + 0.24f * std::sin(rs.timeSec * 79.0f);
            float fz = (rs.jet->afterburner ? 1.55f : 0.72f) * jit;
            DrawPush jpc{Mat4::mul(mJet, Mat4::fromPosYawPitchRoll(0, 0, 0, 0, 0, 0, 1.0f, 1.0f, fz)),
                         {1.0f, 0.54f, 0.22f, rs.jet->flamePulse * 0.92f}, {0,0,0,0}, {0,0,0,0}, {0,0,4,0}};
            vkCmdPushConstants(cmd, plFx_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &jpc);
            bindAndDrawMesh(cmd, jm.flameOuter);
            jpc.uBaseMetal = {0.65f, 0.94f, 1.35f, rs.jet->flamePulse};
            vkCmdPushConstants(cmd, plFx_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &jpc);
            bindAndDrawMesh(cmd, jm.flameInner);
        }
        if (rs.jet->mach > 0.88f) {
            float va = clampf((rs.jet->mach - 0.88f) * 3.8f, 0.0f, 0.42f);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeFxAlpha_);
            DrawPush vpc{mJet, {0.95f, 0.98f, 1.0f, va}, {0,0,0,0}, {0,0,0,0}, {0,0,1,0}};
            vkCmdPushConstants(cmd, plFx_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &vpc);
            bindAndDrawMesh(cmd, jm.vaporCone);
        }
    }
    if (gpuPartsReady_) {
        // ZERO-CPU GPU-DRIVEN PARTICLE DRAW: single vkCmdDrawIndirect renders ALL smoke, spray, sparks, afterburner trails, contrails & fireflies!
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipePartDraw_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPartDraw_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPartDraw_, 1, 1, &dsPartDraw_, 0, nullptr);
        vkCmdDrawIndirect(cmd, indirectCmdBuf_.buffer, 0, 1, 16);
    } else if (!smoke.empty() && rs.smokeDensity > 0.02f) {
        // Legacy fallback when compute shaders are unavailable
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeFxAlpha_);
        float bYaw = std::atan2(rs.camPos.x - car.x, rs.camPos.z - car.z);
        bool anySparks = false;
        for (const auto& sp : smoke) {
            if (sp.kind == 5) { anySparks = true; continue; }
            float lifeT = clampf(1.0f - sp.age / std::max(sp.life, 0.1f), 0.0f, 1.0f);
            float alpha = (sp.kind == 1) ? (lifeT * 0.44f)
                        : (sp.kind == 2) ? (lifeT * 0.22f)
                        : (sp.kind == 3) ? (lifeT * 0.56f)
                        : (sp.kind == 4) ? (lifeT * 0.44f)
                                         : (lifeT * 0.50f);
            int fMode = (sp.kind == 1) ? 5 : 1;
            DrawPush pc{Mat4::fromPosYawPitchRoll(sp.x, sp.y, sp.z, bYaw, 0, 0, sp.size, sp.size, sp.size),
                        {sp.r, sp.g, sp.b, alpha}, {0,0,0,0}, {0,0,0,0}, {0,0,fMode,0}};
            vkCmdPushConstants(cmd, plFx_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
            bindAndDrawMesh(cmd, cm.smokeQuad);
        }
        if (anySparks) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeFxAdd_);
            for (const auto& sp : smoke) {
                if (sp.kind != 5) continue;
                float lifeT = clampf(1.0f - sp.age / std::max(sp.life, 0.1f), 0.0f, 1.0f);
                DrawPush pc{Mat4::fromPosYawPitchRoll(sp.x, sp.y, sp.z, bYaw, 0, 0, sp.size * 1.4f, sp.size * 0.55f, sp.size),
                            {sp.r, sp.g, sp.b, lifeT}, {0,0,0,0}, {0,0,0,0}, {0,0,8,0}};
                vkCmdPushConstants(cmd, plFx_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
                bindAndDrawMesh(cmd, cm.smokeQuad);
            }
        }
    }
    // Falling Rain Streaks (fxMode 6) & Winter Snowfall (fxMode 7) parallax sheets!
    if ((wth.rainMode > 0 || wth.snowFx) && !rs.potatoMode) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeFxAlpha_);
        float fYaw = std::atan2(-camFwd.x, -camFwd.z);
        int fxM = wth.snowFx ? 7 : 6;
        Vec4 wCol = wth.snowFx ? Vec4{0.96f, 0.98f, 1.0f, 0.62f}
                               : Vec4{0.82f, 0.90f, 1.0f, wth.rainMode == 2 ? 0.56f : 0.40f};
        for (int s = 0; s < 2; ++s) {
            float d = (s == 0) ? 7.5f : 16.5f;
            float sc = (s == 0) ? 14.0f : 28.0f;
            Vec3 wp = rs.camPos + camFwd * d;
            DrawPush pc{Mat4::fromPosYawPitchRoll(wp.x, wp.y, wp.z, fYaw, 0, 0, sc, sc * 0.62f, 1.0f),
                        wCol, {0,0,0,0}, {0,0,0,0}, {0,0,fxM,0}};
            vkCmdPushConstants(cmd, plFx_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
            bindAndDrawMesh(cmd, cm.smokeQuad);
        }
    }
    // Remote Peer HDR Nitro Flames
    if (remotePeers) {
        for (const auto& rp : *remotePeers) {
            if (!rp.active || !rp.boosting) continue;
            Mat4 mPeer = Mat4::fromPosYawPitchRoll(rp.rx, rp.ry, rp.rz, rp.ryaw, -rp.rpitch, rp.rroll);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeFxAdd_);
            for (int ei = 0; ei < 4; ++ei) {
                Vec3 ep{cm.exhaustXs[ei], 0.25f, -2.30f};
                float jit = 0.88f + 0.22f * std::sin(rs.timeSec * 69.0f + ep.x * 29.0f + (float)rp.peerId);
                DrawPush pc{Mat4::mul(mPeer, Mat4::fromPosYawPitchRoll(ep.x, ep.y, ep.z, 0, 0, 0, 1, 1, 1.1f * jit)),
                            {0.85f,0.68f,1.25f,0.85f}, {0,0,0,0}, {0,0,0,0}, {0,0,4,0}};
                vkCmdPushConstants(cmd, plFx_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
                bindAndDrawMesh(cmd, cm.flameOuter);
            }
        }
    }
    // Ambient Pollen / Fireflies run purely on GPU when gpuPartsReady_ is true!
    if (!gpuPartsReady_ && wth.rainMode == 0 && !wth.snowFx && !rs.potatoMode) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeFxAdd_);
        float fYaw = std::atan2(rs.camPos.x - car.x, rs.camPos.z - car.z);
        bool nightMotes = (rs.todIdx >= 2);
        int moteCount = (rs.quality == 0) ? 18 : 34;
        for (int mi = 0; mi < moteCount; ++mi) {
            float seed = (float)mi * 17.31f;
            float ox = std::sin(seed * 1.17f + rs.timeSec * (0.28f + (mi % 5) * 0.05f)) * 22.0f;
            float oz = std::cos(seed * 0.83f + rs.timeSec * (0.22f + (mi % 4) * 0.06f)) * 22.0f;
            float oy = 1.2f + std::fmod(seed * 0.7f + rs.timeSec * 0.35f, 6.2f) + std::sin(rs.timeSec * 1.8f + seed) * 0.45f;
            float pulse = nightMotes ? std::max(0.0f, std::sin(rs.timeSec * 2.4f + seed * 3.1f)) : (0.45f + 0.45f * std::sin(rs.timeSec * 1.2f + seed));
            if (pulse < 0.12f) continue;
            float sz = nightMotes ? 0.16f : 0.11f;
            Vec4 col = nightMotes ? Vec4{0.68f, 1.0f, 0.38f, pulse * 0.65f} : Vec4{1.0f, 0.90f, 0.56f, pulse * 0.36f};
            DrawPush pc{Mat4::fromPosYawPitchRoll(car.x + ox, car.y + oy, car.z + oz, fYaw, 0, 0, sz, sz, sz),
                        col, {0,0,0,0}, {0,0,0,0}, {0,0,5,0}};
            vkCmdPushConstants(cmd, plFx_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
            bindAndDrawMesh(cmd, cm.smokeQuad);
        }
    }
    vkCmdEndRenderPass(cmd);

    tsMark(7);
    // ---- PASS 6a: MOTION VECTORS + OFFICIAL QUALCOMM SGSR2 OR OFFICIAL AMD FIDELITYFX FSR 3.1.4 ----
    if (useUp || useFg) {
        ffx_.recordMotionVectors(cmd, vk, dsUboMain_[vk.frameIdx], gbufDepth_);
    }
    if (useFsr3) {
        ffx_.recordFsr3Upscale(cmd, vk, hdrCol_, gbufDepth_, W_, H_, outW_, outH_,
                               jitPx, rs.camFov, 0.25f, 1600.0f, rs.frameDtSec, 0.80f, !prevValid_);
    } else if (useSgsr2) {
        Mat4 invCurrUnjit;
        Mat4::invert(vpUnjit, invCurrUnjit);
        Mat4 clipToPrevClip = Mat4::mul(prevUnjitVP_, invCurrUnjit);
        float camFovH = 2.0f * std::atan(std::tan(rs.camFov * 0.5f) * aspect);
        ffx_.recordSgsr2Upscale(cmd, vk, hdrCol_, gbufDepth_, W_, H_, outW_, outH_,
                                  clipToPrevClip, jitPx, camFovH, 0.25f, !prevValid_);
    }

    // ---- PASS 6b: DUAL-TIER HDR EMISSIVE BLOOM (Tight Core + Wide Halo) ----
    if (rs.bloomOn && !rs.potatoMode) {
        VkDescriptorSet brightDs = useFsr3 ? dsBrightFsr_ : (useSgsr2 ? dsBrightSgsr_ : dsBright_);
        beginRp(rpHdrPost_, fbBright_, bW_, bH_, {0,0,0,1}, true, false);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeBright_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 1, 1, &brightDs, 0, nullptr);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRenderPass(cmd);

        Vec4 gDirH{1.5f / bW_, 0.0f, 0.0f, 0.0f};
        beginRp(rpHdrPost_, fbBloomH_, bW_, bH_, {0,0,0,1}, true, false);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeGauss_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 1, 1, &dsBloomH_, 0, nullptr);
        vkCmdPushConstants(cmd, plPost1_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, 16, &gDirH);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRenderPass(cmd);

        Vec4 gDirV{0.0f, 1.5f / bH_, 0.0f, 0.0f};
        beginRp(rpHdrPost_, fbBloomV_, bW_, bH_, {0,0,0,1}, true, false);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeGauss_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 1, 1, &dsBloomV_, 0, nullptr);
        vkCmdPushConstants(cmd, plPost1_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, 16, &gDirV);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRenderPass(cmd);

        Vec4 g2DirH{2.1f / b2W_, 0.0f, 0.0f, 0.0f};
        beginRp(rpHdrPost_, fbBloom2H_, b2W_, b2H_, {0,0,0,1}, true, false);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeGauss_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 1, 1, &dsBloom2H_, 0, nullptr);
        vkCmdPushConstants(cmd, plPost1_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, 16, &g2DirH);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRenderPass(cmd);

        Vec4 g2DirV{0.0f, 2.1f / b2H_, 0.0f, 0.0f};
        beginRp(rpHdrPost_, fbBloom2V_, b2W_, b2H_, {0,0,0,1}, true, false);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeGauss_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 1, 1, &dsBloom2V_, 0, nullptr);
        vkCmdPushConstants(cmd, plPost1_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, 16, &g2DirV);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRenderPass(cmd);
    }

    // ---- PASS 7: MOTION BLUR + ACES + COLOR GRADING -> (optional) Photo Readback / FG -> UI ----
    VkDescriptorSet compDs = useFsr3 ? dsCompFsr_ : (useSgsr2 ? dsCompSgsr_ : dsComp_);
    if (rs.captureToPhoto) {
        fgFrames_ = 0; fgValid_ = false; lastFgCount_ = 1;
        beginRp(rpSceneOut_, fbFg_[0], outW_, outH_, {0,0,0,1}, true, false);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeCompFg_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost4_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost4_, 1, 1, &compDs, 0, nullptr);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRenderPass(cmd);
        if (photoReadbackBuf_.buffer && photoRbW_ == outW_ && photoRbH_ == outH_) {
            vk.transitionImage(cmd, fgImg_[0].image, VK_IMAGE_ASPECT_COLOR_BIT,
                               VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            VkBufferImageCopy reg{};
            reg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            reg.imageExtent = {outW_, outH_, 1};
            vkCmdCopyImageToBuffer(cmd, fgImg_[0].image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, photoReadbackBuf_.buffer, 1, &reg);
            vk.transitionImage(cmd, fgImg_[0].image, VK_IMAGE_ASPECT_COLOR_BIT,
                               VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            VkBufferMemoryBarrier bb{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
            bb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            bb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
            bb.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            bb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            bb.buffer = photoReadbackBuf_.buffer;
            bb.offset = 0;
            bb.size = VK_WHOLE_SIZE;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                                 0, 0, nullptr, 1, &bb, 0, nullptr);
        }
        fgImg_[0].layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        presentImageWithUI(cmd, vk, swapImgIdx, dsBlitFg_[0], hud);
    } else if (useFg) {
        int prevFg = fgCur_;
        fgCur_ = 1 - fgCur_;
        beginRp(rpSceneOut_, fbFg_[fgCur_], outW_, outH_, {0,0,0,1}, true, false);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeCompFg_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost4_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost4_, 1, 1, &compDs, 0, nullptr);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRenderPass(cmd);
        fgImg_[fgCur_].layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        int wantMult = (rs.fgMult >= 2) ? rs.fgMult : 2;
        int numInterps = (wantMult >= 3 && ffx_.mfgReady()) ? std::clamp(wantMult - 1, 1, 3) : 1;
        lastFgCount_ = numInterps;
        fgFrames_++;
        fgValid_ = (fgFrames_ >= 3);
        if (fgFrames_ >= 2) {
            ffx_.recordFsr3FrameGenMulti(cmd, vk, fgImg_[prevFg], fgImg_[fgCur_], gbufDepth_, fgMid_, numInterps,
                                          W_, H_, outW_, outH_, jitPx, rs.camFov, 0.25f, 1600.0f, rs.frameDtSec, fgFrames_ == 2);
        }
        if (fgValid_) {
            presentImageWithUI(cmd, vk, swapImgIdx, dsBlitMid_[0], hud);
        } else {
            presentImageWithUI(cmd, vk, swapImgIdx, dsBlitFg_[fgCur_], hud);
        }
    } else {
        fgFrames_ = 0; fgValid_ = false; lastFgCount_ = 1;
        beginRp(vk.presentRenderPass, vk.swapFramebuffers[swapImgIdx], vk.swapExtent.width, vk.swapExtent.height, {0,0,0,1}, true, false);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeComp_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost4_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost4_, 1, 1, &compDs, 0, nullptr);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        if (hud.activeVerts > 0) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeUI_);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plUI_, 0, 1, &dsUboMain_[vk.frameIdx], 0, nullptr);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plUI_, 1, 1, &dsUI_, 0, nullptr);
            float invSc[4] = {1.0f / vk.swapExtent.width, 1.0f / vk.swapExtent.height, 0, 0};
            vkCmdPushConstants(cmd, plUI_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, 16, invSc);
            VkDeviceSize off = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &hud.vertexBuf.buffer, &off);
            vkCmdDraw(cmd, hud.activeVerts, 1, 0, 0);
        }
        vkCmdEndRenderPass(cmd);
    }

    tsMark(8);
    prevUnjitVP_ = vpUnjit;
    Mat4::invert(vpUnjit, prevInvUnjitVP_);
    prevJitNdc_ = jitNdc;
    prevCarPos_ = {car.x + cy*offX + sy*offZ, car.y, car.z - sy*offX + cy*offZ};
    prevValid_ = true;
    tsMark(9);
    if (tsQueryPool_) tsHasData_[vk.frameIdx] = true;
}

void ApexRenderer::destroy(VkContext& vk) {
    vkDeviceWaitIdle(vk.device);
    if (tsQueryPool_) { vkDestroyQueryPool(vk.device, tsQueryPool_, nullptr); tsQueryPool_ = VK_NULL_HANDLE; }
    ffx_.destroy(vk);
    destroyTargets(vk);
    rt_.destroy(vk);
    for (int f = 0; f < 6; ++f) {
        if (cubeFbs_[f]) vkDestroyFramebuffer(vk.device, cubeFbs_[f], nullptr);
        if (cubeFaceViews_[f]) vkDestroyImageView(vk.device, cubeFaceViews_[f], nullptr);
        vk.destroyBuffer(uboCubeBuf_[f]);
    }
    vk.destroyImage(cubeDepth_); vk.destroyImage(envCube_);
    vk.destroyImage(dummyCube_); vk.destroyImage(dummyRefl_);
    vk.destroyImage(voxelA_); vk.destroyImage(voxelB_); vk.destroyImage(dummyVoxel3D_);
    for (int i = 0; i < VkContext::kMaxFramesInFlight; ++i) {
        vk.destroyBuffer(uboMainBuf_[i]);
        vk.destroyBuffer(uboReflBuf_[i]);
    }
    vk.destroyBuffer(partBuf_); vk.destroyBuffer(aliveIdxBuf_); vk.destroyBuffer(indirectCmdBuf_); vk.destroyBuffer(spawnBuf_);
    vk.destroyBuffer(railDynIb_);
    vk.destroyBuffer(skidVb_);
    vk.destroyBuffer(skidIb_);

    auto dp = [&](VkPipeline& p) { if (p) { vkDestroyPipeline(vk.device, p, nullptr); p = VK_NULL_HANDLE; } };
    dp(pipeShadow_); dp(pipeShadowInst_); dp(pipeGbuf_); dp(pipeGbufInst_);
    dp(pipeSsao_); dp(pipeBlur_); dp(pipeSsr_); dp(pipeSsrComp_);
    dp(pipePbrTerrain_); dp(pipePbrMain_); dp(pipePbrRefl_); dp(pipePbrCube_); dp(pipeCarGlass_); dp(pipeWaterMain_);
    dp(pipePbrMainRt_); dp(pipeWaterMainRt_);
    dp(pipeInstMain_); dp(pipeInstGrass_); dp(pipeInstRefl_); dp(pipeInstCube_);
    dp(pipeInstMainRt_); dp(pipeInstGrassRt_);
    dp(pipeSkyMain_); dp(pipeSkyRefl_); dp(pipeSkyCube_);
    dp(pipeCloud_); dp(pipeCloudComp_); dp(pipeVolFog_); dp(pipeVolComp_);
    dp(pipeFxAlpha_); dp(pipeFxAdd_);
    dp(pipeBright_); dp(pipeGauss_); dp(pipeComp_); dp(pipeCompFg_); dp(pipeBlitSwap_); dp(pipeUI_); dp(pipeToon_); dp(pipeToonOutline_);
    dp(pipeRtReflHw_); dp(pipeRtReflCs_); dp(pipePtTraceHw_); dp(pipeRtDenoise_);
    dp(pipeVxInject_); dp(pipeVxDiff_);
    dp(pipePartSim_); dp(pipePartDraw_);

    auto dpl = [&](VkPipelineLayout& l) { if (l) { vkDestroyPipelineLayout(vk.device, l, nullptr); l = VK_NULL_HANDLE; } };
    dpl(plPbr_); dpl(plInst_); dpl(plPbrRt_); dpl(plInstRt_);
    dpl(plShadow_); dpl(plGbuf_); dpl(plFx_);
    dpl(plPost1_); dpl(plPost2_); dpl(plPost3_); dpl(plPost4_); dpl(plUI_); dpl(plToon_);
    dpl(plRtComp_); dpl(plRtCompHw_); dpl(plPtTrace_); dpl(plDenoise_);
    dpl(plVxInject_); dpl(plVxDiff_);
    dpl(plPartSim_); dpl(plPartDraw_);

    auto ddl = [&](VkDescriptorSetLayout& l) { if (l) { vkDestroyDescriptorSetLayout(vk.device, l, nullptr); l = VK_NULL_HANDLE; } };
    ddl(dslUbo_); ddl(dslPbrTex_); ddl(dslInstTex_); ddl(dslToon_); ddl(dslPost1_); ddl(dslPost2_); ddl(dslPost3_); ddl(dslPost4_);
    ddl(dslRtComp_); ddl(dslPtTrace_); ddl(dslDenoise_);
    ddl(dslVxInject_); ddl(dslVxDiff_);
    ddl(dslPartSim_); ddl(dslPartDraw_);

    auto drp = [&](VkRenderPass& r) { if (r) { vkDestroyRenderPass(vk.device, r, nullptr); r = VK_NULL_HANDLE; } };
    drp(rpShadow_); drp(rpGbuf_); drp(rpPost_); drp(rpHdrPost_); drp(rpHdrClear_); drp(rpHdrLoad_); drp(rpRefl_); drp(rpCube_); drp(rpSceneOut_);
}

} // namespace apex
