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

bool ApexRenderer::init(VkContext& vk, const PlatformIO& io, const TrackData& /*track*/,
                        const WorldMeshes& world, const ForestMeshes& forest, const CarMeshes& carMeshes) {
    hdrFmt_ = vk.hdrSupported ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM;
    cubeMips_ = vk.hdrMipSupported ? 6u : 1u;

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

    // Initialize hardware VK_KHR_ray_query RT BLAS/TLAS when supported!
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

    createTargets(vk, vk.swapExtent.width, vk.swapExtent.height, 1);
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
    dslUbo_ = mkDsl({{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_ALL_GRAPHICS, nullptr}});
    auto mkTexDsl = [&](uint32_t n) {
        std::vector<VkDescriptorSetLayoutBinding> b;
        for (uint32_t i = 0; i < n; ++i) b.push_back({i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr});
        return mkDsl(b);
    };
    dslPbrTex_ = mkTexDsl(12); // bindings 0..10 + binding 11 uSsrTex!
    dslInstTex_ = mkTexDsl(6);
    dslPost1_ = mkTexDsl(1);
    dslPost2_ = mkTexDsl(2);
    dslPost3_ = mkTexDsl(3);

    auto mkPl = [&](const std::vector<VkDescriptorSetLayout>& sets, uint32_t pushSz) {
        VkPushConstantRange pcr{VK_SHADER_STAGE_ALL_GRAPHICS, 0, pushSz};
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
    }
    plShadow_ = mkPl({dslUbo_}, sizeof(DrawPush));
    plGbuf_ = mkPl({dslUbo_}, sizeof(DrawPush));
    plFx_ = mkPl({dslUbo_}, sizeof(DrawPush));
    plPost1_ = mkPl({dslUbo_, dslPost1_}, 16);
    plPost2_ = mkPl({dslUbo_, dslPost2_}, 16);
    plPost3_ = mkPl({dslUbo_, dslPost3_}, 16);
    plUI_ = mkPl({dslUbo_, dslPost1_}, 16);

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
    dsBright_ = allocSet(dslPost1_); dsBloomH_ = allocSet(dslPost1_); dsBloomV_ = allocSet(dslPost1_);
    dsComp_ = allocSet(dslPost2_); dsUI_ = allocSet(dslPost1_);
    return true;
}

