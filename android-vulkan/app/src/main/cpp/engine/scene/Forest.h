#pragma once
#include "Track.h"
#include "../vk/VkContext.h"
#include <vector>

namespace apex {

struct ForestMeshes {
    GpuInstancedMesh pineTrunk;
    GpuInstancedMesh pineCrown;
    GpuInstancedMesh broadTrunk;
    GpuInstancedMesh broadCrown;
    GpuInstancedMesh shrub;
    GpuInstancedMesh boulder;
    GpuInstancedMesh grass;

    std::vector<InstanceData> pineInsts;
    std::vector<InstanceData> broadInsts;
    std::vector<InstanceData> boulderInsts;
    std::vector<InstanceData> grassScratch;
    int lastGX = 1000000000, lastGZ = 1000000000;
    double lastGrassMs = -1e9;

    void invalidateGrass() { lastGX = 1000000000; lastGZ = 1000000000; lastGrassMs = -1e9; }
    void updateGrassRing(VkContext& vk, const TrackData& track, float cx, float cz, int quality, double nowMs, bool force = false);
    void destroy(VkContext& vk);
};

ForestMeshes buildForestAndProps(VkContext& vk, const TrackData& track);

} // namespace apex
