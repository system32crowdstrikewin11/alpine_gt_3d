#include "RtContext.h"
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

bool RtContext::buildBlas(VkContext& vk, const GpuMesh& mesh, BlasObj& out) {
    if (!mesh.indexed || mesh.indexCount < 3 || !mesh.vb.deviceAddress || !mesh.ib.deviceAddress) return false;
    uint32_t primCount = mesh.indexCount / 3;

    VkAccelerationStructureGeometryTrianglesDataKHR tri{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR};
    tri.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    tri.vertexData.deviceAddress = mesh.vb.deviceAddress;
    tri.vertexStride = sizeof(Vertex);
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
        VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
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
}

bool RtContext::init(VkContext& vk,
                     const WorldMeshes& world,
                     const ForestMeshes& forest,
                     const CarMeshes& carMeshes) {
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

    // Build static & prototype BLASes once
    bool ok = buildBlas(vk, world.terrainMesh, blasTerrain_) &&
              buildBlas(vk, world.roadMesh, blasRoad_) &&
              buildBlas(vk, world.concMesh, blasConc_) &&
              buildBlas(vk, world.railMesh, blasRail_) &&
              buildBlas(vk, world.lampPostMesh, blasLamp_) &&
              buildBlas(vk, carMeshes.body, blasCarBody_) &&
              buildBlas(vk, carMeshes.trim, blasCarTrim_) &&
              buildBlas(vk, carMeshes.glass, blasCarGlass_) &&
              buildBlas(vk, carMeshes.tfBody, blasTraffic_) &&
              buildBlas(vk, forest.pineTrunk.base, blasPineTrunk_) &&
              buildBlas(vk, forest.pineCrown.base, blasPineCrown_) &&
              buildBlas(vk, forest.broadCrown.base, blasBroadCrown_) &&
              buildBlas(vk, forest.boulder.base, blasBoulder_);
    if (!ok) {
        APEX_LOGW("One or more BLAS builds failed; disabling RT.");
        destroy(vk);
        return false;
    }

    // Create TLAS + Instance Buffer + Scratch Buffer per frame-in-flight
    maxInstances_ = 384;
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

    matBuf_ = vk.createBuffer(
        sizeof(RtMaterialEntry) * maxInstances_,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);

    VkDescriptorSetLayoutBinding bindings[2]{};
    bindings[0] = {0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    bindings[1] = {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo dslci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dslci.bindingCount = 2; dslci.pBindings = bindings;
    if (vkCreateDescriptorSetLayout(vk.device, &dslci, nullptr, &dslRt_) != VK_SUCCESS) {
        destroy(vk); return false;
    }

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
        VkDescriptorBufferInfo matBi{matBuf_.buffer, 0, sizeof(RtMaterialEntry) * maxInstances_};

        VkWriteDescriptorSet writes[2]{};
        writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].pNext = &asWrite;
        writes[0].dstSet = dsRt_[i]; writes[0].dstBinding = 0; writes[0].descriptorCount = 1;
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
        writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[1].dstSet = dsRt_[i]; writes[1].dstBinding = 1; writes[1].descriptorCount = 1;
        writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[1].pBufferInfo = &matBi;
        vkUpdateDescriptorSets(vk.device, 2, writes, 0, nullptr);
    }

    ready_ = true;
    APEX_LOGI("Hardware VK_KHR_ray_query RT initialized (13 BLASes, TLAS cap=%u, scratchAlign=%u)", maxInstances_, (uint32_t)align);
    return true;
}

