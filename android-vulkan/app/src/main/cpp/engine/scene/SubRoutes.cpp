#include "SubRoutes.h"
#include <cmath>
#include <algorithm>
#include <vector>

namespace apex {

struct SubRoutePt {
    Vec3 pos;
    float s = 0.0f;
    bool pinned = false;
};

struct SubRoutePoly {
    std::vector<SubRoutePt> pts;
    float halfW = 5.6f;
    bool isDirt = false;
    bool closed = false;
};

struct SubSeg {
    float ax, az, ay;
    float bx, bz, by;
    float halfW;
    bool isDirt;
};

struct SubRouteNetwork {
    static constexpr int kGridN = 64;
    std::vector<SubRoutePoly> routes;
    std::vector<SubSeg> segs;
    std::vector<uint32_t> cells[kGridN * kGridN];

    static int clampCell(float v) {
        float u = (v + kTerrainSpan * 0.5f) / kTerrainSpan;
        return std::clamp((int)std::floor(u * kGridN), 0, kGridN - 1);
    }

    void buildGrid() {
        segs.clear();
        for (int i = 0; i < kGridN * kGridN; ++i) cells[i].clear();
        for (const auto& r : routes) {
            if (r.pts.size() < 2) continue;
            size_t n = r.pts.size();
            size_t cnt = r.closed ? n : (n - 1);
            for (size_t i = 0; i < cnt; ++i) {
                const auto& p0 = r.pts[i];
                const auto& p1 = r.pts[(i + 1) % n];
                uint32_t sid = (uint32_t)segs.size();
                segs.push_back({p0.pos.x, p0.pos.z, p0.pos.y, p1.pos.x, p1.pos.z, p1.pos.y, r.halfW, r.isDirt});
                float pad = r.halfW + 18.0f;
                int x0 = clampCell(std::min(p0.pos.x, p1.pos.x) - pad);
                int x1 = clampCell(std::max(p0.pos.x, p1.pos.x) + pad);
                int z0 = clampCell(std::min(p0.pos.z, p1.pos.z) - pad);
                int z1 = clampCell(std::max(p0.pos.z, p1.pos.z) + pad);
                for (int gz = z0; gz <= z1; ++gz) {
                    for (int gx = x0; gx <= x1; ++gx) {
                        cells[gz * kGridN + gx].push_back(sid);
                    }
                }
            }
        }
    }
};

static std::vector<Vec2> catmullResample(const std::vector<Vec2>& ctrl, bool closed, float stepM) {
    std::vector<Vec2> out;
    int n = (int)ctrl.size();
    if (n < 2) return ctrl;
    auto at = [&](int i) -> Vec2 {
        if (closed) return ctrl[(i % n + n) % n];
        return ctrl[std::clamp(i, 0, n - 1)];
    };
    int segCount = closed ? n : (n - 1);
    for (int i = 0; i < segCount; ++i) {
        Vec2 p0 = at(i - 1), p1 = at(i), p2 = at(i + 1), p3 = at(i + 2);
        float len = std::hypot(p2.x - p1.x, p2.y - p1.y);
        int sub = std::max(2, (int)std::ceil(len / stepM));
        for (int k = 0; k < sub; ++k) {
            float t = (float)k / (float)sub;
            float t2 = t * t, t3 = t2 * t;
            float x = 0.5f * ((2.0f * p1.x) + (-p0.x + p2.x) * t + (2.0f*p0.x - 5.0f*p1.x + 4.0f*p2.x - p3.x) * t2 + (-p0.x + 3.0f*p1.x - 3.0f*p2.x + p3.x) * t3);
            float y = 0.5f * ((2.0f * p1.y) + (-p0.y + p2.y) * t + (2.0f*p0.y - 5.0f*p1.y + 4.0f*p2.y - p3.y) * t2 + (-p0.y + 3.0f*p1.y - 3.0f*p2.y + p3.y) * t3);
            out.push_back({x, y});
        }
    }
    if (!closed) out.push_back(ctrl.back());
    return out;
}

static Vec2 loopPt(const TrackData& track, float frac) {
    TrackSample sp = track.sampleAtS(frac * track.totalLen);
    return {sp.pos.x, sp.pos.z};
}

void buildSubRoutes(TrackData& track) {
    auto net = std::make_shared<SubRouteNetwork>();

    auto addRoute = [&](const std::vector<Vec2>& ctrl, float halfW, bool isDirt, bool closed) {
        auto pts2 = catmullResample(ctrl, closed, 5.0f);
        SubRoutePoly poly;
        poly.halfW = halfW;
        poly.isDirt = isDirt;
        poly.closed = closed;
        poly.pts.reserve(pts2.size());

        float accS = 0.0f;
        for (size_t i = 0; i < pts2.size(); ++i) {
            float x = clampf(pts2[i].x, -kTerrainSpan * 0.47f, kTerrainSpan * 0.47f);
            float z = clampf(pts2[i].y, -kTerrainSpan * 0.47f, kTerrainSpan * 0.47f);
            if (i > 0) accS += std::hypot(x - poly.pts.back().pos.x, z - poly.pts.back().pos.z);

            TrackQuery q = track.queryNearest(x, z);
            bool pin = (q.dist < kRoadHalfW + 15.0f);
            float y = pin ? q.sample.pos.y : std::max(track.getTerrainHeightBase(x, z, &q), kLakeY + 1.5f);
            poly.pts.push_back({{x, y, z}, accS, pin});
        }

        // 10-pass Laplacian height smoothing for silky-smooth drivable mountain grades!
        int n = (int)poly.pts.size();
        for (int pass = 0; pass < 18; ++pass) {
            std::vector<float> ny(n);
            for (int i = 0; i < n; ++i) {
                if (poly.pts[i].pinned) { ny[i] = poly.pts[i].pos.y; continue; }
                int i0 = closed ? ((i - 1 + n) % n) : std::max(0, i - 1);
                int i1 = closed ? ((i + 1) % n) : std::min(n - 1, i + 1);
                ny[i] = 0.25f * poly.pts[i0].pos.y + 0.50f * poly.pts[i].pos.y + 0.25f * poly.pts[i1].pos.y;
                ny[i] = std::max(ny[i], kLakeY + 1.5f);
            }
            for (int i = 0; i < n; ++i) poly.pts[i].pos.y = ny[i];
        }
        net->routes.push_back(std::move(poly));
    };

    // 1) OUTER ALPINE RING HIGHWAY (scenic ~5.4km mountain ring encircling the entire map!)
    std::vector<Vec2> outerRing;
    const int kRingCtrl = 16;
    for (int i = 0; i < kRingCtrl; ++i) {
        float ang = (float)i / (float)kRingCtrl * kTwoPi;
        float rad = 845.0f + 58.0f * std::sin(ang * 3.0f + 0.4f) + 32.0f * std::cos(ang * 2.0f);
        outerRing.push_back({std::cos(ang) * rad, std::sin(ang) * rad});
    }
    addRoute(outerRing, 6.4f, false, true);

    // Inner loop anchor points around the existing highway
    Vec2 inS  = loopPt(track, 0.02f);
    Vec2 inSE = loopPt(track, 0.14f);
    Vec2 inE  = loopPt(track, 0.26f);
    Vec2 inNE = loopPt(track, 0.39f);
    Vec2 inN  = loopPt(track, 0.52f);
    Vec2 inNW = loopPt(track, 0.64f);
    Vec2 inW  = loopPt(track, 0.76f);
    Vec2 inSW = loopPt(track, 0.88f);

    // 2) INNER VALLEY CROSS-ROADS (criss-crossing the Mustard & Paddy fields!)
    addRoute({inN, {15.0f, -180.0f}, {35.0f, -25.0f}, {10.0f, 150.0f}, inS}, 5.2f, false, false);
    addRoute({inW, {-185.0f, 10.0f}, {-25.0f, -20.0f}, {145.0f, 15.0f}, inE}, 5.0f, true, false);
    addRoute({inNW, {-130.0f, -120.0f}, {20.0f, -10.0f}, {165.0f, 125.0f}, inSE}, 4.6f, true, false);

    // 3) RADIAL MOUNTAIN CONNECTORS + OUTER CORNER SPURS (matching user's blue map!)
    // North Pass -> Outer Ring -> North Summit Spur
    addRoute({inN, {-10.0f, -600.0f}, {15.0f, -845.0f}, {45.0f, -1020.0f}}, 5.6f, false, false);
    // Northeast Pass -> Outer Ring -> NE Alpine Peak Spur
    addRoute({inNE, {460.0f, -470.0f}, {640.0f, -630.0f}, {950.0f, -920.0f}}, 5.4f, false, false);
    // East Mountain Ridge Connector
    addRoute({inE, {620.0f, -30.0f}, {865.0f, 15.0f}}, 5.6f, false, false);
    // Southeast River & Waterfall Connector -> SE Rim Spur
    addRoute({inSE, {490.0f, 480.0f}, {660.0f, 670.0f}, {910.0f, 890.0f}}, 5.2f, true, false);
    // Southern Scenic Rim Highway (wide outer arc along southern foothills)
    addRoute({{-760.0f, 860.0f}, {-280.0f, 920.0f}, {240.0f, 935.0f}, {740.0f, 875.0f}}, 5.8f, false, false);
    // South Valley Connector (Inner South -> Outer Ring -> Southern Rim)
    addRoute({inS, {20.0f, 640.0f}, {-15.0f, 855.0f}, {0.0f, 930.0f}}, 5.6f, false, false);
    // Southwest Lakefront & Beach Connector -> SW Corner Spur
    addRoute({inSW, {-490.0f, 520.0f}, {-650.0f, 690.0f}, {-940.0f, 940.0f}}, 5.4f, false, false);
    // West Cliff Switchback Connector
    addRoute({inW, {-630.0f, 85.0f}, {-850.0f, 35.0f}}, 5.4f, true, false);
    // Northwest Pass -> Outer Ring -> NW Snow Peak Spur
    addRoute({inNW, {-470.0f, -460.0f}, {-640.0f, -620.0f}, {-950.0f, -950.0f}}, 5.4f, false, false);

    net->buildGrid();
    track.subRoutes = std::move(net);
}

SubRouteHit TrackData::querySubRoute(float x, float z) const {
    SubRouteHit best{};
    if (!subRoutes) return best;
    int gx = SubRouteNetwork::clampCell(x);
    int gz = SubRouteNetwork::clampCell(z);
    const auto& bucket = subRoutes->cells[gz * SubRouteNetwork::kGridN + gx];
    if (bucket.empty()) return best;

    float bestD2 = 1e12f;
    for (uint32_t sid : bucket) {
        const auto& sg = subRoutes->segs[sid];
        float dx = sg.bx - sg.ax, dz = sg.bz - sg.az;
        float len2 = dx * dx + dz * dz;
        float t = (len2 > 1e-4f) ? clampf(((x - sg.ax) * dx + (z - sg.az) * dz) / len2, 0.0f, 1.0f) : 0.0f;
        float px = sg.ax + dx * t, pz = sg.az + dz * t;
        float d2 = (x - px) * (x - px) + (z - pz) * (z - pz);
        if (d2 < bestD2) {
            bestD2 = d2;
            best.valid = true;
            best.dist = std::sqrt(d2);
            best.y = sg.ay + (sg.by - sg.ay) * t;
            best.halfW = sg.halfW;
            best.isDirt = sg.isDirt;
        }
    }
    return best;
}

bool TrackData::isNearSubRoute(float x, float z, float extraMargin) const {
    SubRouteHit h = querySubRoute(x, z);
    return h.valid && h.dist < (h.halfW + extraMargin);
}

void buildSubRouteMeshes(VkContext& vk, const TrackData& track, WorldMeshes& wm) {
    if (!track.subRoutes) return;
    MeshData asphaltMd, dirtMd;

    for (const auto& r : track.subRoutes->routes) {
        MeshData& dst = r.isDirt ? dirtMd : asphaltMd;
        int n = (int)r.pts.size();
        if (n < 2) continue;

        uint32_t baseV = (uint32_t)dst.verts.size();
        int vCount = r.closed ? (n + 1) : n;
        for (int i = 0; i < vCount; ++i) {
            int idx = i % n;
            int iPrev = r.closed ? ((idx - 1 + n) % n) : std::max(0, idx - 1);
            int iNext = r.closed ? ((idx + 1) % n) : std::min(n - 1, idx + 1);
            Vec3 p = r.pts[idx].pos;
            Vec3 tan = r.pts[iNext].pos - r.pts[iPrev].pos;
            float hl = std::max(std::hypot(tan.x, tan.z), 1e-4f);
            Vec3 rgt{tan.z / hl, 0.0f, -tan.x / hl};

            // Sample exact final carved terrain at left/center/right edges so road NEVER clips hills or drops at junctions!
            TrackQuery mq = track.queryNearest(p.x, p.z);
            bool insideMain = (mq.dist < kRoadHalfW + 0.6f);
            float vCoord = (i == n && r.closed) ? (r.pts.back().s + 5.0f) * 0.09f : r.pts[idx].s * 0.09f;
            Vec3 rawL = p - rgt * r.halfW;
            Vec3 rawR = p + rgt * r.halfW;
            float yC = insideMain ? mq.sample.pos.y : track.getTerrainHeight(p.x, p.z, &mq);
            float yL = insideMain ? mq.sample.pos.y : std::max(yC, track.getTerrainHeight(rawL.x, rawL.z));
            float yR = insideMain ? mq.sample.pos.y : std::max(yC, track.getTerrainHeight(rawR.x, rawR.z));
            float yLift = insideMain ? -0.04f : (mq.dist < kRoadHalfW + 5.5f ? 0.04f : 0.12f);

            Vec3 pL{rawL.x, yL + yLift, rawL.z};
            Vec3 pR{rawR.x, yR + yLift, rawR.z};
            // Subtle darker road shoulder tint vs brighter asphalt center
            float colV = r.isDirt ? 0.88f : 0.96f;
            dst.verts.push_back({pL.x, pL.y, pL.z, 0.0f, 1.0f, 0.0f, 0.0f, vCoord, colV, colV, colV});
            dst.verts.push_back({pR.x, pR.y, pR.z, 0.0f, 1.0f, 0.0f, 1.0f, vCoord, colV, colV, colV});
        }
        for (int i = 0; i < vCount - 1; ++i) {
            uint32_t a = baseV + (uint32_t)(i * 2);
            uint32_t b = a + 1, c = a + 2, d = a + 3;
            dst.indices.insert(dst.indices.end(), {a, c, b, b, c, d});
        }
    }

    if (!asphaltMd.indices.empty()) wm.subRoadsMesh = vk.uploadMesh(asphaltMd, false);
    if (!dirtMd.indices.empty())    wm.subDirtMesh  = vk.uploadMesh(dirtMd, false);
}

} // namespace apex
