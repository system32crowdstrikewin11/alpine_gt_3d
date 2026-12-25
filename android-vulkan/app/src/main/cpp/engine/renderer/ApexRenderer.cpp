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
     {0.80f, 0.65f, 0.54f}, 0.00085f,
     {1.00f, 0.90f, 0.78f}, {0.34f, 0.36f, 0.52f}, 0.46f, 0.00f, 1.04f, 1.00f, 0.35f, 0.42f},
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

static float haltonSeq(uint32_t idx, uint32_t base) {
    float f = 1.0f, r = 0.0f;
    while (idx > 0) { f /= (float)base; r += f * (float)(idx % base); idx /= base; }
    return r;
}

bool ApexRenderer::init(VkContext& vk, const PlatformIO& io, const TrackData& /*track*/,
                        const WorldMeshes& world, const ForestMeshes& forest, const CarMeshes& carMeshes) {
    hdrFmt_ = vk.hdrSupported ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM;
    cubeMips_ = vk.hdrMipSupported ? 6u : 1u;
    computeReady_ = vk.hdrSupported && vk.storageHdrSupported;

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

    // Always init analytical proxy buffer for compute-RT fallback, plus HW BLAS/TLAS when supported
    rt_.initProxyBuffer(vk);
    if (vk.rtSupported) {
        rt_.init(vk, world, forest, carMeshes);
    }

    if (!createLayoutsAndDescriptors(vk)) return false;
    if (!createRenderPasses(vk)) return false;
    if (!createPipelines(vk, io)) return false;

    uint8_t skyPx[4] = {120, 150, 200, 0};
    dummyRefl_ = vk.uploadTextureRGBA8(skyPx, 1, 1, false, false);
    dummyCube_ = vk.createImage(1, 1, VK_FORMAT_R8G8B8A8_UNORM,
        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT, 1, 6, true);
    VkImageUsageFlags cubeUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (cubeMips_ > 1) cubeUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    envCube_ = vk.createImage(kCubeSz, kCubeSz, hdrFmt_, cubeUsage, VK_IMAGE_ASPECT_COLOR_BIT, cubeMips_, 6, true);
    cubeDepth_ = vk.createImage(kCubeSz, kCubeSz, vk.depthFormat,
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);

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
    vk.endOneShot(cmd);

    for (int f = 0; f < 6; ++f) {
        cubeFaceViews_[f] = vk.createImageView(envCube_.image, hdrFmt_, VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, f, 1, false);
        VkImageView atts[2] = {cubeFaceViews_[f], cubeDepth_.view};
        VkFramebufferCreateInfo fci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fci.renderPass = rpCube_; fci.attachmentCount = 2; fci.pAttachments = atts;
        fci.width = kCubeSz; fci.height = kCubeSz; fci.layers = 1;
        vkCreateFramebuffer(vk.device, &fci, nullptr, &cubeFbs_[f]);
    }

    createTargets(vk, vk.swapExtent.width, vk.swapExtent.height, 1, 0);
    APEX_LOGI("ApexRenderer ready (HDR=%d, storageHDR=%d, HW-RT=%d, CS-RT/FSR3/FG=%d)",
              vk.hdrSupported ? 1 : 0, vk.storageHdrSupported ? 1 : 0,
              rt_.ready() ? 1 : 0, computeReady_ ? 1 : 0);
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
    dslPbrTex_ = mkTexDsl(12); // bindings 0..10 + binding 11 uRtReflTex (denoised HW-RT/CS-RT/SSR)
    dslInstTex_ = mkTexDsl(6);
    dslPost1_ = mkTexDsl(1);
    dslPost2_ = mkTexDsl(2);
    dslPost3_ = mkTexDsl(3);

    const auto CS = VK_SHADER_STAGE_COMPUTE_BIT;
    dslRtComp_ = mkDsl({
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr},
        {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr},
        {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr},
        {4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, CS, nullptr},
        {5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, CS, nullptr},
    });
    dslDenoise_ = mkDsl({
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr},
        {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr},
        {3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, CS, nullptr},
    });
    dslMotion_ = mkDsl({
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, CS, nullptr},
    });
    dslFsrUp_ = mkDsl({
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr},
        {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr},
        {3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, CS, nullptr},
    });
    dslRcas_ = mkDsl({
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, CS, nullptr},
    });
    dslFg_ = mkDsl({
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr},
        {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr},
        {3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, CS, nullptr},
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
        plPbrRt_  = mkPl({dslUbo_, dslPbrTex_, rt_.dsl()}, sizeof(DrawPush));
        plInstRt_ = mkPl({dslUbo_, dslInstTex_, rt_.dsl()}, sizeof(DrawPush));
        plRtCompHw_ = mkPl({dslUbo_, dslRtComp_, rt_.dsl()}, 0, CS);
    }
    plShadow_ = mkPl({dslUbo_}, sizeof(DrawPush));
    plGbuf_ = mkPl({dslUbo_}, sizeof(DrawPush));
    plFx_ = mkPl({dslUbo_}, sizeof(DrawPush));
    plPost1_ = mkPl({dslUbo_, dslPost1_}, 16);
    plPost2_ = mkPl({dslUbo_, dslPost2_}, 16);
    plPost3_ = mkPl({dslUbo_, dslPost3_}, 16);
    plUI_ = mkPl({dslUbo_, dslPost1_}, 16);

    plRtComp_ = mkPl({dslUbo_, dslRtComp_}, 0, CS);
    plDenoise_ = mkPl({dslUbo_, dslDenoise_}, 0, CS);
    plMotion_ = mkPl({dslUbo_, dslMotion_}, 0, CS);
    plFsrUp_ = mkPl({dslUbo_, dslFsrUp_}, 0, CS);
    plRcas_ = mkPl({dslUbo_, dslRcas_}, 16, CS);
    plFg_ = mkPl({dslUbo_, dslFg_}, 0, CS);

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
    mkUbo(uboMainBuf_, dsUboMain_);
    mkUbo(uboReflBuf_, dsUboRefl_);
    for (int f = 0; f < 6; ++f) mkUbo(uboCubeBuf_[f], dsUboCube_[f]);

    dsPbrRoad_ = allocSet(dslPbrTex_); dsPbrConc_ = allocSet(dslPbrTex_);
    dsPbrRail_ = allocSet(dslPbrTex_); dsPbrWhite_ = allocSet(dslPbrTex_);
    dsPbrReflSafe_ = allocSet(dslPbrTex_); dsPbrCubeSafe_ = allocSet(dslPbrTex_);
    dsInst_ = allocSet(dslInstTex_);
    dsSky_ = allocSet(dslPost1_); dsSsao_ = allocSet(dslPost3_);
    dsBlurH_ = allocSet(dslPost3_); dsBlurV_ = allocSet(dslPost3_);
    dsSsr_ = allocSet(dslPost3_); dsSsrComp_ = allocSet(dslPost1_);
    dsCloud_ = allocSet(dslPost2_); dsCloudComp_ = allocSet(dslPost1_);
    dsVol_ = allocSet(dslPost3_); dsVolComp_ = allocSet(dslPost1_);
    dsBright_ = allocSet(dslPost1_); dsBrightFsr_ = allocSet(dslPost1_);
    dsBloomH_ = allocSet(dslPost1_); dsBloomV_ = allocSet(dslPost1_);
    dsComp_ = allocSet(dslPost2_); dsCompFsr_ = allocSet(dslPost2_); dsUI_ = allocSet(dslPost1_);
    dsBlitFg_[0] = allocSet(dslPost1_); dsBlitFg_[1] = allocSet(dslPost1_); dsBlitMid_ = allocSet(dslPost1_);
    dsRtComp_ = allocSet(dslRtComp_); dsDenoise_ = allocSet(dslDenoise_);
    dsMotion_ = allocSet(dslMotion_);
    dsFsrUp_[0] = allocSet(dslFsrUp_); dsFsrUp_[1] = allocSet(dslFsrUp_);
    dsRcas_[0] = allocSet(dslRcas_); dsRcas_[1] = allocSet(dslRcas_);
    dsFg_[0] = allocSet(dslFg_); dsFg_[1] = allocSet(dslFg_);
    return true;
}

