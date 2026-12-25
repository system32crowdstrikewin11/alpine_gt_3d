#pragma once
#include "VkContext.h"
#include "../scene/Track.h"
#include "../scene/Forest.h"
#include "../scene/VehicleMeshes.h"
#include "../physics/VehiclePhysics.h"
#include <vector>

namespace apex {

struct BlasObj {
    VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
    GpuBuffer buf;
    VkDeviceAddress address = 0;
};

struct alignas(16) RtMaterialEntry {
    Vec4 baseKind;   // rgb = albedo tint, w = kind (0 road, 1 terrain, 2 conc, 3 rail, 4 foliage, 5 rock/bark, 6 player car, 7 traffic)
    Vec4 roughMetal; // x = rough, y = metal, z = emissive, w = 0
};

class RtContext {
public:
    bool init(VkContext& vk,
              const WorldMeshes& world,
              const ForestMeshes& forest,
              const CarMeshes& carMeshes);
    void destroy(VkContext& vk);

    void updateTLAS(VkCommandBuffer cmd, VkContext& vk, uint32_t frameIdx,
                    const CarState& car, const Mat4& matCar, int paintIdx,
                    const std::vector<TrafficCar>& traffic,
                    const ForestMeshes& forest);

    bool ready() const { return ready_; }
    VkDescriptorSetLayout dsl() const { return dslRt_; }
    VkDescriptorSet descriptorSet(uint32_t frameIdx) const { return dsRt_[frameIdx % VkContext::kMaxFramesInFlight]; }

private:
    bool buildBlas(VkContext& vk, const GpuMesh& mesh, BlasObj& out);
    void destroyBlas(VkContext& vk, BlasObj& b);

    bool ready_ = false;
    uint32_t maxInstances_ = 512;

    PFN_vkCreateAccelerationStructureKHR fnCreateAs_ = nullptr;
    PFN_vkDestroyAccelerationStructureKHR fnDestroyAs_ = nullptr;
    PFN_vkGetAccelerationStructureBuildSizesKHR fnGetSizes_ = nullptr;
    PFN_vkCmdBuildAccelerationStructuresKHR fnCmdBuildAs_ = nullptr;
    PFN_vkGetAccelerationStructureDeviceAddressKHR fnGetAsAddr_ = nullptr;

    BlasObj blasTerrain_, blasRoad_, blasConc_, blasRail_, blasLamp_;
    BlasObj blasCarBody_, blasCarTrim_, blasCarGlass_;
    BlasObj blasTraffic_;
    BlasObj blasPineTrunk_, blasPineCrown_, blasBroadCrown_, blasBoulder_;

    GpuBuffer matBuf_;
    VkDescriptorSetLayout dslRt_ = VK_NULL_HANDLE;
    VkDescriptorSet dsRt_[VkContext::kMaxFramesInFlight]{};

    VkAccelerationStructureKHR tlas_[VkContext::kMaxFramesInFlight]{};
    GpuBuffer tlasBuf_[VkContext::kMaxFramesInFlight]{};
    GpuBuffer instBuf_[VkContext::kMaxFramesInFlight]{};
    GpuBuffer scratchBuf_[VkContext::kMaxFramesInFlight]{};
    std::vector<VkAccelerationStructureInstanceKHR> instScratch_;
    std::vector<RtMaterialEntry> matScratch_;
};

} // namespace apex
