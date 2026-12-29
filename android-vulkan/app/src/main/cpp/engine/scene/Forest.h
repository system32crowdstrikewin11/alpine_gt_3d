#pragma once
#include "Track.h"
#include "../vk/VkContext.h"
#include <vector>

namespace apex {

struct ForestChunk {
    uint32_t first = 0;
    uint32_t count = 0;
    Vec3 aabbMin, aabbMax;
    Vec3 center;
};

struct ForestMeshes {
    GpuInstancedMesh pineTrunk;
    GpuInstancedMesh pineCrown;
    GpuInstancedMesh broadTrunk;
    GpuInstancedMesh broadCrown;
    GpuInstancedMesh palmTrunk;
    GpuInstancedMesh palmCrown;
    GpuInstancedMesh shrub;
    GpuInstancedMesh boulder;
    GpuInstancedMesh grass;

    // Low-poly LOD1 meshes sharing the same static chunked instance buffers!
    GpuMesh pineTrunkLod1;
    GpuMesh pineCrownLod1;
    GpuMesh broadTrunkLod1;
    GpuMesh broadCrownLod1;
    GpuMesh palmTrunkLod1;
    GpuMesh palmCrownLod1;
    GpuMesh boulderLod1;

    // Far LOD2 cross-card impostors (4 tris / 8 verts) for >340m pines & broadleaves!
    GpuMesh pineLod2;
    GpuMesh broadLod2;

    std::vector<ForestChunk> pineChunks;
    std::vector<ForestChunk> broadChunks;
    std::vector<ForestChunk> palmChunks;
    std::vector<ForestChunk> shrubChunks;
    std::vector<ForestChunk> boulderChunks;

    std::vector<InstanceData> pineInsts;
    std::vector<InstanceData> broadInsts;
    std::vector<InstanceData> palmInsts;
    std::vector<InstanceData> boulderInsts;
    std::vector<InstanceData> grassScratch;
    int lastGX = 1000000000, lastGZ = 1000000000;
    double lastGrassMs = -1e9;

    void invalidateGrass() { lastGX = 1000000000; lastGZ = 1000000000; lastGrassMs = -1e9; }
    void updateGrassRing(VkContext& vk, const TrackData& track, float cx, float cz, int quality, double nowMs, bool force = false);
    void releaseCpuData();
    void destroy(VkContext& vk);
};

struct PlatformIO;
ForestMeshes buildForestAndProps(VkContext& vk, const TrackData& track, const PlatformIO* io = nullptr);

} // namespace apex
