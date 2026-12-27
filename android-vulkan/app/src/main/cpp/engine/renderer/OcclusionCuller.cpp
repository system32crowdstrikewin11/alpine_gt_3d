#include "OcclusionCuller.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace apex {

static inline Vec4 mulMat4Vec4(const Mat4& m, const Vec3& p) {
    return {
        m.m[0]*p.x + m.m[4]*p.y + m.m[8]*p.z  + m.m[12],
        m.m[1]*p.x + m.m[5]*p.y + m.m[9]*p.z  + m.m[13],
        m.m[2]*p.x + m.m[6]*p.y + m.m[10]*p.z + m.m[14],
        m.m[3]*p.x + m.m[7]*p.y + m.m[11]*p.z + m.m[15]
    };
}

void OcclusionCuller::cacheWorld(const TrackData& track, const std::vector<WorldBoxProxy>& extraProxies) {
    const int G = kTerrainGrid;
    const float half = kTerrainSpan * 0.5f;
    for (int gz = 0; gz <= G; ++gz) {
        float vz = ((float)gz / G) * kTerrainSpan - half;
        for (int gx = 0; gx <= G; ++gx) {
            float vx = ((float)gx / G) * kTerrainSpan - half;
            // Conservative downward offset so coarse terrain grid cells never hide road crests or peaks.
            float h = track.getTerrainHeight(vx, vz) - 5.5f;
            terrHeights_[gz * (G + 1) + gx] = h;
        }
    }

    boxOccluders_.clear();
    boxOccluders_.reserve(extraProxies.size());
    for (const auto& ep : extraProxies) {
        // Skip glowing billboards/signs (kind == 6) and small low curbs/props.
        if (ep.kind >= 5.5f || ep.ext.y < 5.0f || (ep.ext.x < 2.2f && ep.ext.z < 2.2f)) continue;
        boxOccluders_.push_back({ep.center, ep.ext, ep.fwd});
    }
    cached_ = true;
}

void OcclusionCuller::beginManualFrame(const Mat4& vp) {
    vp_ = vp;
    for (int i = 0; i < kW * kH; ++i) zBuf_[i] = 1.0f;
    occludersRasterized_ = 0;
}

void OcclusionCuller::rasterizeScreenQuadConservative(const Vec4 clip[4]) {
    float minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f;
    float maxZ = 0.0f;
    for (int i = 0; i < 4; ++i) {
        if (clip[i].w <= 0.35f) return; // Skip clipped/near quads conservatively
        float invW = 1.0f / clip[i].w;
        float ndcX = clip[i].x * invW;
        float ndcY = clip[i].y * invW;
        float ndcZ = clip[i].z * invW;
        if (ndcZ < 0.0f || ndcZ >= 1.0f) return;
        float sx = (ndcX * 0.5f + 0.5f) * (float)kW;
        float sy = (ndcY * 0.5f + 0.5f) * (float)kH;
        minX = std::min(minX, sx); maxX = std::max(maxX, sx);
        minY = std::min(minY, sy); maxY = std::max(maxY, sy);
        maxZ = std::max(maxZ, ndcZ); // Store farthest depth of quad so nothing partially in front gets culled!
    }
    if (maxX <= 0.0f || minX >= (float)kW || maxY <= 0.0f || minY >= (float)kH) return;

    // Require at least ~1.5 pixels wide/tall so tiny slivers do not write depth.
    if ((maxX - minX) < 1.5f || (maxY - minY) < 1.5f) return;

    // Compute exact convex quad edge equations (with positive/negative orientation support)
    // and only fill pixels whose centers lie strictly inside the projected quad!
    float px[4], py[4];
    for (int i = 0; i < 4; ++i) {
        float invW = 1.0f / clip[i].w;
        px[i] = (clip[i].x * invW * 0.5f + 0.5f) * (float)kW;
        py[i] = (clip[i].y * invW * 0.5f + 0.5f) * (float)kH;
    }
    float area2 = (px[1] - px[0]) * (py[2] - py[0]) - (py[1] - py[0]) * (px[2] - px[0]);
    if (std::fabs(area2) < 1.0f) return;
    float sgn = area2 > 0.0f ? 1.0f : -1.0f;

    int x0 = std::max(0, (int)std::floor(minX) + 1);
    int x1 = std::min(kW - 1, (int)std::ceil(maxX) - 1);
    int y0 = std::max(0, (int)std::floor(minY) + 1);
    int y1 = std::min(kH - 1, (int)std::ceil(maxY) - 1);
    if (x0 > x1 || y0 > y1) return;

    // Inner shrink margin of 0.35 px avoids false edge occlusion.
    bool wrote = false;
    for (int y = y0; y <= y1; ++y) {
        float cy = (float)y + 0.5f;
        for (int x = x0; x <= x1; ++x) {
            float cx = (float)x + 0.5f;
            bool inside = true;
            for (int e = 0; e < 4; ++e) {
                int n = (e + 1) & 3;
                float ex = px[n] - px[e], ey = py[n] - py[e];
                float cross = (ex * (cy - py[e]) - ey * (cx - px[e])) * sgn;
                if (cross < 0.35f * std::hypot(ex, ey)) { inside = false; break; }
            }
            if (inside && maxZ < zBuf_[y * kW + x]) {
                zBuf_[y * kW + x] = maxZ;
                wrote = true;
            }
        }
    }
    if (wrote) occludersRasterized_++;
}

