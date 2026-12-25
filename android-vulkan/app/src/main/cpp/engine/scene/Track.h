#pragma once
#include "../vk/VkContext.h"
#include <vector>
#include <string>

namespace apex {

constexpr int kTrackN = 520;
constexpr float kRoadHalfW = 9.0f;
constexpr float kLakeY = 0.0f;
constexpr float kLakeCX = -135.0f;
constexpr float kLakeCZ = 365.0f;
constexpr float kLakeRX = 250.0f;
constexpr float kLakeRZ = 195.0f;
constexpr float kRiverXMin = 110.0f;
constexpr float kRiverXMax = 760.0f;
constexpr float kRiverHalfW = 14.0f;

inline float riverCenterZ(float x) {
    return 338.0f + std::sin((x - 160.0f) * 0.0085f) * 42.0f + std::cos(x * 0.017f) * 18.0f;
}

struct TrackSample {
    Vec3 pos, tan, right, up;
    float s = 0, frac = 0, curv = 0;
    bool isBridge = false;
    bool isRiverBridge = false;
    bool isRiverFord = false;
    bool isAnyBridge = false;
    bool isTunnel = false;
};

struct TrackQuery {
    int idx = 0;
    float dist = 0;
    TrackSample sample;
};

struct Checkpoint {
    Vec3 pos;
    float yaw = 0;
};

struct TrackData {
    std::vector<TrackSample> samples;
    float totalLen = 1.0f;

    TrackQuery queryNearest(float x, float z) const;
    TrackQuery queryTrackInterpolated(float x, float z) const;
    TrackSample sampleAtS(float s) const;
    float getTerrainHeight(float x, float z, const TrackQuery* nearestPre = nullptr) const;
    const char* getLandmarkName(float frac) const;
};

struct WorldMeshes {
    GpuMesh terrainMesh;
    GpuMesh roadMesh;
    GpuMesh concMesh;
    GpuMesh railMesh;
    GpuMesh lampPostMesh;
    GpuMesh lampBulbMesh;
    GpuMesh lakeMesh;
    GpuMesh riverMesh;
    GpuMesh gateMesh;
    std::vector<Checkpoint> checkpoints;

    void destroy(VkContext& vk);
};

TrackData buildTrackData();
WorldMeshes buildWorldMeshes(VkContext& vk, const TrackData& track);

} // namespace apex