bool ApexRenderer::createRenderPasses(VkContext& vk) {
    rpShadow_ = vk.createRenderPass(VK_FORMAT_UNDEFINED, false, VK_IMAGE_LAYOUT_UNDEFINED,
                                    vk.depthFormat, true, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, false, true);
    rpGbuf_ = vk.createRenderPass(gbufNormFmt_, true, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                  vk.depthFormat, true, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, true, true);
    rpPost_ = vk.createRenderPass(hdrFmt_, true, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                  VK_FORMAT_UNDEFINED, false, VK_IMAGE_LAYOUT_UNDEFINED, true, false);
    // Opaque main HDR pass outputs directly to SHADER_READ_ONLY_OPTIMAL so SSR pass can sample hdrCol_ with ZERO feedback loop!
    rpHdrClear_ = vk.createRenderPass(hdrFmt_, true, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                      vk.depthFormat, true, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, true, true);
    rpHdrLoad_ = vk.createRenderPass(hdrFmt_, true, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                     vk.depthFormat, true, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, false, false,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    rpRefl_ = vk.createRenderPass(hdrFmt_, true, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                  vk.depthFormat, true, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, true, true);
    rpCube_ = vk.createRenderPass(hdrFmt_, true, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                  vk.depthFormat, true, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, true, true);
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

    // Baseline Vulkan 1.1 PBR + Water + Instanced pipelines
    pipePbrMain_ = mk({rpHdrClear_, plPbr_, "pbr.vert.spv", "pbr.frag.spv", VertexLayout::Mesh3D});
    pipePbrRefl_ = mk({rpRefl_, plPbr_, "pbr.vert.spv", "pbr.frag.spv", VertexLayout::Mesh3D});
    pipePbrCube_ = mk({rpCube_, plPbr_, "pbr.vert.spv", "pbr.frag.spv", VertexLayout::Mesh3D});
    pipeWaterMain_ = mk({rpHdrLoad_, plPbr_, "pbr.vert.spv", "pbr.frag.spv", VertexLayout::Mesh3D, VK_CULL_MODE_NONE, FF, true, false, VK_COMPARE_OP_LESS, false, 0, 0, true, BlendMode::Alpha});
    pipeInstMain_ = mk({rpHdrClear_, plInst_, "inst.vert.spv", "inst.frag.spv", VertexLayout::Instanced3D});
    pipeInstGrass_ = mk({rpHdrClear_, plInst_, "inst.vert.spv", "inst.frag.spv", VertexLayout::Instanced3D, VK_CULL_MODE_NONE});
    pipeInstRefl_ = mk({rpRefl_, plInst_, "inst.vert.spv", "inst.frag.spv", VertexLayout::Instanced3D});
    pipeInstCube_ = mk({rpCube_, plInst_, "inst.vert.spv", "inst.frag.spv", VertexLayout::Instanced3D});

    // Hardware VK_KHR_ray_query RT variants (loaded ONLY when device supports RT!)
    if (rt_.ready()) {
        pipePbrMainRt_   = mk({rpHdrClear_, plPbrRt_, "pbr.vert.spv", "pbr_rt.frag.spv", VertexLayout::Mesh3D});
        pipeWaterMainRt_ = mk({rpHdrLoad_,  plPbrRt_, "pbr.vert.spv", "pbr_rt.frag.spv", VertexLayout::Mesh3D, VK_CULL_MODE_NONE, FF, true, false, VK_COMPARE_OP_LESS, false, 0, 0, true, BlendMode::Alpha});
        pipeInstMainRt_  = mk({rpHdrClear_, plInstRt_, "inst.vert.spv", "inst_rt.frag.spv", VertexLayout::Instanced3D});
        pipeInstGrassRt_ = mk({rpHdrClear_, plInstRt_, "inst.vert.spv", "inst_rt.frag.spv", VertexLayout::Instanced3D, VK_CULL_MODE_NONE});
        if (!pipePbrMainRt_ || !pipeWaterMainRt_ || !pipeInstMainRt_ || !pipeInstGrassRt_) {
            APEX_LOGW("RT pipelines failed to create; falling back to PCF + SSR + CubeMap.");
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
    pipeUI_ = mk({vk.presentRenderPass, plUI_, "ui.vert.spv", "ui.frag.spv", VertexLayout::UI2D, VK_CULL_MODE_NONE, FF, false, false, VK_COMPARE_OP_ALWAYS, false, 0, 0, true, BlendMode::Alpha});

    bool ok = pipeShadow_ && pipeShadowInst_ && pipeGbuf_ && pipeGbufInst_ &&
              pipeSsao_ && pipeBlur_ && pipeSsr_ && pipeSsrComp_ &&
              pipePbrMain_ && pipePbrRefl_ && pipePbrCube_ && pipeWaterMain_ &&
              pipeInstMain_ && pipeInstGrass_ && pipeInstRefl_ && pipeInstCube_ &&
              pipeSkyMain_ && pipeSkyRefl_ && pipeSkyCube_ &&
              pipeCloud_ && pipeCloudComp_ && pipeVolFog_ && pipeVolComp_ &&
              pipeFxAlpha_ && pipeFxAdd_ && pipeBright_ && pipeGauss_ && pipeComp_ && pipeUI_;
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

void ApexRenderer::createTargets(VkContext& vk, uint32_t w, uint32_t h, int quality) {
    W_ = std::max(w, 64u); H_ = std::max(h, 64u);
    aoW_ = std::max(W_ / 2, 32u); aoH_ = std::max(H_ / 2, 32u);
    reflW_ = std::max(W_ / 2, 32u); reflH_ = std::max(H_ / 2, 32u);
    cloudW_ = std::max(W_ / (quality >= 1 ? 2u : 3u), 32u);
    cloudH_ = std::max(H_ / (quality >= 1 ? 2u : 3u), 32u);
    bW_ = std::max(W_ / 4, 32u); bH_ = std::max(H_ / 4, 32u);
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
    hdrCol_    = vk.createImage(W_, H_, hdrFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    hdrDepth_  = vk.createImage(W_, H_, vk.depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
    cloudCol_  = vk.createImage(cloudW_, cloudH_, hdrFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    volCol_    = vk.createImage(reflW_, reflH_, hdrFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    brightCol_ = vk.createImage(bW_, bH_, hdrFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    bloomH_    = vk.createImage(bW_, bH_, hdrFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    bloomV_    = vk.createImage(bW_, bH_, hdrFmt_, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);

    VkCommandBuffer cmd = vk.beginOneShot();
    vk.transitionImage(cmd, shadowImg_.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    vk.transitionImage(cmd, gbufDepth_.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    vk.transitionImage(cmd, blurV_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    vk.transitionImage(cmd, reflCol_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    vk.transitionImage(cmd, ssrCol_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkClearColorValue zc{{0,0,0,0}};
    VkImageSubresourceRange r1{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(cmd, ssrCol_.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zc, 1, &r1);
    vk.transitionImage(cmd, ssrCol_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    vk.transitionImage(cmd, cloudCol_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    vk.transitionImage(cmd, volCol_.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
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
    descriptorsInitialized_ = false;
}

void ApexRenderer::destroyTargets(VkContext& vk) {
    auto dfb = [&](VkFramebuffer& f) { if (f) { vkDestroyFramebuffer(vk.device, f, nullptr); f = VK_NULL_HANDLE; } };
    dfb(fbShadow_); dfb(fbGbuf_); dfb(fbSsao_); dfb(fbBlurH_); dfb(fbBlurV_);
    dfb(fbRefl_); dfb(fbSsr_); dfb(fbHdr_); dfb(fbCloud_); dfb(fbVol_);
    dfb(fbBright_); dfb(fbBloomH_); dfb(fbBloomV_);
    vk.destroyImage(shadowImg_); vk.destroyImage(gbufNorm_); vk.destroyImage(gbufDepth_);
    vk.destroyImage(ssaoRaw_); vk.destroyImage(blurH_); vk.destroyImage(blurV_);
    vk.destroyImage(reflCol_); vk.destroyImage(reflDepth_); vk.destroyImage(ssrCol_);
    vk.destroyImage(hdrCol_); vk.destroyImage(hdrDepth_);
    vk.destroyImage(cloudCol_); vk.destroyImage(volCol_);
    vk.destroyImage(brightCol_); vk.destroyImage(bloomH_); vk.destroyImage(bloomV_);
}

void ApexRenderer::resizeTargets(VkContext& vk, uint32_t w, uint32_t h, int quality) {
    vkDeviceWaitIdle(vk.device);
    destroyTargets(vk);
    createTargets(vk, w, h, quality);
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
    auto bindPbr = [&](VkDescriptorSet ds, const GpuImage& alb, const GpuImage& nrm, const GpuImage& rgh,
                       const GpuImage& cube, const GpuImage& refl, const GpuImage& ssr) {
        upd(ds, {
            {0, alb.view, vk.sampLinearRepeat, S}, {1, nrm.view, vk.sampLinearRepeat, S},
            {2, rgh.view, vk.sampLinearRepeat, S}, {3, tex.terrain.view, vk.sampLinearRepeat, S},
            {4, tex.rock.view, vk.sampLinearRepeat, S}, {5, shadowImg_.view, vk.sampNearestClamp, D},
            {6, blurV_.view, vk.sampLinearClamp, S}, {7, cube.view, vk.sampLinearClamp, S},
            {8, tex.rockNrm.view, vk.sampLinearRepeat, S}, {9, refl.view, vk.sampLinearClamp, S},
            {10, tex.noise256.view, vk.sampLinearRepeat, S}, {11, ssr.view, vk.sampLinearClamp, S},
        });
    };
    bindPbr(dsPbrRoad_,     tex.roadAlb,   tex.roadNrm,     tex.roadRgh,      envCube_,   reflCol_,   ssrCol_);
    bindPbr(dsPbrConc_,     tex.concrete,  tex.concreteNrm, tex.concreteRgh,  envCube_,   reflCol_,   ssrCol_);
    bindPbr(dsPbrRail_,     tex.guardrail, tex.flatNrm,     tex.guardrailRgh, envCube_,   reflCol_,   ssrCol_);
    bindPbr(dsPbrWhite_,    tex.white,     tex.flatNrm,     tex.white,        envCube_,   reflCol_,   ssrCol_);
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
    upd(dsBloomH_, {{0, brightCol_.view, vk.sampLinearClamp, S}});
    upd(dsBloomV_, {{0, bloomH_.view, vk.sampLinearClamp, S}});
    upd(dsComp_, {{0, hdrCol_.view, vk.sampLinearClamp, S}, {1, bloomV_.view, vk.sampLinearClamp, S}});
    upd(dsUI_, {{0, tex.fontAtlas.view, vk.sampLinearClamp, S}});
    descriptorsInitialized_ = true;
}

void ApexRenderer::fillGlobalUBO(GlobalUBO& u, const RenderState& rs, const Mat4& vp, const Mat4& view,
                                 const Mat4& proj, const Mat4& lightVP, const Mat4& reflVP,
                                 const Vec3& eye, const CarState& car, const FitOptions& fit,
                                 const AdaptedCar* customCar, bool isCube, bool usePlanar, bool clipEnabled,
                                 bool rtActive) {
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
    u.uRtParams = {rtActive ? 1.0f : 0.0f, (rs.ssrOn && !isCube && !clipEnabled) ? 1.0f : 0.0f, (float)rs.quality, car.waterDepth};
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
                float mask = (it.role == 1 || it.role == 3) ? 0.90f : (it.role == 0 ? 0.72f : 0.08f);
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

    push(matCar, 2, paint.base, paint.metal, paint.flake, paint.rough, {0,0,0}, gbufOrShadow ? 0.78f : 1.0f); bindAndDrawMesh(cmd, cm.body);
    push(matCar, 3, {0.03f,0.05f,0.08f}, 0.35f, {0,0,0}, 0.03f, {0,0,0}, gbufOrShadow ? 0.96f : 1.0f); bindAndDrawMesh(cmd, cm.glass);
    push(matCar, 3, {0.16f,0.17f,0.19f}, 0.35f, {0,0,0}, 0.44f, {0,0,0}, gbufOrShadow ? 0.05f : 0.15f); bindAndDrawMesh(cmd, cm.trim);
    push(matCar, 3, {0.85f,0.87f,0.90f}, 1.00f, {0,0,0}, 0.10f, {0,0,0}, gbufOrShadow ? 0.80f : 0.20f); bindAndDrawMesh(cmd, cm.chrome);
    push(matCar, 5, {1.0f,0.97f,0.90f}, 0.0f, {0,0,0}, 0.10f, {hlBoost, 0.95f*hlBoost, 0.82f*hlBoost}, 0.0f); bindAndDrawMesh(cmd, cm.head);
    push(matCar, 5, {1.0f,0.08f,0.06f}, 0.0f, {0,0,0}, 0.10f, {tlBoost, 0.10f*tlBoost, 0.08f*tlBoost}, 0.0f); bindAndDrawMesh(cmd, cm.tail);

    for (const auto& wo : cm.wheelOffsets) {
        float st = wo.front ? car.steer * 0.55f : 0.0f;
        Mat4 mw = Mat4::mul(matCar, Mat4::fromPosYawPitchRoll(wo.x, wo.y, wo.z, st, car.wheelSpin, 0.0f, wo.side, 1, 1));
        push(mw, 3, {0.16f,0.16f,0.17f}, 0.05f, {0,0,0}, 0.84f, {0,0,0}, 0.0f); bindAndDrawMesh(cmd, cm.tire);
        if (!gbufOrShadow) {
            push(mw, 3, {0.80f,0.82f,0.86f}, 0.96f, {0,0,0}, 0.16f, {0,0,0}, 0.4f); bindAndDrawMesh(cmd, cm.rim);
            push(mw, 3, {0.88f,0.86f,0.82f}, 0.85f, {0,0,0}, 0.32f, {0,0,0}, 0.0f); bindAndDrawMesh(cmd, cm.brake);
        }
    }
}

void ApexRenderer::recordDrawWorld(VkCommandBuffer cmd, VkDescriptorSet uboSet, uint32_t frameIdx,
                                   const WorldMeshes& world, const ForestMeshes& forest,
                                   const CarMeshes& cm, const AdaptedCar* customCar,
                                   const FitOptions& fit, const CarState& car, const RenderState& rs,
                                   const std::vector<TrafficCar>& traffic, const Mat4& matCar,
                                   bool isCube, bool isRefl, bool useRt) {
    bool rtOk = useRt && rt_.ready() && pipePbrMainRt_ && pipeInstMainRt_ && !isCube && !isRefl;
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
    pushPbr(id, 0, 0.72f, 1.0f); bindAndDrawMesh(cmd, world.railMesh);
    if (!isCube && !isRefl) vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPbr, 1, 1, &dsPbrWhite_, 0, nullptr);
    pushPbr(id, 0, 0.7f, 0.42f); bindAndDrawMesh(cmd, world.lampPostMesh);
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

    // Player Car & AI Traffic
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
        DrawPush pc{mt, {tc.color, 0.65f}, {tc.color + Vec3{0.12f,0.12f,0.12f}, 0.24f}, {0,0,0,0.9f}, {2,0,0,0}};
        vkCmdPushConstants(cmd, plPbr, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
        bindAndDrawMesh(cmd, cm.tfBody);
        pc.uBaseMetal = {0.05f,0.07f,0.10f,0.25f}; pc.uFlakeRough = {0,0,0,0.04f}; pc.uEmissiveCC = {0,0,0,1.0f}; pc.uFlags[0] = 3;
        vkCmdPushConstants(cmd, plPbr, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
        bindAndDrawMesh(cmd, cm.tfGlass);
    }

    // Atmospheric Skybox at far depth 0.9999 (Water moved to Pass 5 for translucent blending over submerged ford road & SSR!)
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeSky);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 0, 1, &uboSet, 0, nullptr);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 1, 1, &dsSky_, 0, nullptr);
    vkCmdDraw(cmd, 3, 1, 0, 0);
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
    bool rtActive = rt_.ready() && rs.rtOn && pipePbrMainRt_ && pipeWaterMainRt_;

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

    Mat4 proj = Mat4::perspectiveVK(rs.camFov, (float)W_ / H_, 0.25f, 1600.0f);
    Mat4 view = Mat4::lookAt(rs.camPos, rs.camTarget, {0,1,0});
    Mat4 vp = Mat4::mul(proj, view);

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
    Mat4 reflVP = Mat4::mul(proj, rView);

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
                  rs.camPos, car, fit, customCar, false, needPlanar, false, rtActive);
    if (needPlanar) {
        fillGlobalUBO(*static_cast<GlobalUBO*>(uboReflBuf_.mapped), rs, reflVP, rView, proj, lightVP, reflVP,
                      reflEye, car, fit, customCar, false, false, true, false);
    }

    // ---- PASS 0: HARDWARE RAY QUERY TLAS UPDATE (when active!) ----
    if (rtActive) {
        rt_.updateTLAS(cmd, vk, vk.frameIdx, car, matCar, rs.paintIdx, traffic, forest);
    }

    // ---- PASS 1: LIVE ENVIRONMENT CUBEMAP (256x256 HDR, mipmapped!) ----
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
                          cEye, car, fit, customCar, true, false, false, false);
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

    // ---- PASS 3: G-BUFFER (with reflectivity mask in .a!) + SSAO + BILATERAL BLUR ----
    beginRp(rpGbuf_, fbGbuf_, W_, H_, {0.5f,0.5f,1.0f,0.0f}, true, true);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeGbuf_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plGbuf_, 0, 1, &dsUboMain_, 0, nullptr);
    shPc.uEmissiveCC.w = 0.0f; // terrain matte
    vkCmdPushConstants(cmd, plGbuf_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &shPc);
    bindAndDrawMesh(cmd, world.terrainMesh);
    shPc.uEmissiveCC.w = 0.34f; // damp asphalt tire ruts / wet ford
    vkCmdPushConstants(cmd, plGbuf_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &shPc);
    bindAndDrawMesh(cmd, world.roadMesh);
    shPc.uEmissiveCC.w = 0.0f;
    vkCmdPushConstants(cmd, plGbuf_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &shPc);
    bindAndDrawMesh(cmd, world.concMesh);
    shPc.uEmissiveCC.w = 0.48f; // steel W-beam guardrail
    vkCmdPushConstants(cmd, plGbuf_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &shPc);
    bindAndDrawMesh(cmd, world.railMesh);
    recordDrawCar(cmd, plGbuf_, cm, customCar, fit, car, rs, rs.paintIdx, matCar, true);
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

    // ---- PASS 3b: HALF-RES PLANAR WATER REFLECTION (lake + river ford!) ----
    if (needPlanar) {
        beginRp(rpRefl_, fbRefl_, reflW_, reflH_, {tod.fogColor, 1.0f}, true, true);
        recordDrawWorld(cmd, dsUboRefl_, vk.frameIdx, world, forest, cm, customCar, fit, car, rs, traffic, matCar, false, true, false);
        vkCmdEndRenderPass(cmd);
    }

    // ---- PASS 4: MAIN FORWARD HDR OPAQUE SCENE (with RT shadows/reflections/AO when active!) ----
    beginRp(rpHdrClear_, fbHdr_, W_, H_, {tod.fogColor, 1.0f}, true, true);
    recordDrawWorld(cmd, dsUboMain_, vk.frameIdx, world, forest, cm, customCar, fit, car, rs, traffic, matCar, false, false, rtActive);
    vkCmdEndRenderPass(cmd);

    // ---- PASS 4b: HALF-RES SCREEN-SPACE REFLECTIONS (SSR) ----
    if (rs.ssrOn) {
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

    // ---- PASS 5: COMPOSITE CLOUDS + VOLFOG + SSR + TRANSLUCENT LAKE & RIVER FORD + FX ----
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

    if (rs.ssrOn && !rtActive) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeSsrComp_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 0, 1, &dsUboMain_, 0, nullptr);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 1, 1, &dsSsrComp_, 0, nullptr);
        vkCmdDraw(cmd, 3, 1, 0, 0);
    }

    // Translucent Alpine Lake & Shallow Flowing River Ford (reveals submerged road markings + caustics + car wake ripples!)
    {
        bool waterRt = rtActive && pipeWaterMainRt_;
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
            bool isWater = (sp.kind == 1);
            Vec4 col = isWater ? Vec4{0.84f, 0.95f, 1.0f, lifeT * 0.34f} : Vec4{0.90f, 0.91f, 0.92f, lifeT * 0.36f};
            DrawPush pc{Mat4::fromPosYawPitchRoll(sp.x, sp.y, sp.z, bYaw, 0, 0, sp.size, sp.size, sp.size),
                        col, {0,0,0,0}, {0,0,0,0}, {0,0,isWater ? 5 : 1,0}};
            vkCmdPushConstants(cmd, plFx_, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof(DrawPush), &pc);
            bindAndDrawMesh(cmd, cm.smokeQuad);
        }
    }
    vkCmdEndRenderPass(cmd);

    // ---- PASS 6: HDR BLOOM -> ACES TONEMAP -> VULKAN SDF UI ----
    beginRp(rpPost_, fbBright_, bW_, bH_, {0,0,0,1}, true, false);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeBright_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 0, 1, &dsUboMain_, 0, nullptr);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost1_, 1, 1, &dsBright_, 0, nullptr);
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

    beginRp(vk.presentRenderPass, vk.swapFramebuffers[swapImgIdx], vk.swapExtent.width, vk.swapExtent.height, {0,0,0,1}, true, false);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeComp_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost2_, 0, 1, &dsUboMain_, 0, nullptr);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, plPost2_, 1, 1, &dsComp_, 0, nullptr);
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
    dp(pipeBright_); dp(pipeGauss_); dp(pipeComp_); dp(pipeUI_);

    auto dpl = [&](VkPipelineLayout& l) { if (l) { vkDestroyPipelineLayout(vk.device, l, nullptr); l = VK_NULL_HANDLE; } };
    dpl(plPbr_); dpl(plInst_); dpl(plPbrRt_); dpl(plInstRt_);
    dpl(plShadow_); dpl(plGbuf_); dpl(plFx_);
    dpl(plPost1_); dpl(plPost2_); dpl(plPost3_); dpl(plUI_);

    auto ddl = [&](VkDescriptorSetLayout& l) { if (l) { vkDestroyDescriptorSetLayout(vk.device, l, nullptr); l = VK_NULL_HANDLE; } };
    ddl(dslUbo_); ddl(dslPbrTex_); ddl(dslInstTex_); ddl(dslPost1_); ddl(dslPost2_); ddl(dslPost3_);

    auto drp = [&](VkRenderPass& r) { if (r) { vkDestroyRenderPass(vk.device, r, nullptr); r = VK_NULL_HANDLE; } };
    drp(rpShadow_); drp(rpGbuf_); drp(rpPost_); drp(rpHdrClear_); drp(rpHdrLoad_); drp(rpRefl_); drp(rpCube_);
}

} // namespace apex