void OcclusionCuller::rasterizeBoxOccluder(const Vec3& center, const Vec3& ext, const Vec3& fwdIn, float shrink) {
    Vec3 fwd = fwdIn.len() > 1e-4f ? fwdIn.normalized() : Vec3{0, 0, 1};
    Vec3 up{0, 1, 0};
    Vec3 right = Vec3::cross(up, fwd).normalized();
    if (right.len() < 1e-4f) right = {1, 0, 0};
    Vec3 e = ext * shrink;
    Vec3 corners[8];
    int k = 0;
    for (float sx : {-1.0f, 1.0f})
        for (float sy : {-1.0f, 1.0f})
            for (float sz : {-1.0f, 1.0f})
                corners[k++] = center + right * (sx * e.x) + up * (sy * e.y) + fwd * (sz * e.z);
    static const int kFaces[6][4] = {
        {0, 1, 3, 2}, {4, 6, 7, 5}, // -X, +X
        {0, 4, 5, 1}, {2, 3, 7, 6}, // -Y, +Y
        {0, 2, 6, 4}, {1, 5, 7, 3}  // -Z, +Z
    };
    Vec4 clip[4];
    for (int f = 0; f < 6; ++f) {
        for (int i = 0; i < 4; ++i) clip[i] = mulMat4Vec4(vp_, corners[kFaces[f][i]]);
        rasterizeScreenQuadConservative(clip);
    }
}

