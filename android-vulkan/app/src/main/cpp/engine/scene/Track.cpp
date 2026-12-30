#include "Track.h"
#include "AlpineTrain.h"
#include "SubRoutes.h"
#include "../platform/Platform.h"
#include <cstring>
#include "GeomBuilder.h"
#include <cmath>
#include <algorithm>

namespace apex {

static Vec3 evalTrackControl(const std::vector<Vec3>& pts, float t) {
    int n = (int)pts.size();
    float ft = t * n;
    int i1 = ((int)std::floor(ft) % n + n) % n;
    int i0 = (i1 - 1 + n) % n;
    int i2 = (i1 + 1) % n;
    int i3 = (i1 + 2) % n;
    float u = ft - std::floor(ft);
    float u2 = u * u, u3 = u2 * u;
    const Vec3& p0 = pts[i0], &p1 = pts[i1], &p2 = pts[i2], &p3 = pts[i3];
    auto cm = [&](float a, float b, float c, float d) {
        return 0.5f * ((2.0f * b) + (-a + c) * u + (2.0f*a - 5.0f*b + 4.0f*c - d) * u2 + (-a + 3.0f*b - 3.0f*c + d) * u3);
    };
    return {cm(p0.x, p1.x, p2.x, p3.x), cm(p0.y, p1.y, p2.y, p3.y), cm(p0.z, p1.z, p2.z, p3.z)};
}

TrackData buildTrackData() {
    TrackData td;
    // Closed highway loop (~3.5 km) sweeping down into a scenic shallow Alpine River Ford crossing directly across the road!
    const std::vector<Vec3> ctrl = {
        {   0, 14,  495}, { 220, 11,  490}, { 445,  4.2f, 420}, { 530,  3.6f, 245},
        { 515, 22,   30}, { 430, 42, -205}, { 235, 58, -395}, {   0, 62, -455},
        {-240, 56, -390}, {-435, 38, -210}, {-515, 22,   20}, {-470, 19,  245},
        {-340, 17,  405}, {-145, 16,  450},
    };
    td.samples.resize(kTrackN);
    float s = 0.0f;
    for (int i = 0; i < kTrackN; ++i) {
        float t = (float)i / kTrackN;
        td.samples[i].pos = evalTrackControl(ctrl, t);
        if (i > 0) s += (td.samples[i].pos - td.samples[i-1].pos).len();
        td.samples[i].s = s;
    }
    td.totalLen = s + (td.samples[0].pos - td.samples[kTrackN-1].pos).len();

    // First pass fractions so we can gracefully dip the roadbed right under kLakeY = 0.0m across the River Ford!
    for (int i = 0; i < kTrackN; ++i) {
        auto& sp = td.samples[i];
        sp.frac = sp.s / td.totalLen;
        // Center of river crossing is frac ~0.176 (x ~ 505, z ~ 335). Smooth broad dip so suspension feels silky!
        float dFord = std::fabs(sp.frac - 0.176f);
        float fordBlend = 1.0f - smoothstep(0.015f, 0.062f, dFord);
        sp.pos.y = lerpf(sp.pos.y, kLakeY - 0.16f, fordBlend);
    }

    // Recompute exact arc lengths, tangents, frames, curvature, and section flags
    s = 0.0f;
    for (int i = 0; i < kTrackN; ++i) {
        if (i > 0) s += (td.samples[i].pos - td.samples[i-1].pos).len();
        td.samples[i].s = s;
    }
    td.totalLen = s + (td.samples[0].pos - td.samples[kTrackN-1].pos).len();

    for (int i = 0; i < kTrackN; ++i) {
        int ip = (i - 1 + kTrackN) % kTrackN;
        int in = (i + 1) % kTrackN;
        Vec3 tan = (td.samples[in].pos - td.samples[ip].pos).normalized();
        Vec3 right = Vec3::cross(tan, {0,1,0}).normalized();
        Vec3 up = Vec3::cross(right, tan).normalized();
        auto& sp = td.samples[i];
        sp.tan = tan; sp.right = right; sp.up = up;
        sp.frac = sp.s / td.totalLen;
        Vec3 t0 = (sp.pos - td.samples[ip].pos).normalized();
        Vec3 t1 = (td.samples[in].pos - sp.pos).normalized();
        sp.curv = (t1 - t0).len();
        sp.isBridge = (sp.frac >= 0.775f && sp.frac <= 0.915f);
        sp.isRiverFord = (sp.frac >= 0.156f && sp.frac <= 0.196f);
        sp.isRiverBridge = false; // replaced with shallow flowing River Ford directly across highway!
        sp.isAnyBridge = sp.isBridge;
        sp.isTunnel = (sp.frac >= 0.455f && sp.frac <= 0.520f);
        sp.isJungle = (sp.frac >= 0.215f && sp.frac <= 0.335f);
        sp.isAirport = (sp.frac >= 0.355f && sp.frac <= 0.440f);
        sp.isCity = (sp.frac >= 0.560f && sp.frac <= 0.715f);
    }
    buildSubRoutes(td);
    return td;
}

TrackQuery TrackData::queryNearest(float x, float z) const {
    int bestI = 0;
    float bestD2 = 1e30f;
    for (int i = 0; i < kTrackN; ++i) {
        float dx = x - samples[i].pos.x, dz = z - samples[i].pos.z;
        float d2 = dx*dx + dz*dz;
        if (d2 < bestD2) { bestD2 = d2; bestI = i; }
    }
    return {bestI, std::sqrt(bestD2), samples[bestI]};
}

TrackQuery TrackData::queryTrackInterpolated(float x, float z) const {
    TrackQuery q = queryNearest(x, z);
    int i = q.idx;
    int ip = (i - 1 + kTrackN) % kTrackN;
    int in = (i + 1) % kTrackN;
    auto projSeg = [&](int ia, int ib) {
        const auto& pa = samples[ia].pos; const auto& pb = samples[ib].pos;
        float sx = pb.x - pa.x, sz = pb.z - pa.z;
        float l2 = std::max(sx*sx + sz*sz, 1e-6f);
        float t = clampf(((x - pa.x)*sx + (z - pa.z)*sz) / l2, 0.0f, 1.0f);
        float px = pa.x + sx*t, pz = pa.z + sz*t;
        float d2 = (x - px)*(x - px) + (z - pz)*(z - pz);
        struct R { int ia, ib; float t, d2; };
        return R{ia, ib, t, d2};
    };
    auto aR = projSeg(ip, i);
    auto bR = projSeg(i, in);
    auto best = bR.d2 < aR.d2 ? bR : aR;
    const auto& a = samples[best.ia]; const auto& b = samples[best.ib]; float t = best.t;
    float ds = b.s - a.s;
    if (ds < -totalLen * 0.5f) ds += totalLen;
    else if (ds > totalLen * 0.5f) ds -= totalLen;
    float sInterp = std::fmod(a.s + ds*t + totalLen, totalLen);
    TrackSample sp;
    sp.pos = Vec3::lerp(a.pos, b.pos, t);
    sp.tan = Vec3::lerp(a.tan, b.tan, t).normalized();
    sp.right = Vec3::lerp(a.right, b.right, t).normalized();
    sp.up = Vec3::lerp(a.up, b.up, t).normalized();
    sp.curv = lerpf(a.curv, b.curv, t);
    sp.isBridge = a.isBridge || b.isBridge;
    sp.isRiverFord = a.isRiverFord || b.isRiverFord;
    sp.isRiverBridge = false;
    sp.isAnyBridge = sp.isBridge;
    sp.isTunnel = a.isTunnel || b.isTunnel;
    sp.isJungle = a.isJungle || b.isJungle;
    sp.isAirport = a.isAirport || b.isAirport;
    sp.isCity = a.isCity || b.isCity;
    sp.s = sInterp; sp.frac = sInterp / totalLen;
    return {i, std::sqrt(best.d2), sp};
}

TrackSample TrackData::sampleAtS(float s) const {
    float w = std::fmod(s, totalLen);
    if (w < 0.0f) w += totalLen;
    float f = (w / totalLen) * kTrackN;
    int i0 = ((int)std::floor(f)) % kTrackN;
    int i1 = (i0 + 1) % kTrackN;
    float t = f - std::floor(f);
    const auto& a = samples[i0]; const auto& b = samples[i1];
    TrackSample sp;
    sp.pos = Vec3::lerp(a.pos, b.pos, t);
    sp.tan = Vec3::lerp(a.tan, b.tan, t).normalized();
    sp.right = Vec3::lerp(a.right, b.right, t).normalized();
    sp.up = Vec3::lerp(a.up, b.up, t).normalized();
    sp.curv = lerpf(a.curv, b.curv, t);
    sp.isBridge = a.isBridge || b.isBridge;
    sp.isRiverFord = a.isRiverFord || b.isRiverFord;
    sp.isRiverBridge = false;
    sp.isAnyBridge = sp.isBridge;
    sp.isTunnel = a.isTunnel || b.isTunnel;
    sp.isJungle = a.isJungle || b.isJungle;
    sp.isAirport = a.isAirport || b.isAirport;
    sp.isCity = a.isCity || b.isCity;
    sp.s = w; sp.frac = w / totalLen;
    return sp;
}

float TrackData::getTerrainHeightBase(float x, float z, const TrackQuery* nearestPre) const {
    float rad = std::hypot(x, z);
    float h = 10.0f + fbm2D(x*0.0024f + 5.1f, z*0.0024f - 2.3f, 5) * 44.0f
                    + (fbm2D(x*0.0075f - 1.7f, z*0.0075f + 4.4f, 3) - 0.5f) * 14.0f;

    float ringT = smoothstep(500.0f, 1080.0f, rad);
    if (ringT > 0.0f) {
        h += ringT * (65.0f + ridgeNoise2D(x*0.0019f + 1.2f, z*0.0019f + 3.7f, 5)*195.0f
                            + fbm2D(x*0.0042f, z*0.0042f, 3)*48.0f);
    }
    float centerT = 1.0f - smoothstep(0.0f, 310.0f, rad);
    if (centerT > 0.0f) {
        h += centerT * centerT * (28.0f + ridgeNoise2D(x*0.0048f, z*0.0048f, 3)*46.0f);
    }

    // Carve Alpine Lake basin
    float ldx = (x - kLakeCX) / kLakeRX, ldz = (z - kLakeCZ) / kLakeRZ;
    float lWarp = (fbm2D(x*0.005f, z*0.005f, 3) - 0.5f) * 0.32f;
    float lakeCarve = 1.0f - smoothstep(0.62f, 1.18f, std::hypot(ldx, ldz) + lWarp);
    if (lakeCarve > 0.0f) h = lerpf(h, -11.5f, lakeCarve);

    // Carve broad winding Alpine River channel flowing across the road ford into the lake!
    if (x >= kRiverXMin - 30.0f && x <= kRiverXMax + 30.0f) {
        float rz = riverCenterZ(x);
        float rd = std::fabs(z - rz) + (fbm2D(x*0.02f, z*0.02f, 2) - 0.5f) * 4.0f;
        float xFade = smoothstep(kRiverXMin - 30.0f, kRiverXMin + 20.0f, x)
                    * smoothstep(kRiverXMax + 30.0f, kRiverXMax - 40.0f, x);
        float rivCarve = (1.0f - smoothstep(kRiverHalfW * 0.72f, kRiverHalfW + 30.0f, rd)) * xFade;
        if (rivCarve > 0.0f) {
            float bedY = kLakeY - 3.6f + fbm2D(x*0.05f, z*0.05f, 2) * 0.9f;
            h = lerpf(h, bedY, rivCarve);
        }
    }

    TrackQuery q = nearestPre ? *nearestPre : queryNearest(x, z);
    const auto& sp = q.sample;
    float d = q.dist;
    float side = (x - sp.pos.x)*sp.right.x + (z - sp.pos.z)*sp.right.z;

    if (sp.isTunnel) {
        float outSign = (sp.right.x*sp.pos.x + sp.right.z*sp.pos.z) >= 0 ? 1.0f : -1.0f;
        float cliffSide = side * outSign;
        if (cliffSide > 2.0f && d < 88.0f) {
            float rise = smoothstep(7.5f, 22.0f, cliffSide) * (1.0f - smoothstep(55.0f, 88.0f, cliffSide));
            h = std::max(h, sp.pos.y + rise*48.0f + fbm2D(x*0.04f, z*0.04f, 3)*6.0f*rise);
        }
        if (cliffSide < -4.0f && d < 32.0f) {
            h = lerpf(h, sp.pos.y - 6.0f, (1.0f - smoothstep(8.0f, 32.0f, -cliffSide)) * 0.85f);
        }
    }

    if (sp.isRiverFord) {
        // Strictly hold terrain beneath the paved submerged ford deck & carve banks wide outside curbs!
        float roadBase = sp.pos.y - 0.58f;
        if (d < kRoadHalfW + 18.0f) {
            h = std::min(h, roadBase);
        } else if (d < kRoadHalfW + 32.0f) {
            float t = smoothstep(kRoadHalfW + 18.0f, kRoadHalfW + 32.0f, d);
            h = lerpf(std::min(h, kLakeY - 1.8f), h, t);
        }
    } else if (!sp.isAnyBridge) {
        if (sp.isAirport) {
            float roadBase = sp.pos.y - 0.58f;
            float tFlat = 1.0f - smoothstep(76.0f, 152.0f, d);
            h = lerpf(h, roadBase, tFlat);
            if (d < 78.0f) h = std::min(h, roadBase);
        } else if (sp.isCity) {
            float roadBase = sp.pos.y - 0.58f;
            float tFlat = 1.0f - smoothstep(68.0f, 134.0f, d);
            h = lerpf(h, roadBase, tFlat);
            if (d < 70.0f) h = std::min(h, roadBase);
        } else if (d < 56.0f) {
            float roadBase = sp.pos.y - 0.58f;
            float tFlat = 1.0f - smoothstep(kRoadHalfW + 11.0f, 48.0f, d);
            h = lerpf(h, roadBase, tFlat);
            if (d < kRoadHalfW + 12.0f) h = std::min(h, roadBase);
        }
    } else {
        // Strict unconditional cap beneath viaduct so terrain can NEVER spike through road deck!
        if (d < kRoadHalfW + 24.0f) {
            h = std::min(h, kLakeY - 2.5f);
        }
    }
    return h;
}

float TrackData::getTerrainHeight(float x, float z, const TrackQuery* nearestPre) const {
    float h = getTerrainHeightBase(x, z, nearestPre);
    if (!subRoutes) return h;
    SubRouteHit sr = querySubRoute(x, z);
    if (!sr.valid || sr.dist > sr.halfW + 27.0f) return h;
    // Seamlessly blend sub-route roadbed right up to the main highway edge (zero step drop!)
    TrackQuery q = nearestPre ? *nearestPre : queryNearest(x, z);
    if (q.dist < kRoadHalfW + 0.4f) return h;
    float mainFade = clampf((q.dist - (kRoadHalfW + 0.4f)) / 6.0f, 0.0f, 1.0f);
    float roadW = (sr.dist <= sr.halfW + 13.0f)
        ? 1.0f
        : (1.0f - clampf((sr.dist - (sr.halfW + 13.0f)) / 14.0f, 0.0f, 1.0f));
    roadW = roadW * roadW * (3.0f - 2.0f * roadW) * mainFade;
    return h + (sr.y - h) * roadW;
}

const ShowcaseSpot kShowcaseSpots[kShowcaseCount] = {
    {"START",     12.0f},
    {"PLAZA",    255.0f},
    {"FORD",     548.0f},
    {"JUNGLE",   882.0f},
    {"AIRPORT", 1276.0f},
    {"GALLERY", 1510.0f},
    {"CITY",    2037.0f},
    {"OVERLOOK",2680.0f},
};

const char* TrackData::getLandmarkName(float frac) const {
    if (frac < 0.055f || frac > 0.95f) return "START STRAIGHT";
    if (frac >= 0.055f && frac <= 0.118f) return "MIRROR PLAZA";
    if (frac >= 0.156f && frac <= 0.196f) return "RIVER FORD";
    if (frac >= 0.215f && frac <= 0.335f) return "JUNGLE TRAIL";
    if (frac >= 0.355f && frac <= 0.440f) return "ALPINE AIRPORT";
    if (frac >= 0.455f && frac <= 0.520f) return "ROCK GALLERY";
    if (frac >= 0.560f && frac <= 0.715f) return "APEX CITY";
    if (frac < 0.775f) return "SWITCHBACK";
    if (frac >= 0.805f && frac <= 0.880f) return "GLASS OVERLOOK";
    if (frac < 0.915f) return "SKYLINE VIADUCT";
    return "LAKEFRONT BEND";
}

void WorldMeshes::releaseCpuData() {
    terrainMesh.releaseCpuData();
    roadMesh.releaseCpuData();
    jungleRoadMesh.releaseCpuData();
    airportRunwayMesh.releaseCpuData();
    concMesh.releaseCpuData();
    railMesh.releaseCpuData();
    lampPostMesh.releaseCpuData();
    showcaseChromeMesh.releaseCpuData();
    showcaseGlassMesh.releaseCpuData();
    cityFacadeMesh.releaseCpuData();
    cityPlazaMesh.releaseCpuData();
    cityBillboardMesh.releaseCpuData();
    airportApronMesh.releaseCpuData();
}

void WorldMeshes::destroy(VkContext& vk) {
    vk.destroyMesh(terrainMesh);
    for (auto& ch : terrainChunks) vk.destroyMesh(ch.mesh);
    vk.destroyImage(terrainHeightTex);
    vk.destroyMesh(roadMesh);
    vk.destroyMesh(jungleRoadMesh);
    vk.destroyMesh(airportRunwayMesh);
    vk.destroyMesh(concMesh);
    vk.destroyMesh(railMesh);
    vk.destroyMesh(lampPostMesh);
    vk.destroyMesh(cityBillboardMesh);
    vk.destroyMesh(lampBulbMesh);
    vk.destroyMesh(showcaseChromeMesh);
    vk.destroyMesh(showcaseGlassMesh);
    vk.destroyMesh(showcaseGlowMesh);
    vk.destroyMesh(cityFacadeMesh);
    vk.destroyMesh(cityPlazaMesh);
    vk.destroyMesh(airportApronMesh);
    vk.destroyMesh(lakeMesh);
    vk.destroyMesh(riverMesh);
    vk.destroyMesh(gateMesh); vk.destroyMesh(propsMesh);
    vk.destroyMesh(trainTrackMesh); vk.destroyMesh(trainLocoMesh); vk.destroyMesh(trainCoachMesh); vk.destroyMesh(trainGlowMesh);
    vk.destroyMesh(subRoadsMesh); vk.destroyMesh(subDirtMesh);
}

WorldMeshes buildWorldMeshes(VkContext& vk, const TrackData& track, const PlatformIO* io) {
    WorldMeshes wm;
    const auto& S = track.samples;

    // 1) Highway road deck
    GeomBuilder roadG;
    const float vTileLen = 22.0f;
    for (int i = 0; i <= kTrackN; ++i) {
        const auto& sp = S[i % kTrackN];
        float v = (i == kTrackN ? track.totalLen : sp.s) / vTileLen;
        Vec3 pL = sp.pos + sp.right * -kRoadHalfW;
        Vec3 pR = sp.pos + sp.right *  kRoadHalfW;
        roadG.addVert(pL, sp.up, {0.0f, v}, {1,1,1});
        roadG.addVert(pR, sp.up, {1.0f, v}, {1,1,1});
    }
    for (int i = 0; i < kTrackN; ++i) {
        uint32_t i0 = i * 2;
        roadG.addQuad(i0, i0+1, i0+3, i0+2);
    }

    // 2) Concrete curbs, ford stone aprons/guide bollards, viaduct box/piers, gallery arches, W-beam guardrails
    GeomBuilder concG, railG, postG, bulbG;
    const float curbW = 1.05f;
    auto addOBB = [](GeomBuilder& g, const Vec3& center, const Vec3& ax, const Vec3& ay, const Vec3& az,
                     float hx, float hy, float hz, const Vec3& c) {
        auto emitFace = [&](const Vec3& n, const Vec3& p0, const Vec3& p1, const Vec3& p2, const Vec3& p3) {
            uint32_t q = (uint32_t)g.data.verts.size();
            g.addVert(p0, n, {0,0}, c); g.addVert(p1, n, {1,0}, c);
            g.addVert(p2, n, {1,1}, c); g.addVert(p3, n, {0,1}, c);
            g.addQuad(q, q+1, q+2, q+3);
        };
        // Enforce right-handed (ax, ay, bz) basis so all 6 faces wind outward CCW (det=+1)
        Vec3 bz = (Vec3::dot(Vec3::cross(ax, ay), az) < 0.0f) ? (az * -1.0f) : az;
        Vec3 X = ax * hx, Y = ay * hy, Z = bz * hz;
        emitFace(ax,         center+X-Y+Z, center+X-Y-Z, center+X+Y-Z, center+X+Y+Z);
        emitFace(ax * -1.0f, center-X-Y-Z, center-X-Y+Z, center-X+Y+Z, center-X+Y-Z);
        emitFace(ay,         center-X+Y+Z, center+X+Y+Z, center+X+Y-Z, center-X+Y-Z);
        emitFace(ay * -1.0f, center-X-Y-Z, center+X-Y-Z, center+X-Y+Z, center-X-Y+Z);
        emitFace(bz,         center-X-Y+Z, center+X-Y+Z, center+X+Y+Z, center-X+Y+Z);
        emitFace(bz * -1.0f, center+X-Y-Z, center-X-Y-Z, center-X+Y-Z, center+X+Y-Z);
    };

    for (int i = 0; i < kTrackN; ++i) {
        const auto& a = S[i];
        const auto& b = S[(i + 1) % kTrackN];
        float v0 = a.s * 0.15f, v1 = (i + 1 == kTrackN ? track.totalLen : b.s) * 0.15f;

        for (float side : {-1.0f, 1.0f}) {
            float offIn = side * kRoadHalfW;
            float offOut = side * (kRoadHalfW + curbW);
            float curbH = a.isRiverFord ? 0.08f : 0.20f;
            Vec3 aIn = a.pos + a.right * offIn + Vec3{0, curbH, 0};
            Vec3 aOut = a.pos + a.right * offOut + Vec3{0, curbH + 0.02f, 0};
            Vec3 bIn = b.pos + b.right * offIn + Vec3{0, curbH, 0};
            Vec3 bOut = b.pos + b.right * offOut + Vec3{0, curbH + 0.02f, 0};
            uint32_t bi = (uint32_t)concG.data.verts.size();
            concG.addVert(aIn, {0,1,0}, {0,v0}, {0.92f,0.92f,0.92f});
            concG.addVert(aOut, {0,1,0}, {1,v0}, {0.82f,0.82f,0.82f});
            concG.addVert(bOut, {0,1,0}, {1,v1}, {0.82f,0.82f,0.82f});
            concG.addVert(bIn, {0,1,0}, {0,v1}, {0.92f,0.92f,0.92f});
            if (side > 0) concG.addQuad(bi, bi+1, bi+2, bi+3);
            else concG.addQuad(bi, bi+3, bi+2, bi+1);

            if (a.isRiverFord) {
                // Low scenic stone ford guide bollards with glowing cyan/amber flood-depth reflectors so water flows freely over the road!
                if (i % 2 == 0) {
                    Vec3 bp = a.pos + a.right * (side * (kRoadHalfW + 0.56f));
                    addOBB(concG, bp + Vec3{0, 0.56f, 0}, a.right, {0,1,0}, a.tan, 0.20f, 0.58f, 0.20f, {0.66f, 0.65f, 0.63f});
                    addOBB(bulbG, bp + Vec3{0, 0.92f, 0} + a.right * (-side * 0.20f), a.right, {0,1,0}, a.tan, 0.04f, 0.14f, 0.10f, {0.22f, 0.88f, 1.0f});
                }
            } else {
                // Leave clean open driveways (no guardrail!) wherever a sub-route joins the main highway!
                Vec3 midEdge = (a.pos + b.pos) * 0.5f + a.right * (side * (kRoadHalfW + 1.8f));
                if (!a.isBridge && !a.isTunnel && track.isNearSubRoute(midEdge.x, midEdge.z, 5.5f)) continue;
                // Galvanized steel 3D W-beam guardrail outside curb (tracked per segment for clean break hiding!)
                uint32_t rFirstIdx = (uint32_t)railG.data.indices.size();
                float roIn = side * (kRoadHalfW + 0.34f);
                float roOut = side * (kRoadHalfW + 0.44f);
                Vec3 ga0 = a.pos + a.right * roIn + Vec3{0, 0.56f, 0};
                Vec3 ga1 = a.pos + a.right * roIn + Vec3{0, 0.90f, 0};
                Vec3 gb0 = b.pos + b.right * roIn + Vec3{0, 0.56f, 0};
                Vec3 gb1 = b.pos + b.right * roIn + Vec3{0, 0.90f, 0};
                Vec3 go0 = a.pos + a.right * roOut + Vec3{0, 0.56f, 0};
                Vec3 go1 = a.pos + a.right * roOut + Vec3{0, 0.90f, 0};
                Vec3 ho0 = b.pos + b.right * roOut + Vec3{0, 0.56f, 0};
                Vec3 ho1 = b.pos + b.right * roOut + Vec3{0, 0.90f, 0};
                Vec3 rn = a.right * -side;
                uint32_t ri = (uint32_t)railG.data.verts.size();
                railG.addVert(ga0, rn, {v0,0}, {1,1,1}); railG.addVert(ga1, rn, {v0,1}, {1,1,1});
                railG.addVert(gb1, rn, {v1,1}, {1,1,1}); railG.addVert(gb0, rn, {v1,0}, {1,1,1});
                if (side > 0) railG.addQuad(ri, ri+3, ri+2, ri+1); else railG.addQuad(ri, ri+1, ri+2, ri+3);
                uint32_t rTop = (uint32_t)railG.data.verts.size();
                railG.addVert(ga1, {0,1,0}, {v0,0}, {1,1,1}); railG.addVert(go1, {0,1,0}, {v0,0.3f}, {1,1,1});
                railG.addVert(ho1, {0,1,0}, {v1,0.3f}, {1,1,1}); railG.addVert(gb1, {0,1,0}, {v1,0}, {1,1,1});
                if (side > 0) railG.addQuad(rTop, rTop+3, rTop+2, rTop+1); else railG.addQuad(rTop, rTop+1, rTop+2, rTop+3);
                uint32_t rBack = (uint32_t)railG.data.verts.size();
                railG.addVert(go0, a.right*side, {v0,0}, {0.82f,0.84f,0.86f}); railG.addVert(go1, a.right*side, {v0,1}, {0.82f,0.84f,0.86f});
                railG.addVert(ho1, b.right*side, {v1,1}, {0.82f,0.84f,0.86f}); railG.addVert(ho0, b.right*side, {v1,0}, {0.82f,0.84f,0.86f});
                if (side > 0) railG.addQuad(rBack, rBack+1, rBack+2, rBack+3); else railG.addQuad(rBack, rBack+3, rBack+2, rBack+1);
                if (i % 2 == 0) {
                    Vec3 pBase = a.pos + a.right * (side * (kRoadHalfW + 0.46f));
                    railG.addBox(pBase.x, pBase.y + 0.44f, pBase.z, 0.13f, 0.90f, 0.13f, {0.42f,0.44f,0.47f});
                }
                uint32_t rCountIdx = (uint32_t)railG.data.indices.size() - rFirstIdx;
                wm.railRanges.push_back({(uint32_t)i, side > 0.0f ? 1u : 0u, rFirstIdx, rCountIdx});
                if (i % 8 == 0 && !a.isTunnel) {
                    Vec3 refP = a.pos + a.right * (side * (kRoadHalfW + 0.30f)) + Vec3{0, 0.88f, 0};
                    bulbG.addBox(refP.x, refP.y, refP.z, 0.08f, 0.09f, 0.08f, side > 0 ? Vec3{1.0f,0.62f,0.16f} : Vec3{0.92f,0.95f,1.0f});
                }
            }
        }

        // Oriented concrete viaduct box girder & piers strictly over the main Alpine Lake
        if (a.isAnyBridge) {
            float bw = kRoadHalfW + curbW;
            Vec3 aL = a.pos + a.right * -bw - Vec3{0, 0.22f, 0};
            Vec3 aR = a.pos + a.right *  bw - Vec3{0, 0.22f, 0};
            Vec3 bL = b.pos + b.right * -bw - Vec3{0, 0.22f, 0};
            Vec3 bR = b.pos + b.right *  bw - Vec3{0, 0.22f, 0};
            Vec3 dOff{0, -1.65f, 0};
            Vec3 cG{0.74f, 0.73f, 0.71f};
            uint32_t sL = (uint32_t)concG.data.verts.size();
            concG.addVert(aL, a.right * -1.0f, {0, v0}, cG); concG.addVert(bL, b.right * -1.0f, {0, v1}, cG);
            concG.addVert(bL + dOff, b.right * -1.0f, {1, v1}, cG*0.7f); concG.addVert(aL + dOff, a.right * -1.0f, {1, v0}, cG*0.7f);
            concG.addQuad(sL, sL+1, sL+2, sL+3);
            uint32_t sR = (uint32_t)concG.data.verts.size();
            concG.addVert(aR, a.right, {0, v0}, cG); concG.addVert(aR + dOff, a.right, {1, v0}, cG*0.7f);
            concG.addVert(bR + dOff, b.right, {1, v1}, cG*0.7f); concG.addVert(bR, b.right, {0, v1}, cG);
            concG.addQuad(sR, sR+1, sR+2, sR+3);
            uint32_t bot = (uint32_t)concG.data.verts.size();
            concG.addVert(aL + dOff, {0,-1,0}, {0, v0}, cG*0.6f); concG.addVert(bL + dOff, {0,-1,0}, {0, v1}, cG*0.6f);
            concG.addVert(bR + dOff, {0,-1,0}, {1, v1}, cG*0.6f); concG.addVert(aR + dOff, {0,-1,0}, {1, v0}, cG*0.6f);
            concG.addQuad(bot, bot+1, bot+2, bot+3);
            if (i % 10 == 0) {
                Vec3 p = a.pos;
                float pierH = std::max(4.0f, p.y - (kLakeY - 12.0f));
                concG.addBox(p.x + a.right.x * -5.2f, p.y - pierH * 0.5f - 1.85f, p.z + a.right.z * -5.2f, 2.0f, pierH, 2.0f, {0.72f,0.71f,0.69f});
                concG.addBox(p.x + a.right.x *  5.2f, p.y - pierH * 0.5f - 1.85f, p.z + a.right.z *  5.2f, 2.0f, pierH, 2.0f, {0.72f,0.71f,0.69f});
            }
        }

        // Pine Gorge Rock Gallery roof & outer pillars
        if (a.isTunnel && i % 2 == 0) {
            Vec3 roofC = a.pos + Vec3{0, 6.8f, 0};
            float segL = (b.pos - a.pos).len() * 1.12f;
            addOBB(concG, roofC, a.right, {0,1,0}, a.tan, kRoadHalfW + 1.4f, 0.55f, segL, {0.72f,0.71f,0.69f});
            Vec3 pilL = a.pos + a.right * -(kRoadHalfW + 0.85f) + Vec3{0, 3.4f, 0};
            Vec3 pilR = a.pos + a.right *  (kRoadHalfW + 0.85f) + Vec3{0, 3.4f, 0};
            addOBB(concG, pilL, a.right, {0,1,0}, a.tan, 0.52f, 3.45f, 0.65f, {0.66f,0.65f,0.63f});
            addOBB(concG, pilR, a.right, {0,1,0}, a.tan, 0.52f, 3.45f, 0.65f, {0.66f,0.65f,0.63f});
            addOBB(bulbG, roofC - Vec3{0, 0.60f, 0}, a.right, {0,1,0}, a.tan, 1.10f, 0.05f, 0.55f, {1.0f,0.92f,0.72f});
        }

        // Slim track-oriented highway streetlamps
        if (i % 14 == 0 && !a.isTunnel && !a.isRiverFord) {
            for (float side : {-1.0f, 1.0f}) {
                Vec3 bp = a.pos + a.right * (side * (kRoadHalfW + 1.00f));
                postG.addCyl(bp.x, bp.y, bp.z, 0.105f, 0.068f, 8.25f, 7, {0.42f,0.44f,0.48f}, {0.52f,0.55f,0.60f}, false, false);
                Vec3 armC = bp + a.right * (-side * 1.18f) + Vec3{0, 8.22f, 0};
                addOBB(postG, armC, a.right, {0,1,0}, a.tan, 1.25f, 0.055f, 0.075f, {0.48f,0.50f,0.55f});
                Vec3 headC = bp + a.right * (-side * 2.25f) + Vec3{0, 8.15f, 0};
                addOBB(postG, headC, a.right, {0,1,0}, a.tan, 0.42f, 0.055f, 0.16f, {0.20f,0.22f,0.26f});
                Vec3 bpBulb = bp + a.right * (-side * 2.25f) + Vec3{0, 8.08f, 0};
                addOBB(bulbG, bpBulb, a.right, {0,1,0}, a.tan, 0.34f, 0.025f, 0.10f, {1.0f,0.88f,0.58f});
            }
        }
    }

    // 3) High-resolution 256x256 Terrain Mesh
    const int TN = 256;
    const float TSPAN = 2360.0f;
    GeomBuilder terrG;
    terrG.data.verts.reserve((TN + 1) * (TN + 1));
    for (int gz = 0; gz <= TN; ++gz) {
        float vz = ((float)gz / TN - 0.5f) * TSPAN;
        for (int gx = 0; gx <= TN; ++gx) {
            float vx = ((float)gx / TN - 0.5f) * TSPAN;
            TrackQuery q = track.queryNearest(vx, vz);
            float h = track.getTerrainHeight(vx, vz, &q);
            float ao = q.sample.isAnyBridge ? 1.0f : lerpf(0.74f, 1.0f, smoothstep(kRoadHalfW + 1.0f, kRoadHalfW + 10.0f, q.dist));
            terrG.addVert({vx, h, vz}, {0,1,0}, {(float)gx / 10.0f, (float)gz / 10.0f}, {ao, ao, ao});
        }
    }
    for (int gz = 0; gz < TN; ++gz) {
        for (int gx = 0; gx < TN; ++gx) {
            uint32_t i0 = gz * (TN + 1) + gx;
            terrG.addQuad(i0, i0 + (TN + 1), i0 + (TN + 1) + 1, i0 + 1);
        }
    }
    terrG.computeSmoothNormals();

    // 3b) Build 256x256 RGBA32F world-space terrainHeightTex (height, nx, nz, roadMask) for pure world-space CS-RT!
    {
        std::vector<float> hmap((TN + 1) * (TN + 1) * 4);
        // Actually pack top-left TN x TN -> wait, upload TN x TN using exact vertex heights/normals
        std::vector<float> hm(TN * TN * 4);
        for (int gz = 0; gz < TN; ++gz) {
            for (int gx = 0; gx < TN; ++gx) {
                const auto& v = terrG.data.verts[gz * (TN + 1) + gx];
                TrackQuery q = track.queryNearest(v.px, v.pz);
                float roadMask = (q.dist < kRoadHalfW + 1.2f && !q.sample.isAnyBridge) ? 1.0f : 0.0f;
                // Encoded water mask = 2.0 when under lake/river? No, keep 0..1 roadMask cleanly
                size_t o = (gz * TN + gx) * 4;
                hm[o + 0] = v.py;
                hm[o + 1] = v.nx;
                hm[o + 2] = v.nz;
                hm[o + 3] = roadMask;
            }
        }
        wm.terrainHeightTex = vk.uploadTextureRGBA32F(hm.data(), TN, TN, VK_FORMAT_R32G32B32A32_SFLOAT);
    }

    // 3c) Split 256x256 terrain into 4x4 (64x64 cell) frustum-culled chunks with tight AABBs!
    {
        const int CSZ = TN / 4; // 64
        for (int cz = 0; cz < 4; ++cz) {
            for (int cx = 0; cx < 4; ++cx) {
                MeshData cm;
                cm.verts.reserve((CSZ + 1) * (CSZ + 1));
                cm.indices.reserve(CSZ * CSZ * 6);
                Vec3 bmin{1e9f, 1e9f, 1e9f}, bmax{-1e9f, -1e9f, -1e9f};
                for (int lz = 0; lz <= CSZ; ++lz) {
                    int gz = cz * CSZ + lz;
                    for (int lx = 0; lx <= CSZ; ++lx) {
                        int gx = cx * CSZ + lx;
                        const auto& v = terrG.data.verts[gz * (TN + 1) + gx];
                        cm.verts.push_back(v);
                        bmin.x = std::min(bmin.x, v.px); bmin.y = std::min(bmin.y, v.py); bmin.z = std::min(bmin.z, v.pz);
                        bmax.x = std::max(bmax.x, v.px); bmax.y = std::max(bmax.y, v.py); bmax.z = std::max(bmax.z, v.pz);
                    }
                }
                for (int lz = 0; lz < CSZ; ++lz) {
                    for (int lx = 0; lx < CSZ; ++lx) {
                        uint32_t i0 = lz * (CSZ + 1) + lx;
                        cm.indices.push_back(i0);
                        cm.indices.push_back(i0 + (CSZ + 1));
                        cm.indices.push_back(i0 + (CSZ + 1) + 1);
                        cm.indices.push_back(i0);
                        cm.indices.push_back(i0 + (CSZ + 1) + 1);
                        cm.indices.push_back(i0 + 1);
                    }
                }
                int idx = cz * 4 + cx;
                wm.terrainChunks[idx].mesh = vk.uploadMesh(cm, false);
                wm.terrainChunks[idx].aabbMin = bmin;
                wm.terrainChunks[idx].aabbMax = bmax;
            }
        }
    }

    // 4) Alpine Lake plane
    GeomBuilder lakeG;
    {
        float x0 = kLakeCX - kLakeRX * 1.18f, x1 = kLakeCX + kLakeRX * 1.18f;
        float z0 = kLakeCZ - kLakeRZ * 1.18f, z1 = kLakeCZ + kLakeRZ * 1.18f;
        uint32_t b = 0;
        lakeG.addVert({x0, kLakeY, z0}, {0,1,0}, {0,0}, {1,1,1});
        lakeG.addVert({x1, kLakeY, z0}, {0,1,0}, {1,0}, {1,1,1});
        lakeG.addVert({x1, kLakeY, z1}, {0,1,0}, {1,1}, {1,1,1});
        lakeG.addVert({x0, kLakeY, z1}, {0,1,0}, {0,1}, {1,1,1});
        lakeG.addQuad(b, b+3, b+2, b+1);
    }

    // 5) Winding River water strip flowing cleanly DIRECTLY ACROSS the highway River Ford into the Lake!
    GeomBuilder rivG;
    {
        const int RN = 80;
        const float halfSpan = kRiverHalfW + 24.0f;
        for (int i = 0; i <= RN; ++i) {
            float u = (float)i / RN;
            float rx = lerpf(kRiverXMin - 20.0f, kRiverXMax + 20.0f, u);
            float rz = riverCenterZ(rx);
            rivG.addVert({rx, kLakeY, rz - halfSpan}, {0,1,0}, {u * 10.0f, 0.0f}, {1,1,1});
            rivG.addVert({rx, kLakeY, rz + halfSpan}, {0,1,0}, {u * 10.0f, 1.0f}, {1,1,1});
        }
        for (int i = 0; i < RN; ++i) {
            uint32_t i0 = i * 2;
            rivG.addQuad(i0, i0+1, i0+3, i0+2);
        }
    }

    // 5b) RT Showcase Landmarks: MIRROR PLAZA, upgraded ROCK GALLERY chrome/LED arches, GLASS OVERLOOK viaduct skywalk!
    GeomBuilder chromeG, glassG, glowG;
    for (int i = 0; i < kTrackN; ++i) {
        const auto& a = S[i];
        const auto& b = S[(i + 1) % kTrackN];
        float segL = (b.pos - a.pos).len() * 0.54f;

        // MIRROR PLAZA (frac 0.058..0.116): towering dark mirror-glass pavilions + chrome portal arches + cyan/amber LED strips!
        if (a.frac >= 0.058f && a.frac <= 0.116f) {
            for (float side : {-1.0f, 1.0f}) {
                // Full-height mirror-glass curtain wall reflecting cars, trees & sky
                Vec3 wallC = a.pos + a.right * (side * (kRoadHalfW + 2.35f)) + Vec3{0, 3.1f, 0};
                addOBB(glassG, wallC, a.right, {0,1,0}, a.tan, 0.14f, 3.0f, segL * 0.92f, {0.84f, 0.90f, 0.96f});
                // Vertical chrome mullions every 2 segments
                if (i % 2 == 0) {
                    Vec3 mC = a.pos + a.right * (side * (kRoadHalfW + 2.18f)) + Vec3{0, 3.2f, 0};
                    addOBB(chromeG, mC, a.right, {0,1,0}, a.tan, 0.18f, 3.25f, 0.18f, {0.92f, 0.94f, 0.98f});
                }
                // Warm amber/cyan lower reflecting plinth LED accent strip
                Vec3 ledC = a.pos + a.right * (side * (kRoadHalfW + 2.10f)) + Vec3{0, 0.45f, 0};
                Vec3 ledCol = (side > 0) ? Vec3{0.18f, 0.88f, 1.0f} : Vec3{1.0f, 0.62f, 0.18f};
                addOBB(glowG, ledC, a.right, {0,1,0}, a.tan, 0.06f, 0.08f, segL * 0.95f, ledCol);
            }
            // Sweeping twin-rib polished chrome portal arches spanning over the highway!
            if (i % 5 == 0) {
                for (float side : {-1.0f, 1.0f}) {
                    Vec3 colC = a.pos + a.right * (side * (kRoadHalfW + 1.85f)) + Vec3{0, 4.1f, 0};
                    addOBB(chromeG, colC, a.right, {0,1,0}, a.tan, 0.42f, 4.15f, 0.52f, {0.94f, 0.96f, 1.0f});
                }
                Vec3 spanC = a.pos + Vec3{0, 8.15f, 0};
                addOBB(chromeG, spanC, a.right, {0,1,0}, a.tan, kRoadHalfW + 2.3f, 0.42f, 0.58f, {0.96f, 0.97f, 1.0f});
                addOBB(glowG, spanC - Vec3{0, 0.46f, 0}, a.right, {0,1,0}, a.tan, kRoadHalfW + 1.2f, 0.08f, 0.24f, {0.35f, 0.92f, 1.0f});
            }
        }

        // Upgraded ROCK GALLERY Tunnel: sleek chrome ceiling ribs + continuous cyan/amber LED strips!
        if (a.isTunnel) {
            for (float side : {-1.0f, 1.0f}) {
                Vec3 sLed = a.pos + a.right * (side * (kRoadHalfW + 0.22f)) + Vec3{0, 1.65f, 0};
                Vec3 tCol = (side > 0) ? Vec3{1.0f, 0.58f, 0.16f} : Vec3{0.20f, 0.85f, 1.0f};
                addOBB(glowG, sLed, a.right, {0,1,0}, a.tan, 0.05f, 0.08f, segL * 0.96f, tCol);
            }
            if (i % 3 == 0) {
                Vec3 archC = a.pos + Vec3{0, 6.18f, 0};
                addOBB(chromeG, archC, a.right, {0,1,0}, a.tan, kRoadHalfW + 0.5f, 0.18f, 0.26f, {0.92f, 0.94f, 0.98f});
                addOBB(glowG, archC - Vec3{0, 0.20f, 0}, a.right, {0,1,0}, a.tan, kRoadHalfW - 1.2f, 0.05f, 0.12f, {1.0f, 0.82f, 0.45f});
            }
        }

        // GLASS OVERLOOK (frac 0.808..0.878 on the Alpine Lake Viaduct): panoramic mirror glass panels + chrome arches!
        if (a.frac >= 0.808f && a.frac <= 0.878f) {
            Vec3 panL = a.pos + a.right * -(kRoadHalfW + 0.95f) + Vec3{0, 1.45f, 0};
            Vec3 panR = a.pos + a.right *  (kRoadHalfW + 0.95f) + Vec3{0, 1.45f, 0};
            addOBB(glassG, panL, a.right, {0,1,0}, a.tan, 0.08f, 0.95f, segL * 0.90f, {0.14f, 0.20f, 0.28f});
            addOBB(glassG, panR, a.right, {0,1,0}, a.tan, 0.08f, 0.95f, segL * 0.90f, {0.14f, 0.20f, 0.28f});
            if (i % 6 == 0) {
                for (float side : {-1.0f, 1.0f}) {
                    Vec3 cPil = a.pos + a.right * (side * (kRoadHalfW + 1.05f)) + Vec3{0, 3.85f, 0};
                    addOBB(chromeG, cPil, a.right, {0,1,0}, a.tan, 0.28f, 3.85f, 0.34f, {0.95f, 0.96f, 1.0f});
                }
                Vec3 beam = a.pos + Vec3{0, 7.65f, 0};
                addOBB(chromeG, beam, a.right, {0,1,0}, a.tan, kRoadHalfW + 1.4f, 0.26f, 0.36f, {0.95f, 0.96f, 1.0f});
                addOBB(glowG, beam - Vec3{0, 0.30f, 0}, a.right, {0,1,0}, a.tan, kRoadHalfW, 0.06f, 0.14f, {1.0f, 0.72f, 0.24f});
            }
        }
    }

    // 5c) New Showcase Districts: OFF-ROAD JUNGLE, ALPINE AIRPORT & APEX CITY!
    GeomBuilder jungleRoadG, airportRunwayG, airportApronG, cityFacadeG, cityPlazaG;
    auto addTexturedOBB = [](GeomBuilder& g, const Vec3& center, const Vec3& ax, const Vec3& ay, const Vec3& az,
                             float hx, float hy, float hz, const Vec3& c, float uScale, float vScale) {
        auto emitFace = [&](const Vec3& n, const Vec3& p0, const Vec3& p1, const Vec3& p2, const Vec3& p3, float fw, float fh) {
            uint32_t q = (uint32_t)g.data.verts.size();
            float us = fw * uScale, vs = fh * vScale;
            g.addVert(p0, n, {0,0}, c); g.addVert(p1, n, {us,0}, c);
            g.addVert(p2, n, {us,vs}, c); g.addVert(p3, n, {0,vs}, c);
            g.addQuad(q, q+1, q+2, q+3);
        };
        // Enforce right-handed (ax, ay, bz) basis so all 6 faces wind outward CCW (det=+1)
        Vec3 bz = (Vec3::dot(Vec3::cross(ax, ay), az) < 0.0f) ? (az * -1.0f) : az;
        Vec3 X = ax * hx, Y = ay * hy, Z = bz * hz;
        emitFace(ax,         center+X-Y+Z, center+X-Y-Z, center+X+Y-Z, center+X+Y+Z, hz*2, hy*2);
        emitFace(ax * -1.0f, center-X-Y-Z, center-X-Y+Z, center-X+Y+Z, center-X+Y-Z, hz*2, hy*2);
        emitFace(ay,         center-X+Y+Z, center+X+Y+Z, center+X+Y-Z, center-X+Y-Z, hx*2, hz*2);
        emitFace(ay * -1.0f, center-X-Y-Z, center+X-Y-Z, center+X-Y+Z, center-X-Y+Z, hx*2, hz*2);
        emitFace(bz,         center-X-Y+Z, center+X-Y+Z, center+X+Y+Z, center-X+Y+Z, hx*2, hy*2);
        emitFace(bz * -1.0f, center+X-Y-Z, center-X-Y-Z, center-X+Y-Z, center+X+Y-Z, hx*2, hy*2);
    };
    auto addAirliner = [&](const Vec3& base, const Vec3& fwd, const Vec3& right, const Vec3& up) {
        // Sleek twin-jet airliner (~28m long, ~26m wingspan) parked cleanly on apron!
        addTexturedOBB(cityPlazaG, base + up * 3.0f, right, up, fwd, 1.85f, 1.95f, 12.5f, {0.94f, 0.95f, 0.98f}, 0.1f, 0.1f);
        // Tapered nose cone & tail cone
        addOBB(cityPlazaG, base + up * 2.7f + fwd * 13.8f, right, up, fwd, 1.35f, 1.35f, 2.2f, {0.92f, 0.94f, 0.97f});
        addOBB(glassG,     base + up * 3.65f + fwd * 13.5f, right, up, fwd, 1.05f, 0.42f, 1.1f, {0.10f, 0.18f, 0.28f});
        addOBB(cityPlazaG, base + up * 3.3f - fwd * 13.8f, right, up, fwd, 1.15f, 1.25f, 2.6f, {0.90f, 0.92f, 0.96f});
        // Swept main wings
        for (float s : {-1.0f, 1.0f}) {
            Vec3 wDir = (right * s - fwd * 0.36f).normalized();
            Vec3 wTan = Vec3::cross(up, wDir).normalized();
            addOBB(chromeG, base + up * 2.25f + right * (s * 7.2f) - fwd * 1.4f, wDir, up, wTan, 6.8f, 0.18f, 1.65f, {0.88f, 0.91f, 0.95f});
            // Turbofan engine pod under wing
            addOBB(chromeG, base + up * 1.45f + right * (s * 4.4f) + fwd * 0.35f, right, up, fwd, 0.85f, 0.85f, 1.9f, {0.72f, 0.76f, 0.82f});
            addOBB(glowG,   base + up * 2.25f + right * (s * 13.5f) - fwd * 3.7f, right, up, fwd, 0.22f, 0.22f, 0.22f, s > 0 ? Vec3{0.18f, 1.0f, 0.36f} : Vec3{1.0f, 0.18f, 0.12f});
            // Horizontal stabilizer
            addOBB(chromeG, base + up * 3.4f + right * (s * 3.1f) - fwd * 14.5f, wDir, up, wTan, 2.8f, 0.14f, 0.95f, {0.88f, 0.91f, 0.95f});
        }
        // Vertical tail fin (cyan/amber alpine airline livery!)
        addOBB(cityPlazaG, base + up * 6.5f - fwd * 14.2f, right, up, fwd, 0.22f, 3.2f, 2.4f, {0.14f, 0.56f, 0.92f});
        addOBB(glowG,      base + up * 9.8f - fwd * 15.2f, right, up, fwd, 0.22f, 0.22f, 0.22f, {1.0f, 0.66f, 0.16f});
        // Landing gear struts
        for (Vec3 gp : {base + fwd * 10.5f, base + right * -2.2f - fwd * 1.2f, base + right * 2.2f - fwd * 1.2f}) {
            addOBB(chromeG, gp + up * 0.85f, right, up, fwd, 0.22f, 0.85f, 0.22f, {0.28f, 0.30f, 0.34f});
        }
        wm.extraProxies.push_back({base + up * 3.0f, {2.0f, 2.1f, 13.0f}, fwd, {0.92f, 0.94f, 0.98f}, 0.18f, 0.65f, 5.0f});
    };

    uint32_t cityRng = 91823u;
    auto cRand = [&]() { cityRng = cityRng * 1664525u + 1013904223u; return (float)(cityRng & 0xFFFFFFu) / (float)0x1000000u; };

    // A) Muddy Off-Road Jungle Rally Trail overlay + Mossy Temple Ruin Arches!
    for (int i = 0; i < kTrackN; ++i) {
        const auto& a = S[i];
        const auto& b = S[(i + 1) % kTrackN];
        if (!a.isJungle && !b.isJungle) continue;
        float v0 = a.s / 14.0f, v1 = (i + 1 == kTrackN ? track.totalLen : b.s) / 14.0f;
        uint32_t q = (uint32_t)jungleRoadG.data.verts.size();
        jungleRoadG.addVert(a.pos + a.right * -kRoadHalfW + Vec3{0, 0.03f, 0}, a.up, {0, v0}, {1,1,1});
        jungleRoadG.addVert(a.pos + a.right *  kRoadHalfW + Vec3{0, 0.03f, 0}, a.up, {1, v0}, {1,1,1});
        jungleRoadG.addVert(b.pos + b.right *  kRoadHalfW + Vec3{0, 0.03f, 0}, b.up, {1, v1}, {1,1,1});
        jungleRoadG.addVert(b.pos + b.right * -kRoadHalfW + Vec3{0, 0.03f, 0}, b.up, {0, v1}, {1,1,1});
        jungleRoadG.addQuad(q, q+1, q+2, q+3);

        // Weathered mossy ruin stone arches + wooden trail bollards across the jungle!
        if (a.isJungle && i % 16 == 4) {
            for (float s : {-1.0f, 1.0f}) {
                Vec3 pil = a.pos + a.right * (s * (kRoadHalfW + 1.85f)) + Vec3{0, 4.2f, 0};
                addOBB(cityPlazaG, pil, a.right, {0,1,0}, a.tan, 1.15f, 4.3f, 1.25f, {0.36f, 0.42f, 0.30f});
            }
            addOBB(cityPlazaG, a.pos + Vec3{0, 8.6f, 0}, a.right, {0,1,0}, a.tan, kRoadHalfW + 3.0f, 0.95f, 1.45f, {0.38f, 0.45f, 0.32f});
            addOBB(glowG,      a.pos + Vec3{0, 7.62f, 0}, a.right, {0,1,0}, a.tan, 3.2f, 0.14f, 0.25f, {1.0f, 0.72f, 0.22f});
        }
    }

    // B) Alpine International Airport: Runway overlay, flat concrete apron, Glass Terminal, ATC Tower, Hangar & 2 Parked Airliners!
    for (int i = 0; i < kTrackN; ++i) {
        const auto& a = S[i];
        const auto& b = S[(i + 1) % kTrackN];
        if (a.isAirport || b.isAirport) {
            float v0 = a.s / 24.0f, v1 = (i + 1 == kTrackN ? track.totalLen : b.s) / 24.0f;
            uint32_t q = (uint32_t)airportRunwayG.data.verts.size();
            airportRunwayG.addVert(a.pos + a.right * -kRoadHalfW + Vec3{0, 0.032f, 0}, a.up, {0, v0}, {1,1,1});
            airportRunwayG.addVert(a.pos + a.right *  kRoadHalfW + Vec3{0, 0.032f, 0}, a.up, {1, v0}, {1,1,1});
            airportRunwayG.addVert(b.pos + b.right *  kRoadHalfW + Vec3{0, 0.032f, 0}, b.up, {1, v1}, {1,1,1});
            airportRunwayG.addVert(b.pos + b.right * -kRoadHalfW + Vec3{0, 0.032f, 0}, b.up, {0, v1}, {1,1,1});
            airportRunwayG.addQuad(q, q+1, q+2, q+3);

            // Wide glowing blue/amber taxiway edge lights along airport section!
            if (a.isAirport && i % 4 == 0) {
                for (float s : {-1.0f, 1.0f}) {
                    Vec3 lp = a.pos + a.right * (s * (kRoadHalfW + 0.65f)) + Vec3{0, 0.42f, 0};
                    addOBB(glowG, lp, a.right, {0,1,0}, a.tan, 0.14f, 0.18f, 0.14f, s > 0 ? Vec3{0.20f, 0.72f, 1.0f} : Vec3{1.0f, 0.72f, 0.16f});
                }
            }
        }
    }
    {
        TrackSample ap = track.sampleAtS(0.398f * track.totalLen);
        float outSign = (ap.right.x * ap.pos.x + ap.right.z * ap.pos.z) >= 0 ? 1.0f : -1.0f;
        Vec3 apOut = ap.right * outSign;
        Vec3 apUp{0, 1, 0};
        // Wide flat concrete apron slab flush at road level beside the highway
        Vec3 apronC = ap.pos + apOut * 36.0f + Vec3{0, -0.08f, 0};
        addTexturedOBB(airportApronG, apronC, apOut, apUp, ap.tan, 26.0f, 0.14f, 74.0f, {0.95f, 0.96f, 0.98f}, 0.04f, 0.035f);
        // Glass Airport Terminal Building facing the road (huge RT/PT reflection wall!)
        Vec3 termC = ap.pos - apOut * 22.0f + Vec3{0, 6.0f, 0};
        addTexturedOBB(cityFacadeG, termC, apOut, apUp, ap.tan, 9.5f, 6.0f, 28.0f, {0.90f, 0.95f, 1.0f}, 0.055f, 0.08f);
        addOBB(glassG, termC + apOut * 9.6f, apOut, apUp, ap.tan, 0.18f, 5.2f, 26.5f, {0.72f, 0.86f, 0.96f});
        addOBB(chromeG, termC + apUp * 6.4f, apOut, apUp, ap.tan, 12.2f, 0.65f, 30.5f, {0.95f, 0.96f, 1.0f});
        addOBB(glowG, termC + apOut * 11.8f + apUp * 5.8f, apOut, apUp, ap.tan, 0.18f, 0.25f, 28.0f, {0.22f, 0.88f, 1.0f});
        wm.extraProxies.push_back({termC, {9.8f, 6.2f, 28.5f}, ap.tan, {0.72f, 0.86f, 0.96f}, 0.05f, 0.90f, 4.0f});

        // Tall ATC Control Tower with cantilevered glass observation cab + pulsing red/amber beacon
        Vec3 towBase = ap.pos - apOut * 24.0f + ap.tan * 38.0f;
        addOBB(cityPlazaG, towBase + apUp * 16.0f, apOut, apUp, ap.tan, 2.8f, 16.0f, 2.8f, {0.82f, 0.84f, 0.88f});
        addOBB(glassG,     towBase + apUp * 34.5f, apOut, apUp, ap.tan, 5.4f, 2.6f, 5.4f, {0.66f, 0.86f, 0.96f});
        addOBB(chromeG,    towBase + apUp * 37.5f, apOut, apUp, ap.tan, 6.2f, 0.45f, 6.2f, {0.94f, 0.96f, 1.0f});
        addOBB(glowG,      towBase + apUp * 40.2f, apOut, apUp, ap.tan, 0.55f, 0.55f, 0.55f, {1.0f, 0.22f, 0.18f});
        wm.extraProxies.push_back({towBase + apUp * 19.0f, {5.4f, 19.0f, 5.4f}, ap.tan, {0.80f, 0.86f, 0.92f}, 0.08f, 0.85f, 4.0f});

        // Curved-roof steel Maintenance Hangar
        Vec3 hanC = ap.pos + apOut * 48.0f - ap.tan * 36.0f;
        addOBB(cityPlazaG, hanC + apUp * 6.5f, apOut, apUp, ap.tan, 12.0f, 6.5f, 16.0f, {0.72f, 0.75f, 0.80f});
        addOBB(chromeG,    hanC + apUp * 13.4f, apOut, apUp, ap.tan, 13.0f, 0.85f, 16.8f, {0.88f, 0.90f, 0.94f});
        addOBB(glowG,      hanC - apOut * 12.1f + apUp * 11.8f, apOut, apUp, ap.tan, 0.16f, 0.22f, 14.0f, {1.0f, 0.70f, 0.18f});

        // Two parked sleek commercial Airliners right beside the runway!
        addAirliner(ap.pos + apOut * 34.0f + ap.tan * 20.0f, ap.tan, apOut, apUp);
        addAirliner(ap.pos + apOut * 36.0f - ap.tan * 18.0f, (ap.tan * -0.92f + apOut * -0.39f).normalized(),
                    Vec3::cross(apUp, (ap.tan * -0.92f + apOut * -0.39f).normalized()).normalized(), apUp);
    }

    // C) Apex City Metropolis: raised granite sidewalks, glass lobbies, setback skyscrapers, elevated skybridge,
    //    animated neon video billboards, vertical blade signs, bus shelters, traffic gantries, bollards & rooftop HVAC/dishes!
    GeomBuilder cityBillboardG;
    for (int i = 0; i < kTrackN; ++i) {
        const auto& a = S[i];
        if (!a.isCity) continue;
        // Raised granite sidewalks along both sides of the city boulevard
        for (float side : {-1.0f, 1.0f}) {
            Vec3 swC = a.pos + a.right * (side * (kRoadHalfW + 3.4f)) + Vec3{0, 0.14f, 0};
            addOBB(cityPlazaG, swC, a.right, {0,1,0}, a.tan, 2.5f, 0.18f, 3.6f, {0.58f, 0.60f, 0.64f});
            // Glowing roadside bollards every 4 segments
            if (i % 4 == 0) {
                Vec3 bp = a.pos + a.right * (side * (kRoadHalfW + 1.25f)) + Vec3{0, 0.58f, 0};
                addOBB(chromeG, bp, a.right, {0,1,0}, a.tan, 0.10f, 0.42f, 0.10f, {0.42f, 0.46f, 0.52f});
                addOBB(glowG, bp + Vec3{0, 0.36f, 0}, a.right, {0,1,0}, a.tan, 0.11f, 0.08f, 0.11f,
                       side > 0 ? Vec3{0.20f, 0.88f, 1.0f} : Vec3{1.0f, 0.62f, 0.16f});
            }
        }
    }
    for (int i = 0; i < kTrackN; i += 4) {
        const auto& a = S[i];
        if (!a.isCity) continue;
        for (float side : {-1.0f, 1.0f}) {
            if (cRand() < 0.14f) continue;
            float distOut = kRoadHalfW + 10.5f + cRand() * 14.0f;
            float bw = 7.5f + cRand() * 5.8f;
            float bd = 8.0f + cRand() * 6.5f;
            float bh = 18.0f + std::pow(cRand(), 0.85f) * 44.0f;
            if (i % 12 == 0) bh += 24.0f; // hero skyline spires!
            Vec3 bPos = a.pos + a.right * (side * (distOut + bw));
            Vec3 tint = (cRand() > 0.5f) ? Vec3{0.84f, 0.91f, 0.98f} : Vec3{0.94f, 0.90f, 0.86f};
            // Ground floor solid structural podium + 4 stone colonnade corner pillars framing the glossy mirror-glass lobby!
            addOBB(cityPlazaG, bPos + Vec3{0, 3.4f, 0}, a.right, {0,1,0}, a.tan, bw - 0.15f, 3.4f, bd - 0.15f, {0.20f, 0.22f, 0.26f});
            addOBB(cityPlazaG, bPos + Vec3{0, 6.85f, 0}, a.right, {0,1,0}, a.tan, bw + 0.35f, 0.32f, bd + 0.35f, {0.30f, 0.33f, 0.38f});
            for (float sx : {-1.0f, 1.0f}) {
                for (float sz : {-1.0f, 1.0f}) {
                    Vec3 cp = bPos + a.right * (sx * (bw + 0.05f)) + a.tan * (sz * (bd + 0.05f)) + Vec3{0, 3.4f, 0};
                    addOBB(cityPlazaG, cp, a.right, {0,1,0}, a.tan, 0.58f, 3.45f, 0.58f, {0.28f, 0.31f, 0.36f});
                }
            }
            addOBB(glassG, bPos + Vec3{0, 3.35f, 0}, a.right, {0,1,0}, a.tan, bw + 0.08f, 3.1f, bd + 0.08f, {0.42f, 0.52f, 0.64f});
            addOBB(chromeG, bPos + a.right * (-side * (bw + 1.15f)) + Vec3{0, 4.15f, 0}, a.right, {0,1,0}, a.tan, 1.35f, 0.14f, bd * 0.72f, {0.26f, 0.30f, 0.36f});
            addOBB(glowG,   bPos + a.right * (-side * (bw + 2.38f)) + Vec3{0, 4.02f, 0}, a.right, {0,1,0}, a.tan, 0.08f, 0.07f, bd * 0.68f,
                   side > 0 ? Vec3{0.18f, 0.88f, 1.0f} : Vec3{1.0f, 0.58f, 0.18f});
            // Main textured skyscraper shaft (matMode 6 parallax + animated office windows!)
            addTexturedOBB(cityFacadeG, bPos + Vec3{0, 6.8f + bh * 0.5f, 0}, a.right, {0,1,0}, a.tan,
                           bw, bh * 0.5f, bd, tint, 0.058f, 0.045f);
            // Vertical glowing animated neon blade sign jutting toward the boulevard!
            Vec3 neon = (side > 0) ? ((i % 8 == 0) ? Vec3{0.18f, 0.92f, 1.0f} : Vec3{1.0f, 0.60f, 0.18f})
                                   : ((i % 8 == 0) ? Vec3{1.0f, 0.26f, 0.72f} : Vec3{0.30f, 0.96f, 0.74f});
            if (i % 8 == 0 || cRand() > 0.42f) {
                float signH = 5.5f + cRand() * 6.5f;
                Vec3 sPos = bPos + a.right * (-side * (bw + 1.85f)) + Vec3{0, 10.5f + signH * 0.65f, 0};
                addTexturedOBB(cityBillboardG, sPos, a.right, {0,1,0}, a.tan, 0.24f, signH * 0.5f, 1.35f, neon, 0.35f, 0.14f);
                wm.extraProxies.push_back({sPos, {0.4f, signH * 0.5f, 1.4f}, a.tan, neon * 1.4f, 0.1f, 0.0f, 6.0f});
            }
            // Setback upper tier + crown LED trim + rooftop HVAC chillers & antennas!
            float topY = 6.8f + bh;
            addOBB(cityPlazaG, bPos + Vec3{0, topY + 0.65f, 0}, a.right, {0,1,0}, a.tan, bw + 0.35f, 0.65f, bd + 0.35f, {0.36f, 0.40f, 0.46f});
            addOBB(glowG, bPos + Vec3{0, topY + 1.35f, 0} + a.right * (-side * bw), a.right, {0,1,0}, a.tan, 0.24f, 0.38f, bd, neon * 1.4f);
            // Twin rooftop HVAC units
            addOBB(cityPlazaG, bPos + a.right * (side * bw * 0.35f) + Vec3{0, topY + 2.0f, 0}, a.right, {0,1,0}, a.tan, 1.8f, 0.85f, 2.2f, {0.48f, 0.50f, 0.54f});
            if (bh > 42.0f) {
                addTexturedOBB(cityFacadeG, bPos + Vec3{0, topY + 6.5f, 0}, a.right, {0,1,0}, a.tan, bw * 0.62f, 5.2f, bd * 0.62f, tint, 0.06f, 0.05f);
                addOBB(chromeG, bPos + Vec3{0, topY + 17.5f, 0}, a.right, {0,1,0}, a.tan, 0.30f, 6.2f, 0.30f, {0.92f, 0.95f, 1.0f});
                addOBB(glowG, bPos + Vec3{0, topY + 23.8f, 0}, a.right, {0,1,0}, a.tan, 0.52f, 0.52f, 0.52f, {1.4f, 0.22f, 0.16f});
                // Illuminated helipad edge trim ring on tall towers
                addOBB(glowG, bPos + Vec3{0, topY + 12.1f, 0}, a.right, {0,1,0}, a.tan, 2.8f, 0.08f, 2.8f, {0.98f, 0.72f, 0.14f});
            }
            wm.extraProxies.push_back({bPos + Vec3{0, (6.8f + bh) * 0.5f, 0}, {bw, (6.8f + bh) * 0.5f, bd}, a.tan, tint * 0.78f, 0.08f, 0.85f, 4.0f});

            // Modern Glass Bus Shelter + glowing video ad kiosk on alternating blocks
            if (i % 12 == 4) {
                Vec3 shP = a.pos + a.right * (side * (kRoadHalfW + 3.85f));
                addOBB(chromeG, shP + Vec3{0, 2.55f, 0}, a.right, {0,1,0}, a.tan, 1.25f, 0.10f, 3.2f, {0.82f, 0.86f, 0.90f});
                addOBB(glassG,  shP + a.right * (side * 1.15f) + Vec3{0, 1.35f, 0}, a.right, {0,1,0}, a.tan, 0.06f, 1.15f, 3.0f, {0.72f, 0.86f, 0.96f});
                addTexturedOBB(cityBillboardG, shP + a.tan * 3.05f + Vec3{0, 1.35f, 0}, a.right, {0,1,0}, a.tan, 0.92f, 1.10f, 0.08f, neon, 0.5f, 0.5f);
            }
        }
        // Overhead highway neon gantry + animated LED video billboard + traffic-signal pods!
        if (i % 16 == 0) {
            addOBB(chromeG, a.pos + Vec3{0, 8.8f, 0}, a.right, {0,1,0}, a.tan, kRoadHalfW + 2.8f, 0.55f, 0.80f, {0.86f, 0.90f, 0.96f});
            addTexturedOBB(cityBillboardG, a.pos + Vec3{0, 9.85f, 0}, a.right, {0,1,0}, a.tan, 6.2f, 1.35f, 0.25f,
                           (i % 32 == 0) ? Vec3{0.16f, 0.92f, 1.0f} : Vec3{1.0f, 0.34f, 0.72f}, 0.08f, 0.35f);
            addOBB(glowG, a.pos + Vec3{0, 8.15f, 0}, a.right, {0,1,0}, a.tan, kRoadHalfW - 0.8f, 0.14f, 0.24f, {0.20f, 0.92f, 1.0f});
            // Twin side-columns & glowing red/amber/green signal heads
            for (float s : {-1.0f, 1.0f}) {
                addOBB(chromeG, a.pos + a.right * (s * (kRoadHalfW + 2.3f)) + Vec3{0, 4.5f, 0}, a.right, {0,1,0}, a.tan, 0.38f, 4.5f, 0.38f, {0.68f, 0.72f, 0.78f});
                addOBB(glowG,   a.pos + a.right * (s * 4.2f) + Vec3{0, 7.62f, 0}, a.right, {0,1,0}, a.tan, 0.26f, 0.26f, 0.24f, s > 0 ? Vec3{0.20f, 1.0f, 0.44f} : Vec3{1.0f, 0.72f, 0.12f});
            }
            wm.extraProxies.push_back({a.pos + Vec3{0, 9.5f, 0}, {6.2f, 1.4f, 0.6f}, a.tan, {0.22f, 0.92f, 1.0f}, 0.1f, 0.0f, 6.0f});
        }
        // Elevated Glass Skybridge spanning across the highway connecting hero skyscrapers!
        if (i % 24 == 12) {
            Vec3 sbC = a.pos + Vec3{0, 18.8f, 0};
            addOBB(chromeG, sbC + Vec3{0, -1.65f, 0}, a.right, {0,1,0}, a.tan, kRoadHalfW + 18.5f, 0.35f, 2.8f, {0.82f, 0.86f, 0.92f});
            addOBB(glassG,  sbC + Vec3{0,  0.10f, 0}, a.right, {0,1,0}, a.tan, kRoadHalfW + 18.5f, 1.45f, 2.55f, {0.68f, 0.86f, 0.98f});
            addOBB(chromeG, sbC + Vec3{0,  1.65f, 0}, a.right, {0,1,0}, a.tan, kRoadHalfW + 18.5f, 0.28f, 2.8f, {0.86f, 0.90f, 0.96f});
            addOBB(glowG,   sbC + Vec3{0, -1.96f, 0}, a.right, {0,1,0}, a.tan, kRoadHalfW + 12.0f, 0.12f, 0.45f, {1.0f, 0.36f, 0.74f});
            wm.extraProxies.push_back({sbC, {kRoadHalfW + 12.0f, 1.8f, 2.8f}, a.tan, {0.72f, 0.86f, 0.98f}, 0.05f, 0.90f, 4.0f});
        }
    }

    // 6) Checkpoint glowing arch quad
    GeomBuilder gateG;
    gateG.addVert({-kRoadHalfW, 0.0f, 0.0f}, {0,0,1}, {0,0}, {1,1,1});
    gateG.addVert({ kRoadHalfW, 0.0f, 0.0f}, {0,0,1}, {1,0}, {1,1,1});
    gateG.addVert({ kRoadHalfW, 9.5f, 0.0f}, {0,0,1}, {1,1}, {1,1,1});
    gateG.addVert({-kRoadHalfW, 9.5f, 0.0f}, {0,0,1}, {0,1}, {1,1,1});
    gateG.addQuad(0, 1, 2, 3);

    for (int i = 0; i < 8; ++i) {
        TrackSample sp = track.sampleAtS(((float)i / 8.0f) * track.totalLen);
        wm.checkpoints.push_back({sp.pos, std::atan2(sp.tan.x, sp.tan.z)});
    }

    // 7) Real 3D Architectural Buildings (House, Stone Atelier, Russian Apartment) placed safely off-road!
    GeomBuilder propsG;
    if (io) {
        auto loadProp = [&](const char* rel, MeshData& out) -> bool {
            std::vector<uint8_t> pb;
            if (!io->readBinaryAsset(rel, pb) && !io->readBinaryAsset(std::string("src/main/assets/") + rel, pb)) return false;
            if (pb.size() < 16 || std::memcmp(pb.data(), "APXP", 4) != 0) return false;
            uint32_t vc = 0, ic = 0;
            std::memcpy(&vc, pb.data() + 8, 4); std::memcpy(&ic, pb.data() + 12, 4);
            size_t vb = (size_t)vc * 28, ib = (size_t)ic * 4;
            if (vc == 0 || ic < 3 || 16 + vb + ib > pb.size()) return false;
            out.verts.resize(vc);
            for (uint32_t i = 0; i < vc; ++i) {
                const uint8_t* p = pb.data() + 16 + (size_t)i * 28;
                float f[6]; std::memcpy(f, p, 24);
                out.verts[i] = {f[0],f[1],f[2],f[3],f[4],f[5], 0.0f,0.0f, p[24]/255.0f,p[25]/255.0f,p[26]/255.0f};
            }
            out.indices.resize(ic);
            std::memcpy(out.indices.data(), pb.data() + 16 + vb, ib);
            return true;
        };
        auto stampProp = [&](const MeshData& src, Vec3 pos, float yaw, float sc) {
            if (src.verts.empty() || src.indices.empty()) return;
            uint32_t base = (uint32_t)propsG.data.verts.size();
            float cy = std::cos(yaw), sy = std::sin(yaw);
            for (const auto& v : src.verts) {
                float x = v.px * sc, y = v.py * sc, z = v.pz * sc;
                propsG.data.verts.push_back({
                    pos.x + cy*x + sy*z, pos.y + y, pos.z - sy*x + cy*z,
                    cy*v.nx + sy*v.nz, v.ny, -sy*v.nx + cy*v.nz,
                    0.0f, 0.0f, v.r, v.g, v.b
                });
            }
            for (uint32_t id : src.indices) propsG.data.indices.push_back(base + id);
        };
        MeshData mHouse, mAtelier, mApt;
        bool hasH = loadProp("models/props/house_1.apxprop", mHouse);
        bool hasA = loadProp("models/props/stone_atelier.apxprop", mAtelier);
        bool hasR = loadProp("models/props/russian_apt.apxprop", mApt);
        auto placeAlong = [&](const MeshData& m, float frac, float side, float offsetOut, float yawAdd, float sc) {
            if (m.indices.empty()) return;
            TrackSample sp = track.sampleAtS(frac * track.totalLen);
            Vec3 p = sp.pos + sp.right * (side * (kRoadHalfW + offsetOut));
            if (track.isNearSubRoute(p.x, p.z, 18.0f)) return;
            float gy = track.getTerrainHeight(p.x, p.z);
            if (gy < kLakeY + 1.0f) return;
            p.y = gy - 0.35f;
            float yaw = std::atan2(sp.tan.x, sp.tan.z) + yawAdd;
            stampProp(m, p, yaw, sc);
        };
        // Alpine Village chalets & shops near Start Straight, Foothills & Lakefront
        if (hasH) {
            for (float f : {0.025f, 0.145f, 0.255f, 0.725f, 0.945f}) {
                placeAlong(mHouse, f,  1.0f, 22.0f, -kPi * 0.5f, 1.05f);
                placeAlong(mHouse, f + 0.012f, -1.0f, 24.0f, kPi * 0.5f, 0.95f);
            }
        }
        if (hasA) {
            for (float f : {0.042f, 0.220f, 0.585f, 0.918f}) {
                placeAlong(mAtelier, f, 1.0f, 25.0f, -kPi * 0.5f, 1.0f);
            }
        }
        // Real Russian Apartment residential towers flanking Apex City approaches!
        if (hasR) {
            for (float f : {0.595f, 0.635f, 0.675f, 0.705f}) {
                placeAlong(mApt, f, -1.0f, 34.0f, kPi * 0.5f, 1.0f);
                placeAlong(mApt, f + 0.018f, 1.0f, 36.0f, -kPi * 0.5f, 1.08f);
            }
        }
        // ---- ALPINE_WATERFALL_AND_RAMPS: 6 Stunt Jump Ramps + Cascading Cliff Waterfall ----
        // 1) 6 Approachable Stunt Jump Ramps placed cleanly on wide scenic road shoulders!
        for (float rf : {0.075f, 0.195f, 0.365f, 0.515f, 0.775f, 0.885f}) {
            TrackSample sp = track.sampleAtS(rf * track.totalLen);
            if (sp.isAnyBridge || sp.isTunnel) continue;
            Vec3 baseP = sp.pos + sp.right * (kRoadHalfW + 2.8f);
            if (track.isNearSubRoute(baseP.x, baseP.z, 14.0f)) continue;
            float gy = track.getTerrainHeight(baseP.x, baseP.z);
            if (gy < kLakeY + 0.6f) continue;
            baseP.y = std::max(gy, sp.pos.y) + 0.05f;
            Vec3 rFwd = sp.tan;
            Vec3 rUp  = Vec3{0.0f, 1.0f, 0.0f};
            // Sloped 18-degree launch deck + steel support truss + glowing amber edge strips!
            Vec3 tiltFwd = (rFwd * 0.951f + rUp * 0.309f).normalized();
            Vec3 tiltUp  = Vec3::cross(sp.right, tiltFwd).normalized();
            if (tiltUp.y < 0.0f) tiltUp = tiltUp * -1.0f;
            Vec3 deckC = baseP + rFwd * 5.0f + Vec3{0.0f, 1.45f, 0.0f};
            addOBB(propsG, deckC, sp.right, tiltUp, tiltFwd, 2.5f, 0.18f, 5.2f, {0.26f, 0.28f, 0.32f});
            addOBB(propsG, baseP + rFwd * 9.2f + Vec3{0.0f, 1.45f, 0.0f}, sp.right, rUp, rFwd, 2.4f, 1.45f, 0.45f, {0.42f, 0.36f, 0.28f});
            addOBB(glowG,  deckC + sp.right * 2.45f + tiltUp * 0.20f, sp.right, tiltUp, tiltFwd, 0.12f, 0.08f, 5.1f, {1.1f, 0.72f, 0.12f});
            addOBB(glowG,  deckC - sp.right * 2.45f + tiltUp * 0.20f, sp.right, tiltUp, tiltFwd, 0.12f, 0.08f, 5.1f, {1.1f, 0.72f, 0.12f});
        }
        // 2) Dramatic Cascading Alpine Waterfall pouring down cliff face into River headwaters!
        {
            float wfX = 565.0f;
            float wfZ = riverCenterZ(wfX) - 22.0f;
            float wfBaseY = kLakeY + 0.2f;
            float wfH = 34.0f;
            Vec3 wRight{1,0,0}, wUp{0,1,0}, wFwd{0,0,1};
            // Dark wet granite cliff backing behind waterfall
            addOBB(propsG, {wfX, wfBaseY + wfH * 0.5f, wfZ - 3.6f}, wRight, wUp, wFwd, 12.0f, wfH * 0.55f, 4.5f, {0.22f, 0.24f, 0.26f});
            addOBB(propsG, {wfX - 11.5f, wfBaseY + wfH * 0.42f, wfZ - 1.2f}, wRight, wUp, wFwd, 4.8f, wfH * 0.45f, 3.8f, {0.26f, 0.27f, 0.28f});
            addOBB(propsG, {wfX + 11.5f, wfBaseY + wfH * 0.42f, wfZ - 1.2f}, wRight, wUp, wFwd, 4.8f, wfH * 0.45f, 3.8f, {0.26f, 0.27f, 0.28f});
            // Multi-ribbon luminous cascading white-cyan water falls + foamy plunge pool mist!
            addOBB(glowG,  {wfX, wfBaseY + wfH * 0.5f, wfZ + 0.6f}, wRight, wUp, wFwd, 6.2f, wfH * 0.50f, 0.55f, {0.82f, 0.96f, 1.05f});
            addOBB(glowG,  {wfX - 3.2f, wfBaseY + wfH * 0.48f, wfZ + 1.15f}, wRight, wUp, wFwd, 1.8f, wfH * 0.48f, 0.35f, {0.98f, 1.02f, 1.12f});
            addOBB(glowG,  {wfX + 3.4f, wfBaseY + wfH * 0.46f, wfZ + 1.15f}, wRight, wUp, wFwd, 1.6f, wfH * 0.46f, 0.35f, {0.95f, 1.02f, 1.10f});
            addOBB(glowG,  {wfX, wfBaseY + 1.2f, wfZ + 3.2f}, wRight, wUp, wFwd, 9.5f, 1.2f, 4.2f, {0.88f, 0.96f, 1.04f});
        }
        if (!propsG.data.indices.empty()) {
            APEX_LOGI("Placed real 3D buildings (%zu tris combined)", propsG.data.indices.size()/3);
        }
    }
    const bool kc = vk.rtSupported;
    wm.propsMesh = vk.uploadMesh(propsG.data, false);
    wm.terrainMesh = vk.uploadMesh(terrG.data, kc);
    wm.roadMesh = vk.uploadMesh(roadG.data, kc);
    wm.jungleRoadMesh = vk.uploadMesh(jungleRoadG.data, kc);
    wm.airportRunwayMesh = vk.uploadMesh(airportRunwayG.data, kc);
    wm.concMesh = vk.uploadMesh(concG.data, kc);
    wm.railAllIndices = railG.data.indices;
    wm.railMesh = vk.uploadMesh(railG.data, kc);
    wm.lampPostMesh = vk.uploadMesh(postG.data, kc);
    wm.lampBulbMesh = vk.uploadMesh(bulbG.data, false);
    wm.showcaseChromeMesh = vk.uploadMesh(chromeG.data, kc);
    wm.showcaseGlassMesh = vk.uploadMesh(glassG.data, kc);
    wm.showcaseGlowMesh = vk.uploadMesh(glowG.data, false);
    wm.cityFacadeMesh = vk.uploadMesh(cityFacadeG.data, kc);
    wm.cityPlazaMesh = vk.uploadMesh(cityPlazaG.data, kc);
    wm.cityBillboardMesh = vk.uploadMesh(cityBillboardG.data, false);
    wm.airportApronMesh = vk.uploadMesh(airportApronG.data, false);
    wm.lakeMesh = vk.uploadMesh(lakeG.data, false);
    wm.riverMesh = vk.uploadMesh(rivG.data, false);
    wm.gateMesh = vk.uploadMesh(gateG.data, false);
    buildAlpineTrainMeshes(vk, track, wm);
    buildSubRouteMeshes(vk, track, wm);
    return wm;
}

} // namespace apex
