#include "RtContext.h"
#include "../assets/ProceduralTextures.h"
#include <cstring>
#include <algorithm>
#include <cmath>

namespace apex {

static VkTransformMatrixKHR mat4ToVkTransform(const Mat4& m) {
    VkTransformMatrixKHR t{};
    // Column-major Mat4 -> row-major 3x4 affine matrix
    t.matrix[0][0] = m.m[0];  t.matrix[0][1] = m.m[4];  t.matrix[0][2] = m.m[8];  t.matrix[0][3] = m.m[12];
    t.matrix[1][0] = m.m[1];  t.matrix[1][1] = m.m[5];  t.matrix[1][2] = m.m[9];  t.matrix[1][3] = m.m[13];
    t.matrix[2][0] = m.m[2];  t.matrix[2][1] = m.m[6];  t.matrix[2][2] = m.m[10]; t.matrix[2][3] = m.m[14];
    return t;
}

static VkDeviceAddress alignUp(VkDeviceAddress v, VkDeviceAddress a) {
    return (v + a - 1) & ~(a - 1);
}

bool RtContext::buildBlas(VkContext& vk, const GpuMesh& mesh, BlasObj& out,
                          std::vector<Vec4>& allVerts, std::vector<uint32_t>& allIdx) {
    if (!mesh.indexed || mesh.indexCount < 3 || !mesh.vb.deviceAddress || !mesh.ib.deviceAddress) return false;

    // Pack CPU mesh vertices/indices into unified std430 SSBOs for true barycentric RT shading!
    out.vertOff = (uint32_t)(allVerts.size() / 3);
    out.idxOff = (uint32_t)allIdx.size();
    if (!mesh.cpuData.verts.empty() && !mesh.cpuData.indices.empty()) {
        allVerts.reserve(allVerts.size() + mesh.cpuData.verts.size() * 3);
        for (const auto& v : mesh.cpuData.verts) {
            allVerts.push_back({v.px, v.py, v.pz, v.u});
            allVerts.push_back({v.nx, v.ny, v.nz, v.v});
            allVerts.push_back({v.r,  v.g,  v.b,  0.0f});
        }
        allIdx.insert(allIdx.end(), mesh.cpuData.indices.begin(), mesh.cpuData.indices.end());
    }

    uint32_t primCount = mesh.indexCount / 3;

    VkAccelerationStructureGeometryTrianglesDataKHR tri{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR};
    tri.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    tri.vertexData.deviceAddress = mesh.vb.deviceAddress;
    tri.vertexStride = sizeof(QuantVertex);
    tri.maxVertex = mesh.vertexCount > 0 ? (mesh.vertexCount - 1) : 0;
    tri.indexType = VK_INDEX_TYPE_UINT32;
    tri.indexData.deviceAddress = mesh.ib.deviceAddress;

    VkAccelerationStructureGeometryKHR geom{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    geom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    geom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    geom.geometry.triangles = tri;

    VkAccelerationStructureBuildGeometryInfoKHR bgi{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    bgi.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    bgi.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    bgi.geometryCount = 1;
    bgi.pGeometries = &geom;

    VkAccelerationStructureBuildSizesInfoKHR bsi{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    fnGetSizes_(vk.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bgi, &primCount, &bsi);

    out.buf = vk.createBuffer(
        bsi.accelerationStructureSize,
        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false);
    if (!out.buf.buffer) return false;

    VkAccelerationStructureCreateInfoKHR asci{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
    asci.buffer = out.buf.buffer;
    asci.size = bsi.accelerationStructureSize;
    asci.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    if (fnCreateAs_(vk.device, &asci, nullptr, &out.handle) != VK_SUCCESS) {
        vk.destroyBuffer(out.buf);
        return false;
    }

    VkDeviceSize align = vk.asScratchAlign;
    GpuBuffer scratch = vk.createBuffer(
        bsi.buildScratchSize + align,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false);
    if (!scratch.buffer || !scratch.deviceAddress) {
        vk.destroyBuffer(scratch);
        destroyBlas(vk, out);
        return false;
    }

    bgi.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    bgi.dstAccelerationStructure = out.handle;
    bgi.scratchData.deviceAddress = alignUp(scratch.deviceAddress, align);

    VkAccelerationStructureBuildRangeInfoKHR range{primCount, 0, 0, 0};
    const VkAccelerationStructureBuildRangeInfoKHR* pRange = &range;

    VkCommandBuffer cmd = vk.beginOneShot();
    fnCmdBuildAs_(cmd, 1, &bgi, &pRange);
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    mb.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
    vkCmdPipelineBarrier(cmd,
        VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
        VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        0, 1, &mb, 0, nullptr, 0, nullptr);
    vk.endOneShot(cmd);
    vk.destroyBuffer(scratch);

    VkAccelerationStructureDeviceAddressInfoKHR dai{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
    dai.accelerationStructure = out.handle;
    out.address = fnGetAsAddr_(vk.device, &dai);
    return out.address != 0;
}

void RtContext::destroyBlas(VkContext& vk, BlasObj& b) {
    if (b.handle && fnDestroyAs_) { fnDestroyAs_(vk.device, b.handle, nullptr); b.handle = VK_NULL_HANDLE; }
    vk.destroyBuffer(b.buf);
    b.address = 0;
    b.vertOff = b.idxOff = 0;
}

bool RtContext::init(VkContext& vk,
                     const WorldMeshes& world,
                     const ForestMeshes& forest,
                     const CarMeshes& carMeshes,
                     const JetMeshes& jetMeshes,
                     const TextureSet& tex) {
    if (!vk.rtSupported) return false;
    fnCreateAs_   = reinterpret_cast<PFN_vkCreateAccelerationStructureKHR>(vkGetDeviceProcAddr(vk.device, "vkCreateAccelerationStructureKHR"));
    fnDestroyAs_  = reinterpret_cast<PFN_vkDestroyAccelerationStructureKHR>(vkGetDeviceProcAddr(vk.device, "vkDestroyAccelerationStructureKHR"));
    fnGetSizes_   = reinterpret_cast<PFN_vkGetAccelerationStructureBuildSizesKHR>(vkGetDeviceProcAddr(vk.device, "vkGetAccelerationStructureBuildSizesKHR"));
    fnCmdBuildAs_ = reinterpret_cast<PFN_vkCmdBuildAccelerationStructuresKHR>(vkGetDeviceProcAddr(vk.device, "vkCmdBuildAccelerationStructuresKHR"));
    fnGetAsAddr_  = reinterpret_cast<PFN_vkGetAccelerationStructureDeviceAddressKHR>(vkGetDeviceProcAddr(vk.device, "vkGetAccelerationStructureDeviceAddressKHR"));
    if (!fnCreateAs_ || !fnDestroyAs_ || !fnGetSizes_ || !fnCmdBuildAs_ || !fnGetAsAddr_) {
        APEX_LOGW("RT function pointers missing; disabling hardware ray query.");
        return false;
    }

    std::vector<Vec4> allVerts;
    std::vector<uint32_t> allIdx;
    allVerts.reserve(130000 * 3);
    allIdx.reserve(260000);

    // Build static & prototype BLASes + pack real attributes into SSBOs for true barycentric RT/PT shading!
    bool ok = buildBlas(vk, world.terrainMesh, blasTerrain_, allVerts, allIdx) &&
              buildBlas(vk, world.roadMesh, blasRoad_, allVerts, allIdx) &&
              buildBlas(vk, world.concMesh, blasConc_, allVerts, allIdx) &&
              buildBlas(vk, world.railMesh, blasRail_, allVerts, allIdx) &&
              buildBlas(vk, world.lampPostMesh, blasLamp_, allVerts, allIdx) &&
              buildBlas(vk, world.showcaseChromeMesh, blasShowcaseChrome_, allVerts, allIdx) &&
              buildBlas(vk, world.showcaseGlassMesh, blasShowcaseGlass_, allVerts, allIdx) &&
              buildBlas(vk, carMeshes.body, blasCarBody_, allVerts, allIdx) &&
              buildBlas(vk, carMeshes.trim, blasCarTrim_, allVerts, allIdx) &&
              buildBlas(vk, carMeshes.glass, blasCarGlass_, allVerts, allIdx) &&
              buildBlas(vk, carMeshes.tfBody, blasTraffic_, allVerts, allIdx) &&
              buildBlas(vk, forest.pineTrunk.base, blasPineTrunk_, allVerts, allIdx) &&
              buildBlas(vk, forest.pineCrown.base, blasPineCrown_, allVerts, allIdx) &&
              buildBlas(vk, forest.broadCrown.base, blasBroadCrown_, allVerts, allIdx) &&
              buildBlas(vk, forest.boulder.base, blasBoulder_, allVerts, allIdx);
    // Optional district, palm, on-foot driver & fighter jet BLASes (fixes ghost character reflections!)
    if (world.cityFacadeMesh.indexCount >= 3) buildBlas(vk, world.cityFacadeMesh, blasCityFacade_, allVerts, allIdx);
    if (world.cityPlazaMesh.indexCount >= 3)  buildBlas(vk, world.cityPlazaMesh, blasCityPlaza_, allVerts, allIdx);
    if (world.jungleRoadMesh.indexCount >= 3) buildBlas(vk, world.jungleRoadMesh, blasJungleRoad_, allVerts, allIdx);
    if (world.airportRunwayMesh.indexCount >= 3) buildBlas(vk, world.airportRunwayMesh, blasAirportRunway_, allVerts, allIdx);
    if (forest.palmCrown.base.indexCount >= 3) buildBlas(vk, forest.palmCrown.base, blasPalmCrown_, allVerts, allIdx);
    if (carMeshes.driverBody.indexCount >= 3)   buildBlas(vk, carMeshes.driverBody, blasDriverBody_, allVerts, allIdx);
    if (carMeshes.driverHelmet.indexCount >= 3) buildBlas(vk, carMeshes.driverHelmet, blasDriverHelmet_, allVerts, allIdx);
    if (carMeshes.driverVisor.indexCount >= 3)  buildBlas(vk, carMeshes.driverVisor, blasDriverVisor_, allVerts, allIdx);
    if (carMeshes.driverLimb.indexCount >= 3)   buildBlas(vk, carMeshes.driverLimb, blasDriverLimb_, allVerts, allIdx);
    if (carMeshes.hasCitlali) {
        if (carMeshes.citlaliBody.indexCount >= 3) buildBlas(vk, carMeshes.citlaliBody, blasCitlaliBody_, allVerts, allIdx);
        if (carMeshes.citlaliHair.indexCount >= 3) buildBlas(vk, carMeshes.citlaliHair, blasCitlaliHair_, allVerts, allIdx);
        if (carMeshes.citlaliFace.indexCount >= 3) buildBlas(vk, carMeshes.citlaliFace, blasCitlaliFace_, allVerts, allIdx);
    }
    if (jetMeshes.body.indexCount >= 3)         buildBlas(vk, jetMeshes.body, blasJetBody_, allVerts, allIdx);
    if (jetMeshes.canopy.indexCount >= 3)       buildBlas(vk, jetMeshes.canopy, blasJetCanopy_, allVerts, allIdx);
    if (!ok) {
        APEX_LOGW("One or more BLAS builds failed; disabling RT.");
        destroy(vk);
        return false;
    }

    // Upload unified device-local vertex & index SSBOs once
    {
        VkDeviceSize vSz = std::max<VkDeviceSize>(16, allVerts.size() * sizeof(Vec4));
        VkDeviceSize iSz = std::max<VkDeviceSize>(16, allIdx.size() * sizeof(uint32_t));
        GpuBuffer vSt = vk.createBuffer(vSz, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
        GpuBuffer iSt = vk.createBuffer(iSz, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
        if (!allVerts.empty()) std::memcpy(vSt.mapped, allVerts.data(), allVerts.size() * sizeof(Vec4));
        if (!allIdx.empty()) std::memcpy(iSt.mapped, allIdx.data(), allIdx.size() * sizeof(uint32_t));
        vertsBuf_ = vk.createBuffer(vSz, VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false);
        idxBuf_ = vk.createBuffer(iSz, VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false);
        VkCommandBuffer cmd = vk.beginOneShot();
        VkBufferCopy vc{0, 0, vSz}, ic{0, 0, iSz};
        vkCmdCopyBuffer(cmd, vSt.buffer, vertsBuf_.buffer, 1, &vc);
        vkCmdCopyBuffer(cmd, iSt.buffer, idxBuf_.buffer, 1, &ic);
        vk.endOneShot(cmd);
        vk.destroyBuffer(vSt);
        vk.destroyBuffer(iSt);
        APEX_LOGI("Packed RT geometry SSBOs: %zu verts (%.2f MB), %zu indices (%.2f MB)",
                  allVerts.size() / 3, (double)vSz / (1024.0 * 1024.0),
                  allIdx.size(), (double)iSz / (1024.0 * 1024.0));
    }

    // Create TLAS + Instance Buffer + Scratch Buffer per frame-in-flight
    maxInstances_ = 416;
    instScratch_.reserve(maxInstances_);
    matScratch_.resize(maxInstances_);

    VkAccelerationStructureGeometryInstancesDataKHR instData{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR};
    VkAccelerationStructureGeometryKHR tGeom{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    tGeom.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    tGeom.geometry.instances = instData;
    VkAccelerationStructureBuildGeometryInfoKHR tBgi{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    tBgi.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    tBgi.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR;
    tBgi.geometryCount = 1;
    tBgi.pGeometries = &tGeom;
    VkAccelerationStructureBuildSizesInfoKHR tSizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    fnGetSizes_(vk.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &tBgi, &maxInstances_, &tSizes);

    for (int i = 0; i < VkContext::kMaxFramesInFlight; ++i) {
        matBuf_[i] = vk.createBuffer(
            sizeof(RtMaterialEntry) * maxInstances_,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
    }

    VkShaderStageFlags rtStages = VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
    VkDescriptorSetLayoutBinding bindings[11]{};
    bindings[0] = {0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1, rtStages, nullptr};
    bindings[1] = {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, rtStages, nullptr};
    bindings[2] = {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, rtStages, nullptr};
    bindings[3] = {3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, rtStages, nullptr};
    for (uint32_t b = 4; b <= 10; ++b) {
        bindings[b] = {b, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    }
    VkDescriptorSetLayoutCreateInfo dslci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dslci.bindingCount = 11; dslci.pBindings = bindings;
    if (vkCreateDescriptorSetLayout(vk.device, &dslci, nullptr, &dslRt_) != VK_SUCCESS) {
        destroy(vk); return false;
    }

    VkImageView texViews[7] = {
        tex.roadAlb.view, tex.concrete.view, tex.guardrail.view,
        tex.terrain.view, tex.rock.view, tex.bark.view, tex.noise256.view
    };

    VkDeviceSize align = vk.asScratchAlign;
    for (int i = 0; i < VkContext::kMaxFramesInFlight; ++i) {
        instBuf_[i] = vk.createBuffer(
            sizeof(VkAccelerationStructureInstanceKHR) * maxInstances_,
            VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
        tlasBuf_[i] = vk.createBuffer(
            tSizes.accelerationStructureSize,
            VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false);
        scratchBuf_[i] = vk.createBuffer(
            tSizes.buildScratchSize + align,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false);

        VkAccelerationStructureCreateInfoKHR asci{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
        asci.buffer = tlasBuf_[i].buffer;
        asci.size = tSizes.accelerationStructureSize;
        asci.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
        if (fnCreateAs_(vk.device, &asci, nullptr, &tlas_[i]) != VK_SUCCESS) {
            destroy(vk); return false;
        }

        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = vk.descPool; ai.descriptorSetCount = 1; ai.pSetLayouts = &dslRt_;
        vkAllocateDescriptorSets(vk.device, &ai, &dsRt_[i]);

        VkWriteDescriptorSetAccelerationStructureKHR asWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
        asWrite.accelerationStructureCount = 1;
        asWrite.pAccelerationStructures = &tlas_[i];
        VkDescriptorBufferInfo matBi{matBuf_[i].buffer, 0, sizeof(RtMaterialEntry) * maxInstances_};
        VkDescriptorBufferInfo vBi{vertsBuf_.buffer, 0, vertsBuf_.size};
        VkDescriptorBufferInfo iBi{idxBuf_.buffer, 0, idxBuf_.size};
        VkDescriptorImageInfo imgInfos[7]{};
        for (int k = 0; k < 7; ++k) {
            imgInfos[k] = {vk.sampLinearRepeat, texViews[k], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        }

        VkWriteDescriptorSet writes[11]{};
        writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].pNext = &asWrite;
        writes[0].dstSet = dsRt_[i]; writes[0].dstBinding = 0; writes[0].descriptorCount = 1;
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;

        writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[1].dstSet = dsRt_[i]; writes[1].dstBinding = 1; writes[1].descriptorCount = 1;
        writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; writes[1].pBufferInfo = &matBi;

        writes[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[2].dstSet = dsRt_[i]; writes[2].dstBinding = 2; writes[2].descriptorCount = 1;
        writes[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; writes[2].pBufferInfo = &vBi;

        writes[3].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[3].dstSet = dsRt_[i]; writes[3].dstBinding = 3; writes[3].descriptorCount = 1;
        writes[3].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; writes[3].pBufferInfo = &iBi;

        for (int k = 0; k < 7; ++k) {
            writes[4 + k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[4 + k].dstSet = dsRt_[i]; writes[4 + k].dstBinding = (uint32_t)(4 + k);
            writes[4 + k].descriptorCount = 1;
            writes[4 + k].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[4 + k].pImageInfo = &imgInfos[k];
        }
        vkUpdateDescriptorSets(vk.device, 11, writes, 0, nullptr);
    }

    ready_ = true;
    APEX_LOGI("Hardware VK_KHR_ray_query RT initialized (15 BLASes, textured barycentric SSBO, TLAS cap=%u, scratchAlign=%u)",
              maxInstances_, (uint32_t)align);
    return true;
}

void RtContext::updateTextures(VkContext& vk, const TextureSet& tex) {
    if (!ready_) return;
    VkImageView texViews[7] = {
        tex.roadAlb.view, tex.concrete.view, tex.guardrail.view,
        tex.terrain.view, tex.rock.view, tex.bark.view, tex.noise256.view
    };
    for (int i = 0; i < VkContext::kMaxFramesInFlight; ++i) {
        if (!dsRt_[i]) continue;
        VkDescriptorImageInfo imgInfos[7]{};
        VkWriteDescriptorSet writes[7]{};
        for (int k = 0; k < 7; ++k) {
            imgInfos[k] = {vk.sampLinearRepeat, texViews[k], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            writes[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[k].dstSet = dsRt_[i];
            writes[k].dstBinding = (uint32_t)(4 + k);
            writes[k].descriptorCount = 1;
            writes[k].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[k].pImageInfo = &imgInfos[k];
        }
        vkUpdateDescriptorSets(vk.device, 7, writes, 0, nullptr);
    }
}

bool RtContext::initProxyBuffer(VkContext& vk, const TrackData& track, const WorldMeshes& world) {
    if (proxyBuf_.buffer) return true;
    proxyScratch_.resize(kMaxProxyObjs);
    proxyBuf_ = vk.createBuffer(
        sizeof(RtProxyObj) * kMaxProxyObjs,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
    if (!proxyBuf_.buffer || !proxyBuf_.mapped) return false;
    std::memset(proxyBuf_.mapped, 0, sizeof(RtProxyObj) * kMaxProxyObjs);

    // Pre-build static architectural Mirror Plaza / Rock Gallery / Glass Overlook / City / Airport OBB proxies for CS-RT!
    staticShowcaseProxies_.clear();
    auto addP = [&](Vec3 pos, float rad, Vec3 ext, float kind, Vec3 col, float rough, Vec3 fwd, float metal) {
        staticShowcaseProxies_.push_back({{pos.x, pos.y, pos.z, rad}, {ext.x, ext.y, ext.z, kind}, {col.x, col.y, col.z, rough}, {fwd.x, fwd.y, fwd.z, metal}});
    };
    for (const auto& ep : world.extraProxies) {
        float r = std::max({ep.ext.x, ep.ext.y, ep.ext.z});
        addP(ep.center, r, ep.ext, ep.kind, ep.col, ep.rough, ep.fwd, ep.metal);
    }
    const auto& S = track.samples;
    for (int i = 0; i < kTrackN; ++i) {
        const auto& a = S[i];
        // Mirror Plaza mirror-glass walls + chrome arches
        if (a.frac >= 0.058f && a.frac <= 0.116f && (i % 6 == 0)) {
            for (float side : {-1.0f, 1.0f}) {
                Vec3 wallC = a.pos + a.right * (side * (kRoadHalfW + 2.35f)) + Vec3{0, 3.1f, 0};
                addP(wallC, 12.0f, {0.20f, 3.0f, 11.0f}, 4.0f, {0.10f, 0.16f, 0.24f}, 0.04f, a.tan, 0.85f);
            }
            Vec3 spanC = a.pos + Vec3{0, 8.15f, 0};
            addP(spanC, 12.0f, {kRoadHalfW + 2.3f, 0.45f, 0.65f}, 5.0f, {0.94f, 0.96f, 1.0f}, 0.06f, a.tan, 0.98f);
        }
        // Rock Gallery ceiling glow ribs
        if (a.isTunnel && (i % 7 == 0)) {
            Vec3 roofC = a.pos + Vec3{0, 6.2f, 0};
            addP(roofC, 12.0f, {kRoadHalfW + 0.5f, 0.25f, 0.35f}, 6.0f, {1.0f, 0.82f, 0.48f}, 0.10f, a.tan, 0.0f);
        }
        // Glass Overlook panoramic glass panels
        if (a.frac >= 0.808f && a.frac <= 0.878f && (i % 8 == 0)) {
            for (float side : {-1.0f, 1.0f}) {
                Vec3 pan = a.pos + a.right * (side * (kRoadHalfW + 0.95f)) + Vec3{0, 1.45f, 0};
                addP(pan, 12.0f, {0.12f, 0.95f, 12.0f}, 4.0f, {0.14f, 0.22f, 0.30f}, 0.04f, a.tan, 0.85f);
            }
        }
    }
    return true;
}

static void pickNearestIndices(const std::vector<InstanceData>& arr, float cx, float cz, float maxDist, size_t maxCount, std::vector<uint32_t>& outIdx) {
    outIdx.clear();
    if (arr.empty() || maxCount == 0) return;
    float maxD2 = maxDist * maxDist;
    std::vector<std::pair<float, uint32_t>> cand;
    cand.reserve(256);
    for (uint32_t i = 0; i < (uint32_t)arr.size(); ++i) {
        float dx = arr[i].x - cx, dz = arr[i].z - cz;
        float d2 = dx * dx + dz * dz;
        if (d2 <= maxD2) cand.push_back({d2, i});
    }
    if (cand.size() > maxCount) {
        std::nth_element(cand.begin(), cand.begin() + maxCount, cand.end());
        cand.resize(maxCount);
    }
    outIdx.reserve(cand.size());
    for (const auto& p : cand) outIdx.push_back(p.second);
}

void RtContext::updateProxyScene(const CarState& car, int paintIdx,
                                 const std::vector<TrafficCar>& traffic,
                                 const ForestMeshes& forest,
                                 const PlayerState* player,
                                 const JetState* jet) {
    if (!proxyBuf_.mapped) return;
    proxyCount_ = 0;
    auto pushProxy = [&](Vec3 pos, float rad, Vec3 ext, float kind, Vec3 col, float rough, Vec3 fwd, float metal) {
        if (proxyCount_ >= kMaxProxyObjs) return;
        proxyScratch_[proxyCount_++] = {
            {pos.x, pos.y, pos.z, rad},
            {ext.x, ext.y, ext.z, kind},
            {col.x, col.y, col.z, rough},
            {fwd.x, fwd.y, fwd.z, metal}
        };
    };

    // 0: Player car OBB proxy (world-space reflections in water, traffic, guardrails, Mirror Plaza!)
    const auto& paint = kCarPaints[std::clamp(paintIdx, 0, 5)];
    Vec3 carFwd{std::sin(car.yaw), 0.0f, std::cos(car.yaw)};
    pushProxy({car.x, car.y + 0.65f, car.z}, 2.7f, {1.05f, 0.62f, 2.30f}, 1.0f, paint.base, paint.rough, carFwd, paint.metal);

    // On-Foot Driver Avatar proxies (fixes ghost character in CS-RT & VXGI!)
    if (player && player->active) {
        Vec3 pf{std::sin(player->yaw), 0.0f, std::cos(player->yaw)};
        float bob = player->moving ? std::fabs(std::sin(player->walkPhase)) * 0.05f : 0.0f;
        // Citlali-colored CS-RT silhouette proxies (violet dress, pink-purple hair, warm skin)
        pushProxy({player->x, player->y + 0.55f + bob, player->z}, 0.48f, {0.24f, 0.48f, 0.20f}, 7.0f, {0.22f, 0.18f, 0.48f}, 0.58f, pf, 0.05f);
        pushProxy({player->x, player->y + 1.12f + bob, player->z}, 0.35f, {0.20f, 0.26f, 0.16f}, 7.0f, {0.82f, 0.46f, 0.70f}, 0.48f, pf, 0.05f);
        pushProxy({player->x, player->y + 1.46f + bob, player->z}, 0.17f, {0.17f, 0.17f, 0.17f}, 3.0f, {0.92f, 0.56f, 0.78f}, 0.38f, pf, 0.04f);
    }

    // Fighter Jet proxy (fuselage + swept wing slab)
    if (jet && jet->spawned) {
        Vec3 jf{std::sin(jet->yaw), 0.0f, std::cos(jet->yaw)};
        pushProxy({jet->x, jet->y + 1.85f, jet->z}, 7.6f, {1.85f, 0.95f, 7.2f}, 1.0f, {0.50f, 0.54f, 0.60f}, 0.26f, jf, 0.68f);
        pushProxy({jet->x - jf.x * 1.4f, jet->y + 1.78f, jet->z - jf.z * 1.4f}, 5.5f, {5.4f, 0.22f, 2.2f}, 1.0f, {0.48f, 0.52f, 0.58f}, 0.28f, jf, 0.65f);
    }

    // 1..12: AI traffic car OBB proxies
    for (const auto& tc : traffic) {
        if (std::hypot(tc.pos.x - car.x, tc.pos.z - car.z) > 220.0f) continue;
        Vec3 tf{std::sin(tc.yaw), 0.0f, std::cos(tc.yaw)};
        pushProxy({tc.pos.x, tc.pos.y + 0.72f, tc.pos.z}, 2.6f, {0.96f, 0.68f, 2.15f}, 1.0f, tc.color, 0.24f, tf, 0.65f);
    }

    // Nearest architectural Showcase Glass / Chrome / LED / City Billboard proxies (for CS-RT + VXGI!)
    for (const auto& sp : staticShowcaseProxies_) {
        if (proxyCount_ >= 72) break;
        float dx = sp.posRad.x - car.x, dz = sp.posRad.z - car.z;
        if (dx * dx + dz * dz < 165.0f * 165.0f) {
            proxyScratch_[proxyCount_++] = sp;
        }
    }

    // Nearest pines (cones), broadleaf crowns (spheres), and boulders (spheres)
    std::vector<uint32_t> tmp;
    pickNearestIndices(forest.pineInsts, car.x, car.z, 135.0f, 44, tmp);
    for (uint32_t i : tmp) {
        const auto& d = forest.pineInsts[i];
        float h = 11.5f * d.scale;
        pushProxy({d.x, d.y + 1.8f * d.scale, d.z}, 3.1f * d.scale, {3.1f * d.scale, h, 0.0f}, 2.0f, {0.06f, 0.16f, 0.055f}, 0.88f, {0,1,0}, 0.0f);
    }
    pickNearestIndices(forest.broadInsts, car.x, car.z, 130.0f, 24, tmp);
    for (uint32_t i : tmp) {
        const auto& d = forest.broadInsts[i];
        float r = 3.2f * d.scale;
        pushProxy({d.x, d.y + 5.2f * d.scale, d.z}, r, {r, r, r}, 3.0f, {0.20f, 0.34f, 0.10f}, 0.86f, {0,1,0}, 0.0f);
    }
    pickNearestIndices(forest.boulderInsts, car.x, car.z, 105.0f, 16, tmp);
    for (uint32_t i : tmp) {
        const auto& d = forest.boulderInsts[i];
        float r = 1.65f * d.scale;
        pushProxy({d.x, d.y + 0.65f * d.scale, d.z}, r, {r, r, r}, 3.0f, {0.46f, 0.44f, 0.41f}, 0.78f, {0,1,0}, 0.0f);
    }
    for (uint32_t k = proxyCount_; k < kMaxProxyObjs; ++k) {
        proxyScratch_[k].extKind.w = 0.0f;
    }
    std::memcpy(proxyBuf_.mapped, proxyScratch_.data(), sizeof(RtProxyObj) * kMaxProxyObjs);
}

void RtContext::updateTLAS(VkCommandBuffer cmd, VkContext& vk, uint32_t frameIdx,
                           const CarState& car, const Mat4& matCar, int paintIdx,
                           const std::vector<TrafficCar>& traffic,
                           const ForestMeshes& forest, int quality,
                           const PlayerState* player,
                           const JetState* jet) {
    if (!ready_) return;
    tlasFrame_++;
    uint32_t fi = frameIdx % VkContext::kMaxFramesInFlight;
    instScratch_.clear();

    auto pushInst = [&](const BlasObj& b, const Mat4& m, Vec3 col, float kind, float rough, float metal, float matFlags = 0.0f, uint32_t texId = 0, uint32_t mask = 0xFF) {
        if (!b.address || instScratch_.size() >= maxInstances_) return;
        uint32_t id = (uint32_t)instScratch_.size();
        VkAccelerationStructureInstanceKHR inst{};
        inst.transform = mat4ToVkTransform(m);
        inst.instanceCustomIndex = id;
        inst.mask = mask;
        inst.instanceShaderBindingTableRecordOffset = 0;
        inst.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
        inst.accelerationStructureReference = b.address;
        instScratch_.push_back(inst);
        matScratch_[id] = {{col.x, col.y, col.z, kind}, {rough, metal, 0.0f, matFlags}, b.vertOff, b.idxOff, texId, 0};
    };

    Mat4 idM = Mat4::identity();
    pushInst(blasTerrain_,        idM, {0.22f, 0.34f, 0.14f}, 1.0f, 0.90f, 0.0f, 0.0f, 3);
    pushInst(blasRoad_,           idM, {0.95f, 0.95f, 0.95f}, 0.0f, 0.72f, 0.0f, 0.0f, 0);
    pushInst(blasConc_,           idM, {0.95f, 0.95f, 0.95f}, 2.0f, 0.85f, 0.0f, 0.0f, 1);
    pushInst(blasRail_,           idM, {0.95f, 0.96f, 0.98f}, 3.0f, 0.28f, 0.80f, 0.0f, 2);
    pushInst(blasLamp_,           idM, {0.42f, 0.44f, 0.48f}, 3.0f, 0.38f, 0.65f, 0.0f, 2);
    pushInst(blasShowcaseChrome_, idM, {0.94f, 0.96f, 1.0f},  3.0f, 0.04f, 0.98f, 1.0f, 2); // mirror 2nd bounce!
    pushInst(blasShowcaseGlass_,  idM, {0.72f, 0.84f, 0.94f}, 3.0f, 0.03f, 0.95f, 2.0f, 2); // architectural glass 2nd bounce!
    if (blasCityFacade_.address)    pushInst(blasCityFacade_,    idM, {0.92f, 0.95f, 1.0f},  8.0f, 0.14f, 0.82f, 0.0f, 1);
    if (blasCityPlaza_.address)     pushInst(blasCityPlaza_,     idM, {0.82f, 0.84f, 0.86f}, 2.0f, 0.72f, 0.10f, 0.0f, 1);
    if (blasJungleRoad_.address)    pushInst(blasJungleRoad_,    idM, {0.58f, 0.44f, 0.30f}, 0.0f, 0.82f, 0.0f,  0.0f, 0);
    if (blasAirportRunway_.address) pushInst(blasAirportRunway_, idM, {0.78f, 0.80f, 0.84f}, 0.0f, 0.74f, 0.0f,  0.0f, 0);

    // Player car in TLAS (mask 0x02 so water/road/traffic/plaza reflect the car while self-rays can skip self!)
    const auto& paint = kCarPaints[std::clamp(paintIdx, 0, 5)];
    pushInst(blasCarBody_,  matCar, paint.base,            6.0f, paint.rough, paint.metal, 4.0f, 0, 0x02);
    pushInst(blasCarTrim_,  matCar, {0.12f, 0.12f, 0.14f}, 6.0f, 0.45f,       0.25f,       0.0f, 0, 0x02);
    pushInst(blasCarGlass_, matCar, {0.03f, 0.05f, 0.09f}, 6.0f, 0.03f,       0.45f,       3.0f, 0, 0x02);

    // Real Citlali Character in HW-RT & PT TLAS (replaces blocky robot in Mirror Plaza & puddle reflections!)
    if (player && player->active) {
        float bob = player->moving ? std::fabs(std::sin(player->walkPhase)) * 0.045f : 0.0f;
        Mat4 root = Mat4::fromPosYawPitchRoll(player->x, player->y + bob, player->z, player->yaw, 0.0f, 0.0f);
        if (blasCitlaliBody_.address) {
            pushInst(blasCitlaliBody_, root, {1.0f, 1.0f, 1.0f}, 9.0f, 0.52f, 0.06f, 7.0f, 0, 0xFF);
            if (blasCitlaliHair_.address) pushInst(blasCitlaliHair_, root, {1.0f, 1.0f, 1.0f}, 9.0f, 0.42f, 0.05f, 7.0f, 0, 0xFF);
            if (blasCitlaliFace_.address) pushInst(blasCitlaliFace_, root, {1.0f, 1.0f, 1.0f}, 9.0f, 0.58f, 0.02f, 7.0f, 0, 0xFF);
        } else if (blasDriverBody_.address) {
            float swing = player->moving ? std::sin(player->walkPhase) * (player->sprinting ? 0.62f : 0.42f) : 0.0f;
            pushInst(blasDriverBody_,   Mat4::mul(root, Mat4::fromPosYawPitchRoll(0.0f, 0.78f, 0.0f, 0, 0, 0)), {0.95f, 0.96f, 0.98f}, 9.0f, 0.56f, 0.08f, 0.0f, 0, 0xFF);
            pushInst(blasDriverHelmet_, Mat4::mul(root, Mat4::fromPosYawPitchRoll(0.0f, 1.54f, 0.0f, 0, 0, 0)), {0.96f, 0.97f, 1.00f}, 9.0f, 0.14f, 0.25f, 0.0f, 0, 0xFF);
            pushInst(blasDriverVisor_,  Mat4::mul(root, Mat4::fromPosYawPitchRoll(0.0f, 1.54f, 0.0f, 0, 0, 0)), {0.08f, 0.18f, 0.34f}, 9.0f, 0.05f, 0.92f, 3.0f, 0, 0xFF);
            pushInst(blasDriverLimb_,   Mat4::mul(root, Mat4::fromPosYawPitchRoll(-0.11f, 0.78f, 0.0f, 0,  swing, 0)), {0.16f, 0.18f, 0.22f}, 9.0f, 0.65f, 0.05f, 0.0f, 0, 0xFF);
            pushInst(blasDriverLimb_,   Mat4::mul(root, Mat4::fromPosYawPitchRoll( 0.11f, 0.78f, 0.0f, 0, -swing, 0)), {0.16f, 0.18f, 0.22f}, 9.0f, 0.65f, 0.05f, 0.0f, 0, 0xFF);
        }
    }

    // Stealth Fighter Jet in TLAS (reflected in glass terminals, water, skyscrapers & GT clearcoat!)
    if (jet && jet->spawned && blasJetBody_.address) {
        Mat4 mJet = Mat4::fromPosYawPitchRoll(jet->x, jet->y, jet->z, jet->yaw, -jet->pitch, -jet->roll);
        pushInst(blasJetBody_,   mJet, {0.50f, 0.54f, 0.60f}, 9.0f, 0.26f, 0.68f, 0.0f, 0, 0xFF);
        pushInst(blasJetCanopy_, mJet, {0.82f, 0.62f, 0.20f}, 9.0f, 0.04f, 0.94f, 3.0f, 0, 0xFF);
    }

    // Nearby AI traffic cars update every frame
    for (const auto& tc : traffic) {
        if (std::hypot(tc.pos.x - car.x, tc.pos.z - car.z) > 250.0f) continue;
        Mat4 mt = Mat4::fromPosYawPitchRoll(tc.pos.x, tc.pos.y, tc.pos.z, tc.yaw, -tc.pitch, 0.0f, 0.95f, 0.98f, 0.95f);
        pushInst(blasTraffic_, mt, tc.color, 7.0f, 0.24f, 0.65f, 4.0f, 0, 0xFF);
    }

    float focusX = (jet && jet->active) ? jet->x : ((player && player->active) ? player->x : car.x);
    float focusY = (jet && jet->active) ? jet->y : ((player && player->active) ? player->y : car.y);
    float focusZ = (jet && jet->active) ? jet->z : ((player && player->active) ? player->z : car.z);
    float moved = std::hypot(focusX - lastSortPos_.x, focusZ - lastSortPos_.z);
    if (moved > 4.5f || (tlasFrame_ & 3u) == 1u) {
        lastSortPos_ = {focusX, focusY, focusZ};
        uint32_t pineCap  = quality >= 2 ? 128u : (quality == 1 ? 82u : 46u);
        uint32_t broadCap = quality >= 2 ? 60u  : (quality == 1 ? 38u : 18u);
        uint32_t palmCap  = quality >= 2 ? 44u  : (quality == 1 ? 30u : 16u);
        uint32_t bldCap   = quality >= 2 ? 44u  : (quality == 1 ? 26u : 14u);
        float maxD = quality >= 2 ? 175.0f : (quality == 1 ? 140.0f : 105.0f);
        pickNearestIndices(forest.pineInsts, focusX, focusZ, maxD, pineCap, cachedPineIdx_);
        pickNearestIndices(forest.broadInsts, focusX, focusZ, maxD * 0.95f, broadCap, cachedBroadIdx_);
        pickNearestIndices(forest.palmInsts, focusX, focusZ, maxD * 0.95f, palmCap, cachedPalmIdx_);
        pickNearestIndices(forest.boulderInsts, focusX, focusZ, maxD * 0.78f, bldCap, cachedBouldIdx_);
    }

    auto emitCached = [&](const std::vector<InstanceData>& arr, const std::vector<uint32_t>& idxs, const BlasObj& blas, Vec3 col, float kind, float flags, uint32_t texId) {
        if (!blas.address) return;
        for (uint32_t idx : idxs) {
            if (idx >= arr.size() || instScratch_.size() >= maxInstances_) break;
            const auto& d = arr[idx];
            Mat4 mm = Mat4::fromPosYawPitchRoll(d.x, d.y, d.z, -d.yaw, 0.0f, 0.0f, d.scale, d.scale, d.scale);
            pushInst(blas, mm, col, kind, 0.88f, 0.0f, flags, texId, 0xFF);
        }
    };
    emitCached(forest.pineInsts, cachedPineIdx_, blasPineCrown_, {1.0f, 1.0f, 1.0f}, 4.0f, 0.0f, 3);
    size_t trunkN = std::min<size_t>(cachedPineIdx_.size(), quality >= 2 ? 64 : (quality == 1 ? 40 : 20));
    for (size_t k = 0; k < trunkN && instScratch_.size() < maxInstances_; ++k) {
        const auto& d = forest.pineInsts[cachedPineIdx_[k]];
        Mat4 mm = Mat4::fromPosYawPitchRoll(d.x, d.y, d.z, -d.yaw, 0.0f, 0.0f, d.scale, d.scale, d.scale);
        pushInst(blasPineTrunk_, mm, {0.95f, 0.92f, 0.88f}, 5.0f, 0.88f, 0.0f, 6.0f, 5, 0xFF);
    }
    emitCached(forest.broadInsts, cachedBroadIdx_, blasBroadCrown_, {1.0f, 1.0f, 1.0f}, 4.0f, 0.0f, 3);
    emitCached(forest.palmInsts, cachedPalmIdx_, blasPalmCrown_, {1.0f, 1.0f, 1.0f}, 4.0f, 0.0f, 3);
    emitCached(forest.boulderInsts, cachedBouldIdx_, blasBoulder_, {1.0f, 1.0f, 1.0f}, 5.0f, 5.0f, 4);

    uint32_t instCount = (uint32_t)instScratch_.size();
    std::memcpy(instBuf_[fi].mapped, instScratch_.data(), sizeof(VkAccelerationStructureInstanceKHR) * instCount);
    std::memcpy(matBuf_[fi].mapped, matScratch_.data(), sizeof(RtMaterialEntry) * instCount);

    VkAccelerationStructureGeometryInstancesDataKHR instData{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR};
    instData.arrayOfPointers = VK_FALSE;
    instData.data.deviceAddress = instBuf_[fi].deviceAddress;

    VkAccelerationStructureGeometryKHR tGeom{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    tGeom.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    tGeom.geometry.instances = instData;

    VkAccelerationStructureBuildGeometryInfoKHR tBgi{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    tBgi.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    tBgi.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR;
    tBgi.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    tBgi.dstAccelerationStructure = tlas_[fi];
    tBgi.geometryCount = 1;
    tBgi.pGeometries = &tGeom;
    tBgi.scratchData.deviceAddress = alignUp(scratchBuf_[fi].deviceAddress, vk.asScratchAlign);

    VkAccelerationStructureBuildRangeInfoKHR range{instCount, 0, 0, 0};
    const VkAccelerationStructureBuildRangeInfoKHR* pRange = &range;

    fnCmdBuildAs_(cmd, 1, &tBgi, &pRange);

    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    mb.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
    vkCmdPipelineBarrier(cmd,
        VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        0, 1, &mb, 0, nullptr, 0, nullptr);
}

void RtContext::destroy(VkContext& vk) {
    if (vk.device) vkDeviceWaitIdle(vk.device);
    for (int i = 0; i < VkContext::kMaxFramesInFlight; ++i) {
        if (tlas_[i] && fnDestroyAs_) { fnDestroyAs_(vk.device, tlas_[i], nullptr); tlas_[i] = VK_NULL_HANDLE; }
        vk.destroyBuffer(tlasBuf_[i]);
        vk.destroyBuffer(instBuf_[i]);
        vk.destroyBuffer(scratchBuf_[i]);
    }
    for (int i = 0; i < VkContext::kMaxFramesInFlight; ++i) vk.destroyBuffer(matBuf_[i]);
    vk.destroyBuffer(vertsBuf_);
    vk.destroyBuffer(idxBuf_);
    vk.destroyBuffer(proxyBuf_);
    if (dslRt_) { vkDestroyDescriptorSetLayout(vk.device, dslRt_, nullptr); dslRt_ = VK_NULL_HANDLE; }
    destroyBlas(vk, blasTerrain_); destroyBlas(vk, blasRoad_);
    destroyBlas(vk, blasConc_);    destroyBlas(vk, blasRail_); destroyBlas(vk, blasLamp_);
    destroyBlas(vk, blasShowcaseChrome_); destroyBlas(vk, blasShowcaseGlass_);
    destroyBlas(vk, blasCityFacade_); destroyBlas(vk, blasCityPlaza_);
    destroyBlas(vk, blasJungleRoad_); destroyBlas(vk, blasAirportRunway_);
    destroyBlas(vk, blasCarBody_); destroyBlas(vk, blasCarTrim_); destroyBlas(vk, blasCarGlass_);
    destroyBlas(vk, blasDriverBody_); destroyBlas(vk, blasDriverHelmet_);
    destroyBlas(vk, blasDriverVisor_); destroyBlas(vk, blasDriverLimb_);
    destroyBlas(vk, blasCitlaliBody_); destroyBlas(vk, blasCitlaliHair_); destroyBlas(vk, blasCitlaliFace_);
    destroyBlas(vk, blasJetBody_); destroyBlas(vk, blasJetCanopy_);
    destroyBlas(vk, blasTraffic_);
    destroyBlas(vk, blasPineTrunk_); destroyBlas(vk, blasPineCrown_);
    destroyBlas(vk, blasBroadCrown_); destroyBlas(vk, blasPalmCrown_); destroyBlas(vk, blasBoulder_);
    ready_ = false;
}

} // namespace apex