void RtContext::updateTLAS(VkCommandBuffer cmd, VkContext& vk, uint32_t frameIdx,
                           const CarState& car, const Mat4& matCar, int paintIdx,
                           const std::vector<TrafficCar>& traffic,
                           const ForestMeshes& forest) {
    if (!ready_) return;
    uint32_t fi = frameIdx % VkContext::kMaxFramesInFlight;
    instScratch_.clear();

    auto pushInst = [&](const BlasObj& b, const Mat4& m, Vec3 col, float kind, float rough, float metal, uint32_t mask = 0xFF) {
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
        matScratch_[id] = {{col.x, col.y, col.z, kind}, {rough, metal, 0.0f, 0.0f}};
    };

    Mat4 idM = Mat4::identity();
    pushInst(blasTerrain_, idM, {0.22f, 0.34f, 0.14f}, 1.0f, 0.90f, 0.0f);
    pushInst(blasRoad_,    idM, {0.18f, 0.18f, 0.19f}, 0.0f, 0.78f, 0.0f);
    pushInst(blasConc_,    idM, {0.58f, 0.56f, 0.53f}, 2.0f, 0.85f, 0.0f);
    pushInst(blasRail_,    idM, {0.68f, 0.70f, 0.74f}, 3.0f, 0.35f, 0.7f);
    pushInst(blasLamp_,    idM, {0.42f, 0.44f, 0.48f}, 3.0f, 0.42f, 0.6f);

    // Player car in TLAS (mask 0x02 so water/road reflect the car while self-shadow rays can choose mask 0xFF/0xFD!)
    const auto& paint = kCarPaints[std::clamp(paintIdx, 0, 5)];
    pushInst(blasCarBody_,  matCar, paint.base,            6.0f, paint.rough, paint.metal, 0x02);
    pushInst(blasCarTrim_,  matCar, {0.12f, 0.12f, 0.14f}, 6.0f, 0.45f,       0.25f,       0x02);
    pushInst(blasCarGlass_, matCar, {0.03f, 0.05f, 0.08f}, 6.0f, 0.04f,       0.35f,       0x02);

    // All nearby AI traffic cars (cast real RT shadows & show up in car clearcoat + lake/river water reflections!)
    for (const auto& tc : traffic) {
        if (std::hypot(tc.pos.x - car.x, tc.pos.z - car.z) > 240.0f) continue;
        Mat4 mt = Mat4::fromPosYawPitchRoll(tc.pos.x, tc.pos.y, tc.pos.z, tc.yaw, -tc.pitch, 0.0f, 0.95f, 0.98f, 0.95f);
        pushInst(blasTraffic_, mt, tc.color, 7.0f, 0.24f, 0.6f);
    }

    // Nearby trees & boulders around the player car (up to TLAS cap)
    auto addNearFoliage = [&](const std::vector<InstanceData>& arr, const BlasObj& blas, Vec3 col, float kind, float maxDist, uint32_t cap) {
        uint32_t added = 0;
        float maxD2 = maxDist * maxDist;
        for (const auto& d : arr) {
            float dx = d.x - car.x, dz = d.z - car.z;
            if (dx * dx + dz * dz > maxD2) continue;
            Mat4 mm = Mat4::fromPosYawPitchRoll(d.x, d.y, d.z, -d.yaw, 0.0f, 0.0f, d.scale, d.scale, d.scale);
            pushInst(blas, mm, col, kind, 0.88f, 0.0f);
            if (++added >= cap || instScratch_.size() >= maxInstances_) break;
        }
    };
    addNearFoliage(forest.pineCrown.activeInstances ? forest.pineInsts : std::vector<InstanceData>{}, blasPineCrown_, {0.09f, 0.22f, 0.08f}, 4.0f, 165.0f, 140);
    addNearFoliage(forest.pineInsts, blasPineTrunk_, {0.28f, 0.19f, 0.12f}, 5.0f, 95.0f, 90);
    addNearFoliage(forest.broadInsts, blasBroadCrown_, {0.24f, 0.36f, 0.11f}, 4.0f, 160.0f, 65);
    addNearFoliage(forest.boulderInsts, blasBoulder_, {0.46f, 0.44f, 0.41f}, 5.0f, 130.0f, 55);

    uint32_t instCount = (uint32_t)instScratch_.size();
    std::memcpy(instBuf_[fi].mapped, instScratch_.data(), sizeof(VkAccelerationStructureInstanceKHR) * instCount);
    std::memcpy(matBuf_.mapped, matScratch_.data(), sizeof(RtMaterialEntry) * instCount);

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
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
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
    vk.destroyBuffer(matBuf_);
    if (dslRt_) { vkDestroyDescriptorSetLayout(vk.device, dslRt_, nullptr); dslRt_ = VK_NULL_HANDLE; }
    destroyBlas(vk, blasTerrain_); destroyBlas(vk, blasRoad_);
    destroyBlas(vk, blasConc_);    destroyBlas(vk, blasRail_); destroyBlas(vk, blasLamp_);
    destroyBlas(vk, blasCarBody_); destroyBlas(vk, blasCarTrim_); destroyBlas(vk, blasCarGlass_);
    destroyBlas(vk, blasTraffic_);
    destroyBlas(vk, blasPineTrunk_); destroyBlas(vk, blasPineCrown_);
    destroyBlas(vk, blasBroadCrown_); destroyBlas(vk, blasBoulder_);
    ready_ = false;
}

} // namespace apex