bool ApexRenderer::createRenderPasses(VkContext& vk) {
    rpShadow_ = vk.createRenderPass(VK_FORMAT_UNDEFINED, false, VK_IMAGE_LAYOUT_UNDEFINED,
                                    vk.depthFormat, true, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, false, true);
    rpGbuf_ = vk.createRenderPass(gbufNormFmt_, true, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                  vk.depthFormat, true, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, true);
    rpPost_ = vk.createRenderPass(hdrFmt_, true, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                  VK_FORMAT_UNDEFINED, false, VK_IMAGE_LAYOUT_UNDEFINED, true, false);
    rpHdrClear_ = vk.createRenderPass(hdrFmt_, true, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                      vk.depthFormat, true, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, true, true);
    rpHdrLoad_ = vk.createRenderPass(hdrFmt_, true, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                     vk.depthFormat, true, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, false, false,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    rpRefl_ = vk.createRenderPass(hdrFmt_, true, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                  vk.depthFormat, true, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, true, true);
    rpCube_ = vk.createRenderPass(hdrFmt_, true, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                  vk.depthFormat, true, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, true, true);
    rpSceneOut_ = vk.createRenderPass(VK_FORMAT_R8G8B8A8_UNORM, true, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                      VK_FORMAT_UNDEFINED, false, VK_IMAGE_LAYOUT_UNDEFINED, true, false);
    return true;
}

bool ApexRenderer::createPipelines(VkContext& vk, const PlatformIO& io) {
    auto mk = [&](PipelineDesc d) { return vk.createPipeline(io, d); };
    const auto FF = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    pipeShadow_ = mk({rpShadow_, plShadow_, "shadow.vert.spv", nullptr, VertexLayout::Mesh3D, VK_CULL_MODE_BACK_BIT, FF, true, true, VK_COMPARE_OP_LESS, true, 3.0f, 6.0f, false, BlendMode::Opaque});
    pipeShadowInst_ = mk({rpShadow_, plShadow_, "shadow_inst.vert.spv", nullptr, VertexLayout::Instanced3D, VK_CULL_MODE_BACK_BIT, FF, true, true, VK_COMPARE_OP_LESS, true, 3.0f, 6.0f, false, BlendMode::Opaque});
    pipeGbuf_ = mk({rpGbuf_, plGbuf_, "gbuf.vert.spv", "gbuf.frag.spv", VertexLayout::Mesh3D});
    pipeGbufInst_ = mk({rpGbuf_, plGbuf_, "gbuf_inst.vert.spv", "gbuf.frag.spv", VertexLayout::Instanced3D});
    pipeSsao_ = mk({rpPost_, plPost3_, "full.vert.spv", "ssao.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, false, false});
    pipeBlur_ = mk({rpPost_, plPost3_, "full.vert.spv", "blur.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, false, false});
    pipeSsr_ = mk({rpPost_, plPost3_, "full.vert.spv", "ssr.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, false, false});
    pipeSsrComp_ = mk({rpHdrLoad_, plPost1_, "full.vert.spv", "ssr_comp.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, false, false, VK_COMPARE_OP_ALWAYS, false, 0, 0, true, BlendMode::Alpha});

    pipePbrMain_ = mk({rpHdrClear_, plPbr_, "pbr.vert.spv", "pbr.frag.spv", VertexLayout::Mesh3D});
    pipePbrRefl_ = mk({rpRefl_, plPbr_, "pbr.vert.spv", "pbr.frag.spv", VertexLayout::Mesh3D});
    pipePbrCube_ = mk({rpCube_, plPbr_, "pbr.vert.spv", "pbr.frag.spv", VertexLayout::Mesh3D});
    pipeWaterMain_ = mk({rpHdrLoad_, plPbr_, "pbr.vert.spv", "pbr.frag.spv", VertexLayout::Mesh3D, VK_CULL_MODE_NONE, FF, true, false, VK_COMPARE_OP_LESS, false, 0, 0, true, BlendMode::Alpha});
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
            pipeRtReflHw_ = vk.createComputePipeline(io, "rt_refl_hw.comp.spv", plRtCompHw_);
        }
    }
    if (computeReady_) {
        pipeRtReflCs_   = vk.createComputePipeline(io, "rt_refl_cs.comp.spv", plRtComp_);
        pipeRtDenoise_  = vk.createComputePipeline(io, "rt_denoise.comp.spv", plDenoise_);
        pipeFsrMotion_  = vk.createComputePipeline(io, "fsr3_motion.comp.spv", plMotion_);
        pipeFsrUpscale_ = vk.createComputePipeline(io, "fsr3_upscale.comp.spv", plFsrUp_);
        pipeFsrRcas_    = vk.createComputePipeline(io, "fsr3_rcas.comp.spv", plRcas_);
        pipeFsrFg_      = vk.createComputePipeline(io, "fsr3_framegen.comp.spv", plFg_);
        if (!pipeRtReflCs_ || !pipeRtDenoise_ || !pipeFsrMotion_ || !pipeFsrUpscale_ || !pipeFsrRcas_ || !pipeFsrFg_) {
            APEX_LOGW("One or more compute RT/FSR3 pipelines failed; disabling compute path.");
            computeReady_ = false;
        }
    }

    pipeSkyMain_ = mk({rpHdrClear_, plPost1_, "cloudcomp.vert.spv", "sky.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, true, false, VK_COMPARE_OP_LESS_OR_EQUAL});
    pipeSkyRefl_ = mk({rpRefl_, plPost1_, "cloudcomp.vert.spv", "sky.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, true, false, VK_COMPARE_OP_LESS_OR_EQUAL});
    pipeSkyCube_ = mk({rpCube_, plPost1_, "cloudcomp.vert.spv", "sky.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, true, false, VK_COMPARE_OP_LESS_OR_EQUAL});
    pipeCloud_ = mk({rpPost_, plPost2_, "full.vert.spv", "cloud.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, false, false});
    pipeCloudComp_ = mk({rpHdrLoad_, plPost1_, "cloudcomp.vert.spv", "copy.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, true, false, VK_COMPARE_OP_LESS_OR_EQUAL, false, 0, 0, true, BlendMode::PremultAlpha});
    pipeVolFog_ = mk({rpPost_, plPost3_, "full.vert.spv", "volfog.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, false, false});
    pipeVolComp_ = mk({rpHdrLoad_, plPost1_, "full.vert.spv", "copy.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, false, false, VK_COMPARE_OP_ALWAYS, false, 0, 0, true, BlendMode::Additive});
    pipeFxAlpha_ = mk({rpHdrLoad_, plFx_, "fx.vert.spv", "fx.frag.spv", VertexLayout::Mesh3D, VK_CULL_MODE_NONE, FF, true, false, VK_COMPARE_OP_LESS, false, 0, 0, true, BlendMode::Alpha});
    pipeFxAdd_   = mk({rpHdrLoad_, plFx_, "fx.vert.spv", "fx.frag.spv", VertexLayout::Mesh3D, VK_CULL_MODE_NONE, FF, true, false, VK_COMPARE_OP_LESS, false, 0, 0, true, BlendMode::Additive});
    pipeBright_ = mk({rpPost_, plPost1_, "full.vert.spv", "bright.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, false, false});
    pipeGauss_  = mk({rpPost_, plPost1_, "full.vert.spv", "gauss.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, false, false});
    pipeComp_   = mk({vk.presentRenderPass, plPost2_, "full.vert.spv", "comp.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, false, false});
    pipeCompFg_ = mk({rpSceneOut_, plPost2_, "full.vert.spv", "comp.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, false, false});
    pipeBlitSwap_ = mk({vk.presentRenderPass, plPost1_, "full.vert.spv", "copy.frag.spv", VertexLayout::None, VK_CULL_MODE_NONE, FF, false, false});
    pipeUI_ = mk({vk.presentRenderPass, plUI_, "ui.vert.spv", "ui.frag.spv", VertexLayout::UI2D, VK_CULL_MODE_NONE, FF, false, false, VK_COMPARE_OP_ALWAYS, false, 0, 0, true, BlendMode::Alpha});

    bool ok = pipeShadow_ && pipeShadowInst_ && pipeGbuf_ && pipeGbufInst_ &&
              pipeSsao_ && pipeBlur_ && pipeSsr_ && pipeSsrComp_ &&
              pipePbrMain_ && pipePbrRefl_ && pipePbrCube_ && pipeWaterMain_ &&
              pipeInstMain_ && pipeInstGrass_ && pipeInstRefl_ && pipeInstCube_ &&
              pipeSkyMain_ && pipeSkyRefl_ && pipeSkyCube_ &&
              pipeCloud_ && pipeCloudComp_ && pipeVolFog_ && pipeVolComp_ &&
              pipeFxAlpha_ && pipeFxAdd_ && pipeBright_ && pipeGauss_ &&
              pipeComp_ && pipeCompFg_ && pipeBlitSwap_ && pipeUI_;
    if (!ok) APEX_LOGE("One or more Vulkan pipelines failed to create!");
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

void ApexRenderer::createTargets(VkContext& vk, uint32_t outW, uint32_t outH, int quality, int fsrMode) {
    outW_ = std::max(outW, 64u);
    outH_ = std::max(outH, 64u);
    float fScale = fsrScaleForMode(fsrMode);
    if (fsrMode == 0 && quality == 0) fScale = 0.80f;
    if (fsrMode == 0 && quality == 1) fScale = 0.95f;
    W_ = std::max((uint32_t)std::round(outW_ * fScale), 64u);
    H_ = std::max((uint32_t)std::round(outH_ * fScale), 64u);
    aoW_ = std::max(W_ / 2, 32u); aoH_ = std::max(H_ / 2, 32u);
    reflW_ = std::max(W_ / 2, 32u); reflH_ = std::max(H_ / 2, 32u);
    cloudW_ = std::max(W_ / (quality >= 1 ? 2u : 3u), 32u);
    cloudH_ = std::max(H_ / (quality >= 1 ? 2u : 3u), 32u);
    bW_ = std::max(outW_ / 4, 32u); bH_ = std::max(outH_ / 4, 32u);
    smapSz_ = quality >= 2 ? 2048u : (quality == 1 ? 1536u : 1024u);

    shadowImg_ = vk.createImage(smapSz_, smapSz_, vk.depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
    gbufNorm_  = vk.createImage(W_, H_, gbufNormFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    gbufDepth_ = vk.createImage(W_, H_, vk.depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
    ssaoRaw_   = vk.createImage(aoW_, aoH_, hdrFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    blurH_     = vk.createImage(aoW_, aoH_, hdrFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    blurV_     = vk.createImage(aoW_, aoH_, hdrFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    reflCol_   = vk.createImage(reflW_, reflH_, hdrFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    reflDepth_ = vk.createImage(reflW_, reflH_, vk.depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
    ssrCol_    = vk.createImage(reflW_, reflH_, hdrFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    hdrCol_    = vk.createImage(W_, H_, hdrFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    hdrDepth_  = vk.createImage(W_, H_, vk.depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
    cloudCol_  = vk.createImage(cloudW_, cloudH_, hdrFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    volCol_    = vk.createImage(reflW_, reflH_, hdrFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    brightCol_ = vk.createImage(bW_, bH_, hdrFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    bloomH_    = vk.createImage(bW_, bH_, hdrFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    bloomV_    = vk.createImage(bW_, bH_, hdrFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);

    VkImageUsageFlags stUse = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | (computeReady_ ? VK_IMAGE_USAGE_STORAGE_BIT : 0);
    rtReflRaw_ = vk.createImage(reflW_, reflH_, hdrFmt_, stUse, VK_IMAGE_ASPECT_COLOR_BIT);
    rtReflCol_ = vk.createImage(reflW_, reflH_, hdrFmt_, stUse, VK_IMAGE_ASPECT_COLOR_BIT);
    fsrMotion_ = vk.createImage(W_, H_, hdrFmt_, stUse, VK_IMAGE_ASPECT_COLOR_BIT);
    fsrHist_[0] = vk.createImage(outW_, outH_, hdrFmt_, stUse, VK_IMAGE_ASPECT_COLOR_BIT);
    fsrHist_[1] = vk.createImage(outW_, outH_, hdrFmt_, stUse, VK_IMAGE_ASPECT_COLOR_BIT);
    fsrSharp_   = vk.createImage(outW_, outH_, hdrFmt_, stUse, VK_IMAGE_ASPECT_COLOR_BIT);
    fgImg_[0] = vk.createImage(outW_, outH_, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    fgImg_[1] = vk.createImage(outW_, outH_, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    fgMid_    = vk.createImage(outW_, outH_, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | (computeReady_ ? VK_IMAGE_USAGE_STORAGE_BIT : 0), VK_IMAGE_ASPECT_COLOR_BIT);

    VkCommandBuffer cmd = vk.beginOneShot();
    VkClearColorValue zc{{0,0,0,0}};
    VkImageSubresourceRange r1{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    auto clearToRead = [&](GpuImage& im) {
        vk.transitionImage(cmd, im.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        vkCmdClearColorImage(cmd, im.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zc, 1, &r1);
        vk.transitionImage(cmd, im.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    };
    vk.transitionImage(cmd, shadowImg_.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    vk.transitionImage(cmd, gbufDepth_.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    vk.transitionImage(cmd, blurV_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    vk.transitionImage(cmd, reflCol_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    vk.transitionImage(cmd, cloudCol_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    vk.transitionImage(cmd, volCol_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    clearToRead(ssrCol_); clearToRead(hdrCol_); clearToRead(rtReflRaw_); clearToRead(rtReflCol_);
    clearToRead(fsrMotion_); clearToRead(fsrHist_[0]); clearToRead(fsrHist_[1]); clearToRead(fsrSharp_);
    clearToRead(fgImg_[0]); clearToRead(fgImg_[1]); clearToRead(fgMid_);
    vk.endOneShot(cmd);

    fbShadow_ = mkFb(vk.device, rpShadow_, {shadowImg_.view}, smapSz_, smapSz_);
    fbGbuf_   = mkFb(vk.device, rpGbuf_, {gbufNorm_.view, gbufDepth_.view}, W_, H_);
    fbSsao_   = mkFb(vk.device, rpPost_, {ssaoRaw_.view}, aoW_, aoH_);
    fbBlurH_  = mkFb(vk.device, rpPost_, {blurH_.view}, aoW_, aoH_);
    fbBlurV_  = mkFb(vk.device, rpPost_, {blurV_.view}, aoW_, aoH_);
    fbRefl_   = mkFb(vk.device, rpRefl_, {reflCol_.view, reflDepth_.view}, reflW_, reflH_);
    fbSsr_    = mkFb(vk.device, rpPost_, {ssrCol_.view}, reflW_, reflH_);
    fbHdr_    = mkFb(vk.device, rpHdrClear_, {hdrCol_.view, hdrDepth_.view}, W_, H_);
    fbCloud_  = mkFb(vk.device, rpPost_, {cloudCol_.view}, cloudW_, cloudH_);
    fbVol_    = mkFb(vk.device, rpPost_, {volCol_.view}, reflW_, reflH_);
    fbBright_ = mkFb(vk.device, rpPost_, {brightCol_.view}, bW_, bH_);
    fbBloomH_ = mkFb(vk.device, rpPost_, {bloomH_.view}, bW_, bH_);
    fbBloomV_ = mkFb(vk.device, rpPost_, {bloomV_.view}, bW_, bH_);
    fbFg_[0]  = mkFb(vk.device, rpSceneOut_, {fgImg_[0].view}, outW_, outH_);
    fbFg_[1]  = mkFb(vk.device, rpSceneOut_, {fgImg_[1].view}, outW_, outH_);
    prevValid_ = false;
    fgFrames_ = 0; fgValid_ = false;
    descriptorsInitialized_ = false;
}

void ApexRenderer::destroyTargets(VkContext& vk) {
    auto dfb = [&](VkFramebuffer& f) { if (f) { vkDestroyFramebuffer(vk.device, f, nullptr); f = VK_NULL_HANDLE; } };
    dfb(fbShadow_); dfb(fbGbuf_); dfb(fbSsao_); dfb(fbBlurH_); dfb(fbBlurV_);
    dfb(fbRefl_); dfb(fbSsr_); dfb(fbHdr_); dfb(fbCloud_); dfb(fbVol_);
    dfb(fbBright_); dfb(fbBloomH_); dfb(fbBloomV_); dfb(fbFg_[0]); dfb(fbFg_[1]);
    vk.destroyImage(shadowImg_); vk.destroyImage(gbufNorm_); vk.destroyImage(gbufDepth_);
    vk.destroyImage(ssaoRaw_); vk.destroyImage(blurH_); vk.destroyImage(blurV_);
    vk.destroyImage(reflCol_); vk.destroyImage(reflDepth_); vk.destroyImage(ssrCol_);
    vk.destroyImage(rtReflRaw_); vk.destroyImage(rtReflCol_);
    vk.destroyImage(hdrCol_); vk.destroyImage(hdrDepth_);
    vk.destroyImage(cloudCol_); vk.destroyImage(volCol_);
    vk.destroyImage(brightCol_); vk.destroyImage(bloomH_); vk.destroyImage(bloomV_);
    vk.destroyImage(fsrMotion_); vk.destroyImage(fsrHist_[0]); vk.destroyImage(fsrHist_[1]); vk.destroyImage(fsrSharp_);
    vk.destroyImage(fgImg_[0]); vk.destroyImage(fgImg_[1]); vk.destroyImage(fgMid_);
}

void ApexRenderer::resizeTargets(VkContext& vk, uint32_t outW, uint32_t outH, int quality, int fsrMode) {
    vkDeviceWaitIdle(vk.device);
    destroyTargets(vk);
    createTargets(vk, outW, outH, quality, fsrMode);
}

void ApexRenderer::writeDescriptorSets(VkContext& vk, const TextureSet& tex) {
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
    auto bindPbr = [&](VkDescriptorSet ds, const GpuImage& alb, const GpuImage& nrm, const GpuImage& rgh,
                       const GpuImage& cube, const GpuImage& refl, const GpuImage& rtRefl) {
        upd(ds, {
            {0, alb.view, vk.sampLinearRepeat, S}, {1, nrm.view, vk.sampLinearRepeat, S},
            {2, rgh.view, vk.sampLinearRepeat, S}, {3, tex.terrain.view, vk.sampLinearRepeat, S},
            {4, tex.rock.view, vk.sampLinearRepeat, S}, {5, shadowImg_.view, vk.sampNearestClamp, D},
            {6, blurV_.view, vk.sampLinearClamp, S}, {7, cube.view, vk.sampLinearClamp, S},
            {8, tex.rockNrm.view, vk.sampLinearRepeat, S}, {9, refl.view, vk.sampLinearClamp, S},
            {10, tex.noise256.view, vk.sampLinearRepeat, S}, {11, rtRefl.view, vk.sampLinearClamp, S},
        });
    };
    bindPbr(dsPbrRoad_,     tex.roadAlb,   tex.roadNrm,     tex.roadRgh,      envCube_,   reflCol_,   rtReflCol_);
    bindPbr(dsPbrConc_,     tex.concrete,  tex.concreteNrm, tex.concreteRgh,  envCube_,   reflCol_,   rtReflCol_);
    bindPbr(dsPbrRail_,     tex.guardrail, tex.flatNrm,     tex.guardrailRgh, envCube_,   reflCol_,   rtReflCol_);
    bindPbr(dsPbrWhite_,    tex.white,     tex.flatNrm,     tex.white,        envCube_,   reflCol_,   rtReflCol_);
    bindPbr(dsPbrReflSafe_, tex.roadAlb,   tex.roadNrm,     tex.roadRgh,      envCube_,   dummyRefl_, dummyRefl_);
    bindPbr(dsPbrCubeSafe_, tex.roadAlb,   tex.roadNrm,     tex.roadRgh,      dummyCube_, dummyRefl_, dummyRefl_);

    upd(dsInst_, {
        {0, tex.bark.view, vk.sampLinearRepeat, S}, {1, tex.barkNrm.view, vk.sampLinearRepeat, S},
        {2, tex.rockNrm.view, vk.sampLinearRepeat, S}, {3, shadowImg_.view, vk.sampNearestClamp, D},
        {4, blurV_.view, vk.sampLinearClamp, S}, {5, tex.noise256.view, vk.sampLinearRepeat, S},
    });
    upd(dsSky_, {{0, tex.noise256.view, vk.sampLinearRepeat, S}});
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
    upd(dsBrightFsr_, {{0, fsrSharp_.view, vk.sampLinearClamp, S}});
    upd(dsBloomH_, {{0, brightCol_.view, vk.sampLinearClamp, S}});
    upd(dsBloomV_, {{0, bloomH_.view, vk.sampLinearClamp, S}});
    upd(dsComp_, {{0, hdrCol_.view, vk.sampLinearClamp, S}, {1, bloomV_.view, vk.sampLinearClamp, S}});
    upd(dsCompFsr_, {{0, fsrSharp_.view, vk.sampLinearClamp, S}, {1, bloomV_.view, vk.sampLinearClamp, S}});
    upd(dsBlitFg_[0], {{0, fgImg_[0].view, vk.sampLinearClamp, S}});
    upd(dsBlitFg_[1], {{0, fgImg_[1].view, vk.sampLinearClamp, S}});
    upd(dsBlitMid_, {{0, fgMid_.view, vk.sampLinearClamp, S}});
    upd(dsUI_, {{0, tex.fontAtlas.view, vk.sampLinearClamp, S}});

    if (computeReady_) {
        // RT Compute Pass descriptor set (HW + CS fallback share bindings 0..4; CS also uses binding 5 proxy SSBO)
        VkDescriptorImageInfo ii[5]{
            {vk.sampNearestClamp, gbufDepth_.view, D},
            {vk.sampNearestClamp, gbufNorm_.view, S},
            {vk.sampLinearClamp, hdrCol_.view, S},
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

        // Denoiser
        VkDescriptorImageInfo di[4]{
            {vk.sampLinearClamp, rtReflRaw_.view, S},
            {vk.sampNearestClamp, gbufDepth_.view, D},
            {vk.sampNearestClamp, gbufNorm_.view, S},
            {VK_NULL_HANDLE, rtReflCol_.view, G},
        };
        VkWriteDescriptorSet dw[4]{};
        for (int i = 0; i < 4; ++i) {
            dw[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            dw[i].dstSet = dsDenoise_; dw[i].dstBinding = i; dw[i].descriptorCount = 1;
            dw[i].descriptorType = (i == 3) ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            dw[i].pImageInfo = &di[i];
        }
        vkUpdateDescriptorSets(vk.device, 4, dw, 0, nullptr);

        // Motion Vectors
        VkDescriptorImageInfo mi[2]{
            {vk.sampNearestClamp, gbufDepth_.view, D},
            {VK_NULL_HANDLE, fsrMotion_.view, G},
        };
        VkWriteDescriptorSet mw[2]{};
        mw[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; mw[0].dstSet = dsMotion_; mw[0].dstBinding = 0; mw[0].descriptorCount = 1;
        mw[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; mw[0].pImageInfo = &mi[0];
        mw[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; mw[1].dstSet = dsMotion_; mw[1].dstBinding = 1; mw[1].descriptorCount = 1;
        mw[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; mw[1].pImageInfo = &mi[1];
        vkUpdateDescriptorSets(vk.device, 2, mw, 0, nullptr);

        // FSR3 Upscale + RCAS ping-pong (histIdx 0 writes hist[0] reading hist[1], and vice versa)
        for (int hi = 0; hi < 2; ++hi) {
            int prev = 1 - hi;
            VkDescriptorImageInfo ui[4]{
                {vk.sampLinearClamp, hdrCol_.view, S},
                {vk.sampLinearClamp, fsrMotion_.view, S},
                {vk.sampLinearClamp, fsrHist_[prev].view, S},
                {VK_NULL_HANDLE, fsrHist_[hi].view, G},
            };
            VkWriteDescriptorSet uw[4]{};
            for (int i = 0; i < 4; ++i) {
                uw[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                uw[i].dstSet = dsFsrUp_[hi]; uw[i].dstBinding = i; uw[i].descriptorCount = 1;
                uw[i].descriptorType = (i == 3) ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                uw[i].pImageInfo = &ui[i];
            }
            vkUpdateDescriptorSets(vk.device, 4, uw, 0, nullptr);

            VkDescriptorImageInfo ri[2]{
                {vk.sampLinearClamp, fsrHist_[hi].view, S},
                {VK_NULL_HANDLE, fsrSharp_.view, G},
            };
            VkWriteDescriptorSet rw2[2]{};
            rw2[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; rw2[0].dstSet = dsRcas_[hi]; rw2[0].dstBinding = 0; rw2[0].descriptorCount = 1;
            rw2[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; rw2[0].pImageInfo = &ri[0];
            rw2[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; rw2[1].dstSet = dsRcas_[hi]; rw2[1].dstBinding = 1; rw2[1].descriptorCount = 1;
            rw2[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; rw2[1].pImageInfo = &ri[1];
            vkUpdateDescriptorSets(vk.device, 2, rw2, 0, nullptr);

            // FrameGen: fi=hi means curr is fgImg_[hi], prev is fgImg_[1-hi]
            VkDescriptorImageInfo fi[4]{
                {vk.sampLinearClamp, fgImg_[prev].view, S},
                {vk.sampLinearClamp, fgImg_[hi].view, S},
                {vk.sampLinearClamp, fsrMotion_.view, S},
                {VK_NULL_HANDLE, fgMid_.view, G},
            };
            VkWriteDescriptorSet fw[4]{};
            for (int i = 0; i < 4; ++i) {
                fw[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                fw[i].dstSet = dsFg_[hi]; fw[i].dstBinding = i; fw[i].descriptorCount = 1;
                fw[i].descriptorType = (i == 3) ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                fw[i].pImageInfo = &fi[i];
            }
            vkUpdateDescriptorSets(vk.device, 4, fw, 0, nullptr);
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
    u.uViewProj = vp;
    Mat4::invert(vp, u.uInvVP);
    u.uView = view;
    u.uProj = proj;
    Mat4::invert(proj, u.uInvProj);
    u.uLightVP = lightVP;
    u.uReflVP = reflVP;
    u.uCamPosTime = {eye.x, eye.y, eye.z, rs.timeSec};
    u.uSunDirInt = {tod.sunDir, tod.sunIntensity};
    u.uSunColorExp = {tod.sunColor, tod.exposure};
    u.uZenithCov = {tod.zenithColor, tod.cloudCov};
    u.uHorizonStar = {tod.horizonColor, tod.starAlpha};
    u.uGroundLamp = {tod.groundBounce, tod.lampPower};
    u.uSkyAmbBoost = {tod.skyAmb, tod.ambientBoost};
    u.uFogColorDens = {tod.fogColor, tod.fogDensity};
    u.uCloudLitVol = {tod.cloudColor, tod.volStrength};
    float speedFx = car.boosting ? 1.0f : clampf((car.speed - 190.0f) / 110.0f, 0.0f, 0.65f);
    u.uCloudShadeSpd = {tod.cloudShade, rs.racing ? speedFx : 0.0f};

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
    float cSteps    = rs.quality == 2 ? 32.0f : (rs.quality == 1 ? 22.0f : 14.0f);
    float vSteps    = rs.quality == 2 ? 24.0f : (rs.quality == 1 ? 16.0f : 10.0f);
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
    u.uRtExtra = {(float)activeRtMode, (float)rs.fsrMode, (float)(frameCount_ & 1023u), prevValid_ ? 1.0f : 0.0f};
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

static void bindAndDrawInst(VkCommandBuffer cmd, const GpuInstancedMesh& m) {
    if (m.activeInstances == 0 || m.base.vertexCount == 0) return;
    VkBuffer bufs[2] = {m.base.vb.buffer, m.instBuf.buffer};
    VkDeviceSize offs[2] = {0, 0};
    vkCmdBindVertexBuffers(cmd, 0, 2, bufs, offs);
    if (m.base.indexed) {
        vkCmdBindIndexBuffer(cmd, m.base.ib.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cmd, m.base.indexCount, m.activeInstances, 0, 0, 0);
    } else {
        vkCmdDraw(cmd, m.base.vertexCount, m.activeInstances, 0, 0);
    }
}

void ApexRenderer::recordDrawCar(VkCommandBuffer cmd, VkPipelineLayout pl, const CarMeshes& cm, const AdaptedCar* customCar,
                                 const FitOptions& fit, const CarState& car, const RenderState& rs,
                                 int paintIdx, const Mat4& matCar, bool gbufOrShadow) {
    const auto& paint = kCarPaints[std::clamp(paintIdx, 0, 5)];
    const auto& tod = kTodPresets[std::clamp(rs.todIdx, 0, 3)];
    float hlBoost = 2.1f + tod.lampPower * 1.9f;
    float tlBoost = car.braking ? 5.2f : (1.65f + tod.lampPower * 1.35f);

    auto push = [&](const Mat4& m, int mode, Vec3 base, float metal, Vec3 flake, float rough, Vec3 em, float cc) {
        DrawPush pc{m, {base, metal}, {flake, rough}, {em, cc}, {mode, 0, 0, 0}};
        vkCmdPushConstants(cmd, pl, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
    };

    if (customCar) {
        float spinSign = fit.invertWheelSpin ? -1.0f : 1.0f;
        auto drawItem = [&](const CustomDrawItem& it, const Mat4& mm) {
            if (gbufOrShadow) {
                float mask = (it.role == 1 || it.role == 3) ? 0.92f : (it.role == 0 ? 0.78f : 0.10f);
                push(mm, 0, {1,1,1}, 0, {0,0,0}, 1, {0,0,0}, mask);
                bindAndDrawMesh(cmd, it.mesh);
                return;
            }
            if (it.role == 5) push(mm, 5, {1,0.97f,0.9f}, 0, {0,0,0}, 0.1f, {hlBoost, 0.95f*hlBoost, 0.82f*hlBoost}, 0);
            else if (it.role == 6) push(mm, 5, {1,0.08f,0.06f}, 0, {0,0,0}, 0.1f, {tlBoost, 0.1f*tlBoost, 0.08f*tlBoost}, 0);
            else if (it.role == 1) push(mm, 3, {0.03f,0.05f,0.08f}, 0.35f, {0,0,0}, 0.03f, {0,0,0}, 1.0f);
            else if (it.role == 3) push(mm, 3, {0.85f,0.87f,0.90f}, 0.96f, {0,0,0}, 0.14f, {0,0,0}, 0.35f);
            else if (it.role == 2) push(mm, 3, {0.16f,0.17f,0.19f}, 0.25f, {0,0,0}, 0.48f, {0,0,0}, 0.12f);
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
    push(matCar, 3, {0.03f,0.05f,0.08f}, 0.35f, {0,0,0}, 0.03f, {0,0,0}, gbufOrShadow ? 0.96f : 1.0f); bindAndDrawMesh(cmd, cm.glass);
    push(matCar, 3, {0.16f,0.17f,0.19f}, 0.35f, {0,0,0}, 0.44f, {0,0,0}, gbufOrShadow ? 0.12f : 0.15f); bindAndDrawMesh(cmd, cm.trim);
    push(matCar, 3, {0.85f,0.87f,0.90f}, 1.00f, {0,0,0}, 0.10f, {0,0,0}, gbufOrShadow ? 0.88f : 0.20f); bindAndDrawMesh(cmd, cm.chrome);
    push(matCar, 5, {1.0f,0.97f,0.90f}, 0.0f, {0,0,0}, 0.10f, {hlBoost, 0.95f*hlBoost, 0.82f*hlBoost}, 0.0f); bindAndDrawMesh(cmd, cm.head);
    push(matCar, 5, {1.0f,0.08f,0.06f}, 0.0f, {0,0,0}, 0.10f, {tlBoost, 0.10f*tlBoost, 0.08f*tlBoost}, 0.0f); bindAndDrawMesh(cmd, cm.tail);

    for (const auto& wo : cm.wheelOffsets) {
        float st = wo.front ? car.steer * 0.55f : 0.0f;
        Mat4 mw = Mat4::mul(matCar, Mat4::fromPosYawPitchRoll(wo.x, wo.y, wo.z, st, car.wheelSpin, 0.0f, wo.side, 1, 1));
        push(mw, 3, {0.16f,0.16f,0.17f}, 0.05f, {0,0,0}, 0.84f, {0,0,0}, 0.0f); bindAndDrawMesh(cmd, cm.tire);
        push(mw, 3, {0.80f,0.82f,0.86f}, 0.96f, {0,0,0}, 0.16f, {0,0,0}, gbufOrShadow ? 0.82f : 0.4f); bindAndDrawMesh(cmd, cm.rim);
        if (!gbufOrShadow) {
            push(mw, 3, {0.88f,0.86f,0.82f}, 0.85f, {0,0,0}, 0.32f, {0,0,0}, 0.0f); bindAndDrawMesh(cmd, cm.brake);
        }
    }
}

void ApexRenderer::recordDrawWorld(VkCommandBuffer cmd, VkDescriptorSet uboSet, uint32_t frameIdx,
                                   const WorldMeshes& world, const ForestMeshes& forest,
                                   const CarMeshes& cm, const AdaptedCar* customCar,
                                   const FitOptions& fit, const CarState& car, const RenderState& rs,
                                   const std::vector<TrafficCar>& traffic, const Mat4& matCar,
                                   bool isCube, bool isRefl, bool useRtHw) {
    bool rtOk = useRtHw && rt_.ready() && pipePbrMainRt_ && pipeInstMainRt_ && !isCube && !isRefl;
    VkPipelineLayout plPbr = rtOk ? plPbrRt_ : plPbr_;
    VkPipelineLayout plInst = rtOk ? plInstRt_ : plInst_;
    VkPipeline pipePbr = isCube ? pipePbrCube_ : (isRefl ? pipePbrRefl_ : (rtOk ? pipePbrMainRt_ : pipePbrMain_));
    VkPipeline pipeInst = isCube ? pipeInstCube_ : (isRefl ? pipeInstRefl_ : (rtOk ? pipeInstMainRt_ : pipeInstMain_));
    VkPipeline pipeGrass = rtOk ? pipeInstGrassRt_ : pipeInstGrass_;
    VkPipeline pipeSky = isCube ? pipeSkyCube_ : (isRefl ? pipeSkyRefl_ : pipeSkyMain_);
    VkDescriptorSet dsBase = isCube ? dsPbrCubeSafe_ : (isRefl ? dsPbrReflSafe_ : dsPbrRoad_);
    Mat4 id = Mat4::identity();
    auto pushPbr = [&](const Mat4& m, int mode, float metal, float rough, Vec3 em = {0,0,0}) {
        DrawPush pc{m, {1,1,1,metal}, {0,0,0,rough}, {em,0}, {mode,0,0,0}};
        vkCmdPushConstants(cmd, plPbr, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
    };

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipePbr);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 0, 1, &uboSet, 0, nullptr);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 1, 1, &dsBase, 0, nullptr);
    if (rtOk) {
        VkDescriptorSet rtDs = rt_.descriptorSet(frameIdx);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 2, 1, &rtDs, 0, nullptr);
    }
    pushPbr(id, 1, 0.0f, 0.92f); bindAndDrawMesh(cmd, world.terrainMesh);
    pushPbr(id, 0, 0.02f, 0.92f); bindAndDrawMesh(cmd, world.roadMesh);

    if (!isCube && !isRefl) vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 1, 1, &dsPbrConc_, 0, nullptr);
    pushPbr(id, 0, 0.0f, 0.96f); bindAndDrawMesh(cmd, world.concMesh);
    if (!isCube && !isRefl) vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 1, 1, &dsPbrRail_, 0, nullptr);
    pushPbr(id, 0, 0.72f, 0.34f); bindAndDrawMesh(cmd, world.railMesh);
    if (!isCube && !isRefl) vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 1, 1, &dsPbrWhite_, 0, nullptr);
    pushPbr(id, 0, 0.74f, 0.32f); bindAndDrawMesh(cmd, world.lampPostMesh);
    float lp = 0.65f + kTodPresets[rs.todIdx].lampPower * 2.2f;
    pushPbr(id, 5, 0.0f, 0.1f, {1.0f*lp, 0.82f*lp, 0.48f*lp}); bindAndDrawMesh(cmd, world.lampBulbMesh);

    // Instanced Forest, Boulders, Shrubs & Grass
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeInst);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plInst, 0, 1, &uboSet, 0, nullptr);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plInst, 1, 1, &dsInst_, 0, nullptr);
    if (rtOk) {
        VkDescriptorSet rtDs = rt_.descriptorSet(frameIdx);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plInst, 2, 1, &rtDs, 0, nullptr);
    }
    auto pushInst = [&](int isGrass, int kind) {
        DrawPush pc{id, {1,1,1,0}, {0,0,0,0.9f}, {0,0,0,0}, {0,0,isGrass,kind}};
        vkCmdPushConstants(cmd, plInst, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
    };
    pushInst(0, 1); bindAndDrawInst(cmd, forest.pineTrunk);
    pushInst(0, 0); bindAndDrawInst(cmd, forest.pineCrown);
    pushInst(0, 1); bindAndDrawInst(cmd, forest.broadTrunk);
    pushInst(0, 0); bindAndDrawInst(cmd, forest.broadCrown);
    pushInst(0, 2); bindAndDrawInst(cmd, forest.boulder);
    if (!isCube && !isRefl) {
        pushInst(0, 0); bindAndDrawInst(cmd, forest.shrub);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeGrass);
        pushInst(1, 0); bindAndDrawInst(cmd, forest.grass);
    }

    // Player Car & AI Traffic (both receive denoised full-coverage RT reflections!)
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipePbr);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 0, 1, &uboSet, 0, nullptr);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 1, 1, isCube ? &dsPbrCubeSafe_ : (isRefl ? &dsPbrReflSafe_ : &dsPbrWhite_), 0, nullptr);
    if (rtOk) {
        VkDescriptorSet rtDs = rt_.descriptorSet(frameIdx);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 2, 1, &rtDs, 0, nullptr);
    }
    if (!isCube) recordDrawCar(cmd, plPbr, cm, customCar, fit, car, rs, rs.paintIdx, matCar, false);
    for (const auto& tc : traffic) {
        if (std::hypot(tc.pos.x - car.x, tc.pos.z - car.z) > 380.0f) continue;
        Mat4 mt = Mat4::fromPosYawPitchRoll(tc.pos.x, tc.pos.y, tc.pos.z, tc.yaw, -tc.pitch, 0, 0.95f, 0.98f, 0.95f);
        DrawPush pc{mt, {tc.color, 0.65f}, {tc.color + Vec3{0.12f,0.12f,0.12f}, 0.22f}, {0,0,0,0.92f}, {2,0,0,0}};
        vkCmdPushConstants(cmd, plPbr, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
        bindAndDrawMesh(cmd, cm.tfBody);
        pc.uBaseMetal = {0.05f,0.07f,0.10f,0.25f}; pc.uFlakeRough = {0,0,0,0.04f}; pc.uEmissiveCC = {0,0,0,1.0f}; pc.uFlags[0] = 3;
        vkCmdPushConstants(cmd, plPbr, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
        bindAndDrawMesh(cmd, cm.tfGlass);
    }

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeSky);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 0, 1, &uboSet, 0, nullptr);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 1, 1, &dsSky_, 0, nullptr);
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
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 0, 1, &dsUboMain_, 0, nullptr);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 1, 1, &blitDs, 0, nullptr);
    vkCmdDraw(cmd, 3, 1, 0, 0);

    if (hud.activeVerts > 0) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeUI_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plUI_, 0, 1, &dsUboMain_, 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plUI_, 1, 1, &dsUI_, 0, nullptr);
        float invSc[4] = {1.0f / vk.swapExtent.width, 1.0f / vk.swapExtent.height, 0, 0};
        vkCmdPushConstants(cmd, plUI_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, 16, invSc);
        VkDeviceSize off = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &hud.vertexBuf.buffer, &off);
        vkCmdDraw(cmd, hud.activeVerts, 1, 0, 0);
    }
    vkCmdEndRenderPass(cmd);
}

void ApexRenderer::renderGeneratedPresent(VkContext& vk, uint32_t swapImgIdx, const HudRenderer& hud) {
    if (!descriptorsInitialized_) return;
    // Zero 3D cost! Presents the held real frame N right after Tick A presented midpoint (N-0.5)
    presentImageWithUI(vk.cmds[vk.frameIdx], vk, swapImgIdx, dsBlitFg_[fgCur_], hud);
}

bool ApexRenderer::copyFgMidToSwapchain(VkContext& vk, uint32_t swapImgIdx, const HudRenderer& hud) {
    if (!fgValid_ || !computeReady_ || !descriptorsInitialized_) return false;
    presentImageWithUI(vk.cmds[vk.frameIdx], vk, swapImgIdx, dsBlitMid_, hud);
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
                               const TextureSet& tex,
                               const HudRenderer& hud) {
    if (!descriptorsInitialized_) writeDescriptorSets(vk, tex);
    frameCount_++;
    VkCommandBuffer cmd = vk.cmds[vk.frameIdx];
    const auto& tod = kTodPresets[std::clamp(rs.todIdx, 0, 3)];

    // Resolve active RT mode: 0=OFF, 1=HW Ray Query (when supported), 2=Compute Shader Fallback
    int activeRtMode = rs.rtMode;
    if (activeRtMode == 1 && (!rt_.ready() || !pipePbrMainRt_ || !pipeWaterMainRt_)) {
        activeRtMode = computeReady_ ? 2 : 0; // Automatic seamless fallback to Compute Shader RT!
    }
    if (activeRtMode == 2 && !computeReady_) activeRtMode = 0;
    bool rtHwActive = (activeRtMode == 1);
    bool useFsr = (rs.fsrMode > 0 && computeReady_);
    bool useFg  = (rs.frameGenOn && computeReady_);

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

    // Un-jittered & Halton(2,3) jittered projections for FSR3 temporal super-resolution!
    Mat4 projUnjit = Mat4::perspectiveVK(rs.camFov, (float)outW_ / outH_, 0.25f, 1600.0f);
    Mat4 proj = projUnjit;
    Vec2 jitNdc{0.0f, 0.0f};
    if (useFsr) {
        uint32_t ji = (uint32_t)(frameCount_ % 8u) + 1u;
        jitNdc.x = (haltonSeq(ji, 2u) - 0.5f) * (2.0f / (float)W_);
        jitNdc.y = (haltonSeq(ji, 3u) - 0.5f) * (2.0f / (float)H_);
        proj.m[8] += jitNdc.x;
        proj.m[9] += jitNdc.y;
    }
    Mat4 view = Mat4::lookAt(rs.camPos, rs.camTarget, {0,1,0});
    Mat4 vp = Mat4::mul(proj, view);
    Mat4 vpUnjit = Mat4::mul(projUnjit, view);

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

    float offX = customCar ? fit.offsetX : 0.0f;
    float offY = customCar ? fit.offsetY : 0.0f;
    float offZ = customCar ? fit.offsetZ : 0.0f;
    float sy = std::sin(car.yaw), cy = std::cos(car.yaw);
    Mat4 matCar = Mat4::fromPosYawPitchRoll(car.x + cy*offX + sy*offZ, car.y + offY, car.z - sy*offX + cy*offZ,
                                            car.yaw, -car.pitch + car.suspPitch, car.roll + car.suspRoll);

    bool nearLake = std::hypot(kLakeCX - rs.camPos.x, kLakeCZ - rs.camPos.z) < 580.0f;
    bool nearRiver = (rs.camPos.x > 60.0f && rs.camPos.x < 810.0f &&
                      std::fabs(rs.camPos.z - riverCenterZ(rs.camPos.x)) < 260.0f);
    bool needPlanar = rs.camPos.y > kLakeY + 0.05f && (nearLake || nearRiver);

    fillGlobalUBO(*static_cast<GlobalUBO*>(uboMainBuf_.mapped), rs, vp, view, proj, lightVP, reflVP,
                  rs.camPos, car, fit, customCar, false, needPlanar, false, rtHwActive, activeRtMode, jitNdc);
    if (needPlanar) {
        fillGlobalUBO(*static_cast<GlobalUBO*>(uboReflBuf_.mapped), rs, reflVP, rView, projUnjit, lightVP, reflVP,
                      reflEye, car, fit, customCar, false, false, true, false, 0, {0,0});
    }

    // ---- PASS 0: HW TLAS OR COMPUTE PROXY SCENE UPDATE ----
    if (activeRtMode == 1) {
        rt_.updateTLAS(cmd, vk, vk.frameIdx, car, matCar, rs.paintIdx, traffic, forest, rs.quality);
    } else if (activeRtMode == 2) {
        rt_.updateProxyScene(car, rs.paintIdx, traffic, forest);
    }

    // ---- PASS 1: LIVE ENVIRONMENT CUBEMAP (256x256 HDR, mipmapped) ----
    static const struct { Vec3 d, u; } kCubeDirs[6] = {
        {{1,0,0},{0,-1,0}}, {{-1,0,0},{0,-1,0}}, {{0,1,0},{0,0,1}},
        {{0,-1,0},{0,0,-1}}, {{0,0,1},{0,-1,0}}, {{0,0,-1},{0,-1,0}}
    };
    Mat4 cProj = Mat4::perspectiveVK(kPi * 0.5f, 1.0f, 0.4f, 1500.0f);
    Vec3 cEye{car.x, car.y + 1.15f, car.z};
    int cubeStride = rs.quality == 2 ? 1 : (rs.quality == 1 ? 2 : 3);
    int startF = cubeDirty_ ? 0 : (frameCount_ % cubeStride == 0 ? cubeCursor_ : -1);
    int endF = cubeDirty_ ? 6 : (startF >= 0 ? startF + 1 : -1);
    if (startF >= 0) {
        for (int f = startF; f < endF; ++f) {
            Mat4 cView = Mat4::lookAt(cEye, cEye + kCubeDirs[f].d, kCubeDirs[f].u);
            Mat4 cVP = Mat4::mul(cProj, cView);
            fillGlobalUBO(*static_cast<GlobalUBO*>(uboCubeBuf_[f].mapped), rs, cVP, cView, cProj, lightVP, reflVP,
                          cEye, car, fit, customCar, true, false, false, false, 0, {0,0});
            beginRp(rpCube_, cubeFbs_[f], kCubeSz, kCubeSz, {tod.fogColor, 1.0f}, true, true);
            recordDrawWorld(cmd, dsUboCube_[f], vk.frameIdx, world, forest, cm, customCar, fit, car, rs, traffic, matCar, true, false, false);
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

    // ---- PASS 2: DIRECTIONAL SUN SHADOW MAP ----
    beginRp(rpShadow_, fbShadow_, smapSz_, smapSz_, {0,0,0,0}, false, true);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeShadow_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plShadow_, 0, 1, &dsUboMain_, 0, nullptr);
    DrawPush shPc{Mat4::identity(), {1,1,1,0}, {0,0,0,0}, {0,0,0,0}, {0,0,0,0}};
    vkCmdPushConstants(cmd, plShadow_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &shPc);
    bindAndDrawMesh(cmd, world.roadMesh);
    bindAndDrawMesh(cmd, world.concMesh);
    bindAndDrawMesh(cmd, world.railMesh);
    bindAndDrawMesh(cmd, world.lampPostMesh);
    recordDrawCar(cmd, plShadow_, cm, customCar, fit, car, rs, rs.paintIdx, matCar, true);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeShadowInst_);
    bindAndDrawInst(cmd, forest.pineTrunk);
    bindAndDrawInst(cmd, forest.pineCrown);
    bindAndDrawInst(cmd, forest.broadTrunk);
    bindAndDrawInst(cmd, forest.broadCrown);
    bindAndDrawInst(cmd, forest.boulder);
    vkCmdEndRenderPass(cmd);

    // ---- PASS 3: G-BUFFER (full reflectivity masks for car, rims, traffic, rails, lamps, road!) + SSAO ----
    beginRp(rpGbuf_, fbGbuf_, W_, H_, {0.5f,0.5f,1.0f,0.0f}, true, true);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeGbuf_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plGbuf_, 0, 1, &dsUboMain_, 0, nullptr);
    shPc.uEmissiveCC.w = 0.0f; // terrain matte
    vkCmdPushConstants(cmd, plGbuf_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &shPc);
    bindAndDrawMesh(cmd, world.terrainMesh);
    shPc.uEmissiveCC.w = 0.38f; // highway asphalt wheel tracks + wet River Ford
    vkCmdPushConstants(cmd, plGbuf_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &shPc);
    bindAndDrawMesh(cmd, world.roadMesh);
    shPc.uEmissiveCC.w = 0.0f;
    vkCmdPushConstants(cmd, plGbuf_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &shPc);
    bindAndDrawMesh(cmd, world.concMesh);
    shPc.uEmissiveCC.w = 0.68f; // steel W-beam guardrail
    vkCmdPushConstants(cmd, plGbuf_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &shPc);
    bindAndDrawMesh(cmd, world.railMesh);
    shPc.uEmissiveCC.w = 0.62f; // metallic lamp posts
    vkCmdPushConstants(cmd, plGbuf_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &shPc);
    bindAndDrawMesh(cmd, world.lampPostMesh);
    // Player car (body, glass, trim, chrome, rims!)
    recordDrawCar(cmd, plGbuf_, cm, customCar, fit, car, rs, rs.paintIdx, matCar, true);
    // AI Traffic cars (now get full RT reflections + appear in CS-RT + motion vectors!)
    for (const auto& tc : traffic) {
        if (std::hypot(tc.pos.x - car.x, tc.pos.z - car.z) > 320.0f) continue;
        Mat4 mt = Mat4::fromPosYawPitchRoll(tc.pos.x, tc.pos.y, tc.pos.z, tc.yaw, -tc.pitch, 0, 0.95f, 0.98f, 0.95f);
        DrawPush tPc{mt, {1,1,1,0}, {0,0,0,1}, {0,0,0,0.82f}, {0,0,0,0}};
        vkCmdPushConstants(cmd, plGbuf_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &tPc);
        bindAndDrawMesh(cmd, cm.tfBody);
        tPc.uEmissiveCC.w = 0.94f;
        vkCmdPushConstants(cmd, plGbuf_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &tPc);
        bindAndDrawMesh(cmd, cm.tfGlass);
    }
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeGbufInst_);
    shPc.uEmissiveCC.w = 0.0f;
    vkCmdPushConstants(cmd, plGbuf_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &shPc);
    bindAndDrawInst(cmd, forest.pineTrunk);
    bindAndDrawInst(cmd, forest.broadTrunk);
    bindAndDrawInst(cmd, forest.boulder);
    vkCmdEndRenderPass(cmd);

    if (rs.aoOn) {
        beginRp(rpPost_, fbSsao_, aoW_, aoH_, {1,1,1,1}, true, false);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeSsao_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost3_, 0, 1, &dsUboMain_, 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost3_, 1, 1, &dsSsao_, 0, nullptr);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRenderPass(cmd);

        Vec4 bDirH{1.0f / aoW_, 0.0f, 0.0f, 0.0f};
        beginRp(rpPost_, fbBlurH_, aoW_, aoH_, {1,1,1,1}, true, false);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeBlur_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost3_, 0, 1, &dsUboMain_, 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost3_, 1, 1, &dsBlurH_, 0, nullptr);
        vkCmdPushConstants(cmd, plPost3_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, 16, &bDirH);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRenderPass(cmd);

        Vec4 bDirV{0.0f, 1.0f / aoH_, 0.0f, 0.0f};
        beginRp(rpPost_, fbBlurV_, aoW_, aoH_, {1,1,1,1}, true, false);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeBlur_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost3_, 0, 1, &dsUboMain_, 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost3_, 1, 1, &dsBlurV_, 0, nullptr);
        vkCmdPushConstants(cmd, plPost3_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, 16, &bDirV);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRenderPass(cmd);
    }

    // ---- PASS 3b: HALF-RES PLANAR WATER REFLECTION ----
    if (needPlanar) {
        beginRp(rpRefl_, fbRefl_, reflW_, reflH_, {tod.fogColor, 1.0f}, true, true);
        recordDrawWorld(cmd, dsUboRefl_, vk.frameIdx, world, forest, cm, customCar, fit, car, rs, traffic, matCar, false, true, false);
        vkCmdEndRenderPass(cmd);
    }

    // ---- PASS 3c: HALF-RES FULL-COVERAGE RT REFLECTIONS (HW Ray Query OR Compute Shader Fallback!) + BILATERAL DENOISE ----
    if (computeReady_ && activeRtMode > 0) {
        vk.transitionImage(cmd, rtReflRaw_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
        uint32_t gx = (reflW_ + 7u) / 8u, gy = (reflH_ + 7u) / 8u;
        if (activeRtMode == 1 && pipeRtReflHw_) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeRtReflHw_);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plRtCompHw_, 0, 1, &dsUboMain_, 0, nullptr);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plRtCompHw_, 1, 1, &dsRtComp_, 0, nullptr);
            VkDescriptorSet rtDs = rt_.descriptorSet(vk.frameIdx);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plRtCompHw_, 2, 1, &rtDs, 0, nullptr);
        } else {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeRtReflCs_);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plRtComp_, 0, 1, &dsUboMain_, 0, nullptr);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plRtComp_, 1, 1, &dsRtComp_, 0, nullptr);
        }
        vkCmdDispatch(cmd, gx, gy, 1);

        vk.transitionImage(cmd, rtReflRaw_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        vk.transitionImage(cmd, rtReflCol_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeRtDenoise_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plDenoise_, 0, 1, &dsUboMain_, 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plDenoise_, 1, 1, &dsDenoise_, 0, nullptr);
        vkCmdDispatch(cmd, gx, gy, 1);
        vk.transitionImage(cmd, rtReflCol_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

        // Explicit hazard barrier before Pass 4 clears hdrCol_ (which rt_refl_cs read as prevHdr)
        VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             0, 1, &mb, 0, nullptr, 0, nullptr);
    }

    // ---- PASS 4: MAIN FORWARD HDR OPAQUE SCENE (samples denoised rtReflCol_ in 1 tap!) ----
    beginRp(rpHdrClear_, fbHdr_, W_, H_, {tod.fogColor, 1.0f}, true, true);
    recordDrawWorld(cmd, dsUboMain_, vk.frameIdx, world, forest, cm, customCar, fit, car, rs, traffic, matCar, false, false, rtHwActive);
    vkCmdEndRenderPass(cmd);

    // ---- PASS 4b: Legacy fragment SSR only when RT is OFF and SSR is ON ----
    if (activeRtMode == 0 && rs.ssrOn) {
        beginRp(rpPost_, fbSsr_, reflW_, reflH_, {0,0,0,0}, true, false);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeSsr_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost3_, 0, 1, &dsUboMain_, 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost3_, 1, 1, &dsSsr_, 0, nullptr);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRenderPass(cmd);
    }

    // ---- PASS 4c: 3D RAYMARCHED VOLUMETRIC CLOUDS ----
    if (rs.cloudsOn) {
        beginRp(rpPost_, fbCloud_, cloudW_, cloudH_, {0,0,0,0}, true, false);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeCloud_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost2_, 0, 1, &dsUboMain_, 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost2_, 1, 1, &dsCloud_, 0, nullptr);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRenderPass(cmd);
    }

    // ---- PASS 4d: SHADOW-AWARE VOLUMETRIC GOD-RAY FOG ----
    beginRp(rpPost_, fbVol_, reflW_, reflH_, {0,0,0,0}, true, false);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeVolFog_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost3_, 0, 1, &dsUboMain_, 0, nullptr);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost3_, 1, 1, &dsVol_, 0, nullptr);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);

    // ---- PASS 5: COMPOSITE CLOUDS + VOLFOG + TRANSLUCENT LAKE & RIVER FORD + FX ----
    beginRp(rpHdrLoad_, fbHdr_, W_, H_, {0,0,0,0}, false, false);
    if (rs.cloudsOn) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeCloudComp_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 0, 1, &dsUboMain_, 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 1, 1, &dsCloudComp_, 0, nullptr);
        vkCmdDraw(cmd, 3, 1, 0, 0);
    }
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeVolComp_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 0, 1, &dsUboMain_, 0, nullptr);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 1, 1, &dsVolComp_, 0, nullptr);
    vkCmdDraw(cmd, 3, 1, 0, 0);

    if (activeRtMode == 0 && rs.ssrOn) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeSsrComp_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 0, 1, &dsUboMain_, 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 1, 1, &dsSsrComp_, 0, nullptr);
        vkCmdDraw(cmd, 3, 1, 0, 0);
    }

    // Translucent Alpine Lake & Shallow River Ford (6-node Kelvin V-wake + Planar + HW-RT or CS-proxy car reflection!)
    {
        bool waterRt = rtHwActive && pipeWaterMainRt_;
        VkPipelineLayout wPl = waterRt ? plPbrRt_ : plPbr_;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, waterRt ? pipeWaterMainRt_ : pipeWaterMain_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, wPl, 0, 1, &dsUboMain_, 0, nullptr);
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

    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plFx_, 0, 1, &dsUboMain_, 0, nullptr);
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
    if (tod.lampPower > 0.4f) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeFxAdd_);
        for (int hi = 0; hi < 2; ++hi) {
            Vec3 hp = customCar ? customCar->headlightLocal[hi] : Vec3{hi == 0 ? -0.64f : 0.64f, 0.60f, 2.08f};
            DrawPush pc{Mat4::mul(matCar, Mat4::fromPosYawPitchRoll(hp.x, hp.y, hp.z + 0.06f, 0, 0.04f, 0)),
                        {1.0f,0.94f,0.78f, std::min(0.24f, tod.lampPower * 0.09f)}, {0,0,0,0}, {0,0,0,0}, {0,0,3,0}};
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
    if (!smoke.empty()) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeFxAlpha_);
        float bYaw = std::atan2(rs.camPos.x - car.x, rs.camPos.z - car.z);
        for (const auto& sp : smoke) {
            float lifeT = 1.0f - sp.age / std::max(sp.life, 0.1f);
            Vec4 col = (sp.kind == 1) ? Vec4{0.84f, 0.95f, 1.0f, lifeT * 0.24f}
                     : (sp.kind == 2) ? Vec4{0.86f, 0.92f, 0.98f, lifeT * 0.14f}
                                      : Vec4{0.90f, 0.91f, 0.92f, lifeT * 0.36f};
            int fMode = (sp.kind == 1) ? 5 : 1;
            DrawPush pc{Mat4::fromPosYawPitchRoll(sp.x, sp.y, sp.z, bYaw, 0, 0, sp.size, sp.size, sp.size),
                        col, {0,0,0,0}, {0,0,0,0}, {0,0,fMode,0}};
            vkCmdPushConstants(cmd, plFx_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
            bindAndDrawMesh(cmd, cm.smokeQuad);
        }
    }
    vkCmdEndRenderPass(cmd);

    // ---- PASS 6a: FSR3 MOTION VECTORS + TEMPORAL SUPER-RESOLUTION + RCAS ----
    if (computeReady_ && (useFsr || useFg)) {
        vk.transitionImage(cmd, fsrMotion_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeFsrMotion_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plMotion_, 0, 1, &dsUboMain_, 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plMotion_, 1, 1, &dsMotion_, 0, nullptr);
        vkCmdDispatch(cmd, (W_ + 7u) / 8u, (H_ + 7u) / 8u, 1);
        vk.transitionImage(cmd, fsrMotion_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }

    if (useFsr) {
        histCur_ = 1 - histCur_;
        vk.transitionImage(cmd, fsrHist_[histCur_].image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeFsrUpscale_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plFsrUp_, 0, 1, &dsUboMain_, 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plFsrUp_, 1, 1, &dsFsrUp_[histCur_], 0, nullptr);
        vkCmdDispatch(cmd, (outW_ + 7u) / 8u, (outH_ + 7u) / 8u, 1);
        vk.transitionImage(cmd, fsrHist_[histCur_].image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

        vk.transitionImage(cmd, fsrSharp_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeFsrRcas_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plRcas_, 0, 1, &dsUboMain_, 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plRcas_, 1, 1, &dsRcas_[histCur_], 0, nullptr);
        Vec4 rcasP{0.85f, 0.0f, 0.0f, 0.0f};
        vkCmdPushConstants(cmd, plRcas_, VK_SHADER_STAGE_COMPUTE_BIT, 0, 16, &rcasP);
        vkCmdDispatch(cmd, (outW_ + 7u) / 8u, (outH_ + 7u) / 8u, 1);
        vk.transitionImage(cmd, fsrSharp_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }

    // ---- PASS 6b: HDR BLOOM ----
    beginRp(rpPost_, fbBright_, bW_, bH_, {0,0,0,1}, true, false);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeBright_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 0, 1, &dsUboMain_, 0, nullptr);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 1, 1, useFsr ? &dsBrightFsr_ : &dsBright_, 0, nullptr);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);

    Vec4 gDirH{1.4f / bW_, 0.0f, 0.0f, 0.0f};
    beginRp(rpPost_, fbBloomH_, bW_, bH_, {0,0,0,1}, true, false);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeGauss_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 0, 1, &dsUboMain_, 0, nullptr);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 1, 1, &dsBloomH_, 0, nullptr);
    vkCmdPushConstants(cmd, plPost1_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, 16, &gDirH);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);

    Vec4 gDirV{0.0f, 1.4f / bH_, 0.0f, 0.0f};
    beginRp(rpPost_, fbBloomV_, bW_, bH_, {0,0,0,1}, true, false);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeGauss_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 0, 1, &dsUboMain_, 0, nullptr);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 1, 1, &dsBloomV_, 0, nullptr);
    vkCmdPushConstants(cmd, plPost1_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, 16, &gDirV);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);

    // ---- PASS 7: ACES TONEMAP -> (optional) MONOTONIC FSR3 FRAMEGEN -> CRISP NATIVE SDF UI ----
    VkDescriptorSet compDs = useFsr ? dsCompFsr_ : dsComp_;
    if (useFg) {
        fgCur_ = 1 - fgCur_;
        // Render tonemapped scene-only (NO UI!) to fgImg_[fgCur_] so FG never smears HUD/text
        beginRp(rpSceneOut_, fbFg_[fgCur_], outW_, outH_, {0,0,0,1}, true, false);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeCompFg_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost2_, 0, 1, &dsUboMain_, 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost2_, 1, 1, &compDs, 0, nullptr);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRenderPass(cmd);

        fgFrames_++;
        fgValid_ = (fgFrames_ >= 2);
        if (fgValid_) {
            // Compute exact midpoint interpolated frame (N-0.5) between N-1 and N!
            vk.transitionImage(cmd, fgMid_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeFsrFg_);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plFg_, 0, 1, &dsUboMain_, 0, nullptr);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plFg_, 1, 1, &dsFg_[fgCur_], 0, nullptr);
            vkCmdDispatch(cmd, (outW_ + 7u) / 8u, (outH_ + 7u) / 8u, 1);
            vk.transitionImage(cmd, fgMid_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            // Present midpoint (N-0.5) first; Tick B presents real frame N right after!
            presentImageWithUI(cmd, vk, swapImgIdx, dsBlitMid_, hud);
        } else {
            presentImageWithUI(cmd, vk, swapImgIdx, dsBlitFg_[fgCur_], hud);
        }
    } else {
        fgFrames_ = 0; fgValid_ = false;
        beginRp(vk.presentRenderPass, vk.swapFramebuffers[swapImgIdx], vk.swapExtent.width, vk.swapExtent.height, {0,0,0,1}, true, false);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeComp_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost2_, 0, 1, &dsUboMain_, 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost2_, 1, 1, &compDs, 0, nullptr);
        vkCmdDraw(cmd, 3, 1, 0, 0);

        if (hud.activeVerts > 0) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeUI_);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plUI_, 0, 1, &dsUboMain_, 0, nullptr);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plUI_, 1, 1, &dsUI_, 0, nullptr);
            float invSc[4] = {1.0f / vk.swapExtent.width, 1.0f / vk.swapExtent.height, 0, 0};
            vkCmdPushConstants(cmd, plUI_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, 16, invSc);
            VkDeviceSize off = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &hud.vertexBuf.buffer, &off);
            vkCmdDraw(cmd, hud.activeVerts, 1, 0, 0);
        }
        vkCmdEndRenderPass(cmd);
    }

    // Store un-jittered history state for next frame's motion vectors & CS-RT reprojection
    prevUnjitVP_ = vpUnjit;
    prevJitNdc_ = jitNdc;
    prevCarPos_ = {car.x + cy*offX + sy*offZ, car.y, car.z - sy*offX + cy*offZ};
    prevValid_ = true;
}

void ApexRenderer::destroy(VkContext& vk) {
    vkDeviceWaitIdle(vk.device);
    destroyTargets(vk);
    rt_.destroy(vk);
    for (int f = 0; f < 6; ++f) {
        if (cubeFbs_[f]) vkDestroyFramebuffer(vk.device, cubeFbs_[f], nullptr);
        if (cubeFaceViews_[f]) vkDestroyImageView(vk.device, cubeFaceViews_[f], nullptr);
        vk.destroyBuffer(uboCubeBuf_[f]);
    }
    vk.destroyImage(cubeDepth_); vk.destroyImage(envCube_);
    vk.destroyImage(dummyCube_); vk.destroyImage(dummyRefl_);
    vk.destroyBuffer(uboMainBuf_); vk.destroyBuffer(uboReflBuf_);

    auto dp = [&](VkPipeline& p) { if (p) { vkDestroyPipeline(vk.device, p, nullptr); p = VK_NULL_HANDLE; } };
    dp(pipeShadow_); dp(pipeShadowInst_); dp(pipeGbuf_); dp(pipeGbufInst_);
    dp(pipeSsao_); dp(pipeBlur_); dp(pipeSsr_); dp(pipeSsrComp_);
    dp(pipePbrMain_); dp(pipePbrRefl_); dp(pipePbrCube_); dp(pipeWaterMain_);
    dp(pipePbrMainRt_); dp(pipeWaterMainRt_);
    dp(pipeInstMain_); dp(pipeInstGrass_); dp(pipeInstRefl_); dp(pipeInstCube_);
    dp(pipeInstMainRt_); dp(pipeInstGrassRt_);
    dp(pipeSkyMain_); dp(pipeSkyRefl_); dp(pipeSkyCube_);
    dp(pipeCloud_); dp(pipeCloudComp_); dp(pipeVolFog_); dp(pipeVolComp_);
    dp(pipeFxAlpha_); dp(pipeFxAdd_);
    dp(pipeBright_); dp(pipeGauss_); dp(pipeComp_); dp(pipeCompFg_); dp(pipeBlitSwap_); dp(pipeUI_);
    dp(pipeRtReflHw_); dp(pipeRtReflCs_); dp(pipeRtDenoise_);
    dp(pipeFsrMotion_); dp(pipeFsrUpscale_); dp(pipeFsrRcas_); dp(pipeFsrFg_);

    auto dpl = [&](VkPipelineLayout& l) { if (l) { vkDestroyPipelineLayout(vk.device, l, nullptr); l = VK_NULL_HANDLE; } };
    dpl(plPbr_); dpl(plInst_); dpl(plPbrRt_); dpl(plInstRt_);
    dpl(plShadow_); dpl(plGbuf_); dpl(plFx_);
    dpl(plPost1_); dpl(plPost2_); dpl(plPost3_); dpl(plUI_);
    dpl(plRtComp_); dpl(plRtCompHw_); dpl(plDenoise_);
    dpl(plMotion_); dpl(plFsrUp_); dpl(plRcas_); dpl(plFg_);

    auto ddl = [&](VkDescriptorSetLayout& l) { if (l) { vkDestroyDescriptorSetLayout(vk.device, l, nullptr); l = VK_NULL_HANDLE; } };
    ddl(dslUbo_); ddl(dslPbrTex_); ddl(dslInstTex_); ddl(dslPost1_); ddl(dslPost2_); ddl(dslPost3_);
    ddl(dslRtComp_); ddl(dslDenoise_); ddl(dslMotion_); ddl(dslFsrUp_); ddl(dslRcas_); ddl(dslFg_);

    auto drp = [&](VkRenderPass& r) { if (r) { vkDestroyRenderPass(vk.device, r, nullptr); r = VK_NULL_HANDLE; } };
    drp(rpShadow_); drp(rpGbuf_); drp(rpPost_); drp(rpHdrClear_); drp(rpHdrLoad_); drp(rpRefl_); drp(rpCube_); drp(rpSceneOut_);
}

} // namespace apex
