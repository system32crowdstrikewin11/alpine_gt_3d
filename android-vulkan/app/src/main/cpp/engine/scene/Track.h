#pragma once
#include "../vk/VkContext.h"
#include <vector>
#include <string>
#include <memory>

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

inline Vec2 riverCurrentDir(float x) {
    // River flows toward the Alpine Lake (-X direction) along the meandering channel
    float dzdx = std::cos((x - 160.0f) * 0.0085f) * 0.357f - std::sin(x * 0.017f) * 0.306f;
    float invL = 1.0f / std::max(std::hypot(-1.0f, -dzdx), 1e-4f);
    return {-invL, -dzdx * invL};
}

inline float riverWaveHeight(float x, float z, float t) {
    return kLakeY + 0.018f * std::sin(x * 0.24f + t * 3.8f) * std::cos(z * 0.18f - t * 2.1f)
                  + 0.010f * std::sin((x - z * 0.6f) * 0.55f + t * 6.4f);
}

struct TrackSample {
    Vec3 pos, tan, right, up;
    float s = 0, frac = 0, curv = 0;
    bool isBridge = false;
    bool isRiverBridge = false;
    bool isRiverFord = false;
    bool isAnyBridge = false;
    bool isTunnel = false;
    bool isJungle = false;
    bool isAirport = false;
    bool isCity = false;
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

struct SubRouteHit {
    bool valid = false;
    float dist = 1e9f;
    float y = 0.0f;
    float halfW = 5.6f;
    bool isDirt = false;
};
struct SubRouteNetwork;

struct TrackData {
    std::vector<TrackSample> samples;
    float totalLen = 1.0f;

    TrackQuery queryNearest(float x, float z) const;
    TrackQuery queryTrackInterpolated(float x, float z) const;
    TrackSample sampleAtS(float s) const;
    std::shared_ptr<SubRouteNetwork> subRoutes;
    float getTerrainHeightBase(float x, float z, const TrackQuery* nearestPre = nullptr) const;
    float getTerrainHeight(float x, float z, const TrackQuery* nearestPre = nullptr) const;
    SubRouteHit querySubRoute(float x, float z) const;
    bool isNearSubRoute(float x, float z, float extraMargin = 3.0f) const;
    const char* getLandmarkName(float frac) const;
};

struct ShowcaseSpot {
    const char* name;
    float sPos;
};
constexpr int kShowcaseCount = 8;
extern const ShowcaseSpot kShowcaseSpots[kShowcaseCount];

struct TerrainChunk {
    GpuMesh mesh;
    Vec3 aabbMin, aabbMax;
};

struct WorldBoxProxy {
    Vec3 center, ext, fwd, col;
    float rough = 0.2f, metal = 0.7f, kind = 4.0f; // 4=glass, 5=chrome/concrete, 6=glow
};

constexpr float kTerrainSpan = 2360.0f;

struct RailSegRange {
    uint32_t segIdx = 0;
    uint32_t sideIdx = 0; // 0 = left (-1), 1 = right (+1)
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
};

struct WorldMeshes {
    GpuMesh terrainMesh; // full unified mesh for RT BLAS
    TerrainChunk terrainChunks[16]; // 4x4 frustum-culled chunks for fast raster passes!
    GpuImage terrainHeightTex; // 256x256 RGBA32F (height, nx, nz, roadMask) for pure world-space CS-RT!
    GpuMesh roadMesh;
    GpuMesh jungleRoadMesh;    // Muddy off-road jungle rally trail overlay
    GpuMesh airportRunwayMesh; // Airport concrete runway + taxiway deck
    GpuMesh concMesh;
    GpuMesh railMesh;
    std::vector<RailSegRange> railRanges;
    std::vector<uint32_t> railAllIndices;
    GpuMesh lampPostMesh;
    GpuMesh lampBulbMesh;
    GpuMesh showcaseChromeMesh;
    GpuMesh showcaseGlassMesh;
    GpuMesh showcaseGlowMesh;
    GpuMesh cityFacadeMesh;    // Glass-curtain skyscrapers (cityAlb/cityNrm/cityRgh)
    GpuMesh cityPlazaMesh;     // Skyscraper plinths, sidewalks, skybridge, airport terminal masonry, hangars, airliners
    GpuMesh cityBillboardMesh; // Animated LED video billboards & vertical neon blade signs (matMode 7)
    GpuMesh airportApronMesh;  // Flat painted airport apron & runway 09/27 slab beside road
    GpuMesh lakeMesh;
    GpuMesh riverMesh;
    GpuMesh gateMesh;
    GpuMesh propsMesh; // Real 3D buildings (house_1, stone_atelier, russian_apt)
    GpuMesh trainTrackMesh, trainLocoMesh, trainCoachMesh, trainGlowMesh;
    GpuMesh subRoadsMesh, subDirtMesh;
    std::vector<WorldBoxProxy> extraProxies; // City towers, Airport terminal/hangar/airliners for CS-RT!
    std::vector<Checkpoint> checkpoints;

    void releaseCpuData();
    void destroy(VkContext& vk);
};

TrackData buildTrackData();
struct PlatformIO;
WorldMeshes buildWorldMeshes(VkContext& vk, const TrackData& track, const PlatformIO* io = nullptr);

} // namespace apex
