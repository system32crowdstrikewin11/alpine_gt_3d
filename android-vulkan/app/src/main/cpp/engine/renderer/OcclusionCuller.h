#pragma once
#include "../math/Math.h"
#include "../scene/Track.h"
#include <vector>
#include <cstdint>

namespace apex {

// Conservative 64x36 CPU software depth buffer for zero-stall, zero-pop occlusion culling.
// Rasterizes pre-cached terrain ridge quads (conservatively lowered) and tall solid building boxes.
class OcclusionCuller {
public:
    static constexpr int kW = 64;
    static constexpr int kH = 36;
    static constexpr int kTerrainGrid = 32;

    void cacheWorld(const TrackData& track, const std::vector<WorldBoxProxy>& extraProxies);
    void buildFrame(const Mat4& vp, const Vec3& camPos);
    bool isAABBVisible(const Vec3& bmin, const Vec3& bmax, const Vec3& camPos, float pad = 0.0f) const;

    bool ready() const { return cached_; }
    uint32_t lastOccludersRasterized() const { return occludersRasterized_; }
    // Debug/test helper: force a single solid axis-aligned box occluder for deterministic unit tests.
    void beginManualFrame(const Mat4& vp);
    void rasterizeBoxOccluder(const Vec3& center, const Vec3& ext, const Vec3& fwd, float shrink = 0.90f);

private:
    void rasterizeScreenQuadConservative(const Vec4 clip[4]);
    void rasterizeAABBAsOccluder(const Vec3& bmin, const Vec3& bmax);

    bool cached_ = false;
    Mat4 vp_{};
    float zBuf_[kW * kH]{};
    float terrHeights_[(kTerrainGrid + 1) * (kTerrainGrid + 1)]{};
    struct BoxOcc {
        Vec3 center, ext, fwd;
    };
    std::vector<BoxOcc> boxOccluders_;
    uint32_t occludersRasterized_ = 0;
};

} // namespace apex