void OcclusionCuller::buildFrame(const Mat4& vp, const Vec3& camPos) {
    vp_ = vp;
    for (int i = 0; i < kW * kH; ++i) zBuf_[i] = 1.0f;
    occludersRasterized_ = 0;
    if (!cached_) return;

    // 1) Rasterize nearby tall opaque city/airport boxes first (strongest occluders near horizon!)
    for (const auto& bo : boxOccluders_) {
        float dx = bo.center.x - camPos.x, dz = bo.center.z - camPos.z;
        if (dx * dx + dz * dz > 580.0f * 580.0f) continue;
        rasterizeBoxOccluder(bo.center, bo.ext, bo.fwd, 0.88f);
    }

    // 2) Rasterize conservative vertical ridge walls from cached 32x32 terrain heightfield
    const int G = kTerrainGrid;
    const float half = kTerrainSpan * 0.5f;
    const float cell = kTerrainSpan / (float)G;
    Vec4 clip[4];
    for (int gz = 0; gz < G; ++gz) {
        float vz0 = gz * cell - half;
        float vz1 = vz0 + cell;
        for (int gx = 0; gx < G; ++gx) {
            float vx0 = gx * cell - half;
            float vx1 = vx0 + cell;
            float cx = (vx0 + vx1) * 0.5f, cz = (vz0 + vz1) * 0.5f;
            float d2 = (cx - camPos.x) * (cx - camPos.x) + (cz - camPos.z) * (cz - camPos.z);
            if (d2 < 35.0f * 35.0f || d2 > 680.0f * 680.0f) continue;

            float h00 = terrHeights_[gz * (G + 1) + gx];
            float h10 = terrHeights_[gz * (G + 1) + gx + 1];
            float h01 = terrHeights_[(gz + 1) * (G + 1) + gx];
            float h11 = terrHeights_[(gz + 1) * (G + 1) + gx + 1];
            float hMin = std::min({h00, h10, h01, h11});
            float hMax = std::max({h00, h10, h01, h11});
            // Only rasterize pronounced hills/ridges taller than camera height - 4m
            if (hMin < camPos.y - 24.0f && hMax < camPos.y + 4.0f) continue;

            // Vertical conservative cross-wall anchored below cell min height up to conservative ridge crest
            float top = std::min({h00, h10, h01, h11}) + (hMax - hMin) * 0.35f;
            float base = top - 55.0f;
            if (top < -6.0f) continue;

            // Project X-wall & Z-wall across the cell center so ridges block behind them from every angle
            clip[0] = mulMat4Vec4(vp_, {vx0, base, cz});
            clip[1] = mulMat4Vec4(vp_, {vx1, base, cz});
            clip[2] = mulMat4Vec4(vp_, {vx1, top,  cz});
            clip[3] = mulMat4Vec4(vp_, {vx0, top,  cz});
            rasterizeScreenQuadConservative(clip);

            clip[0] = mulMat4Vec4(vp_, {cx, base, vz0});
            clip[1] = mulMat4Vec4(vp_, {cx, base, vz1});
            clip[2] = mulMat4Vec4(vp_, {cx, top,  vz1});
            clip[3] = mulMat4Vec4(vp_, {cx, top,  vz0});
            rasterizeScreenQuadConservative(clip);
        }
    }
}

bool OcclusionCuller::isAABBVisible(const Vec3& bmin, const Vec3& bmax, const Vec3& camPos, float pad) const {
    if (occludersRasterized_ == 0) return true;
    // Never occlusion-cull boxes within close range of camera
    Vec3 cp{clampf(camPos.x, bmin.x - pad, bmax.x + pad),
            clampf(camPos.y, bmin.y - pad, bmax.y + pad),
            clampf(camPos.z, bmin.z - pad, bmax.z + pad)};
    if ((cp - camPos).len() < 55.0f) return true;

    Vec3 mn{bmin.x - pad, bmin.y - pad, bmin.z - pad};
    Vec3 mx{bmax.x + pad, bmax.y + pad, bmax.z + pad};
    float minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f;
    float minZ = 1.0f;
    for (int c = 0; c < 8; ++c) {
        Vec3 p{(c & 1) ? mx.x : mn.x, (c & 2) ? mx.y : mn.y, (c & 4) ? mx.z : mn.z};
        Vec4 clip = mulMat4Vec4(vp_, p);
        if (clip.w <= 0.35f) return true; // Straddles near plane -> always keep!
        float invW = 1.0f / clip.w;
        float nx = clip.x * invW, ny = clip.y * invW, nz = clip.z * invW;
        if (nx < -1.0f || nx > 1.0f || ny < -1.0f || ny > 1.0f || nz < 0.0f) return true;
        float sx = (nx * 0.5f + 0.5f) * (float)kW;
        float sy = (ny * 0.5f + 0.5f) * (float)kH;
        minX = std::min(minX, sx); maxX = std::max(maxX, sx);
        minY = std::min(minY, sy); maxY = std::max(maxY, sy);
        minZ = std::min(minZ, nz);
    }
    int x0 = std::clamp((int)std::floor(minX), 0, kW - 1);
    int x1 = std::clamp((int)std::ceil(maxX),  0, kW - 1);
    int y0 = std::clamp((int)std::floor(minY), 0, kH - 1);
    int y1 = std::clamp((int)std::ceil(maxY),  0, kH - 1);
    const float testZ = minZ - 0.0025f; // Conservative depth bias prevents popping
    for (int y = y0; y <= y1; ++y) {
        const int row = y * kW;
        for (int x = x0; x <= x1; ++x) {
            if (testZ <= zBuf_[row + x]) return true;
        }
    }
    return false;
}

} // namespace apex
