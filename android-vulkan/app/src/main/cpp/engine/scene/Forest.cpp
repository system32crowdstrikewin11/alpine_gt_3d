#include "Forest.h"
#include "GeomBuilder.h"
#include "../platform/Platform.h"
#include <cstring>
#include <cmath>

namespace apex {

static constexpr uint32_t kMaxGrass = 16000;

static float seededRand(uint32_t& s) {
    s = s * 1664525u + 1013904223u;
    return (float)(s & 0xFFFFFFu) / (float)0x1000000u;
}

// Scalloped drooping evergreen branch whorl with deep rich inner-crown AO (matches WebGL2 forest richness!)
[[maybe_unused]] static void addPineTier(GeomBuilder& g, float y0, float h, float rBot, int seg, float rotOff, const Vec3& cIn, const Vec3& cTip) {
    uint32_t tipIdx = g.addVert({0, y0 + h, 0}, {0, 1, 0}, {0.5f, 1.0f}, cTip * 1.12f);
    uint32_t baseIdx = (uint32_t)g.data.verts.size();
    for (int i = 0; i <= seg; ++i) {
        float u = (float)i / seg;
        float a = u * kTwoPi + rotOff;
        bool lobe = (i % 2 == 0);
        float r = rBot * (lobe ? 1.14f : 0.70f);
        float dy = lobe ? -0.34f : 0.18f;
        Vec3 p{std::cos(a) * r, y0 + dy, std::sin(a) * r};
        Vec3 n = Vec3{std::cos(a) * 0.84f, 0.54f, std::sin(a) * 0.84f}.normalized();
        g.addVert(p, n, {u, 0.0f}, lobe ? cTip : cIn);
    }
    for (int i = 0; i < seg; ++i) g.addTri(baseIdx + i, baseIdx + i + 1, tipIdx);

    uint32_t botC = g.addVert({0, y0 + 0.10f, 0}, {0, -0.35f, 0}, {0.5f, 0.5f}, cIn * 0.88f);
    uint32_t botR = (uint32_t)g.data.verts.size();
    for (int i = 0; i <= seg; ++i) {
        float a = (float)i / seg * kTwoPi + rotOff;
        bool lobe = (i % 2 == 0);
        float r = rBot * (lobe ? 1.14f : 0.70f);
        float dy = lobe ? -0.34f : 0.18f;
        Vec3 bn = Vec3{std::cos(a) * 0.72f, -0.35f, std::sin(a) * 0.72f}.normalized();
        g.addVert({std::cos(a) * r, y0 + dy, std::sin(a) * r}, bn, {0, 0}, cTip * 0.72f);
    }
    for (int i = 0; i < seg; ++i) g.addTri(botC, botR + i + 1, botR + i);
}

ForestMeshes buildForestAndProps(VkContext& vk, const TrackData& track, const PlatformIO* io) {
    ForestMeshes fm;

    // 1) Lush dark alpine spruce (8 scalloped drooping whorls + flared trunk root!)
    GeomBuilder ptG, pcG;
    ptG.addCyl(0, -0.45f, 0, 0.56f, 0.36f, 1.3f, 8, {0.60f,0.45f,0.34f}, {0.68f,0.52f,0.38f}, false, true);
    ptG.addCyl(0,  0.65f, 0, 0.38f, 0.09f, 12.6f, 8, {0.68f,0.52f,0.38f}, {0.50f,0.38f,0.28f}, false, true);
    // ZERO geometric cones! Build lush organic multi-tier alpha-cutout evergreen foliage cards!
    {
        uint32_t pRng = 99137u;
        auto addSpruceCard = [&](Vec3 center, float yaw, float tilt, float sz, Vec3 col) {
            float cy = std::cos(yaw), sy = std::sin(yaw);
            float ct = std::cos(tilt), st = std::sin(tilt);
            Vec3 right{cy, 0.0f, -sy};
            Vec3 up{sy * st, ct, cy * st};
            Vec3 outN = Vec3{center.x * 0.55f, (center.y - 3.0f) * 0.35f + 0.65f, center.z * 0.55f}.normalized();
            uint32_t b = (uint32_t)pcG.data.verts.size();
            pcG.addVert(center - right * sz - up * sz, outN, {0.0f, 1.0f}, col * 0.72f);
            pcG.addVert(center + right * sz - up * sz, outN, {1.0f, 1.0f}, col * 0.78f);
            pcG.addVert(center + right * sz + up * sz, outN, {1.0f, 0.0f}, col * 1.08f);
            pcG.addVert(center - right * sz + up * sz, outN, {0.0f, 0.0f}, col * 1.02f);
            pcG.addQuad(b, b+1, b+2, b+3);
        };
        for (int ti = 0; ti < 34; ++ti) {
            float hFrac = (float)ti / 33.0f;
            float y = 2.4f + hFrac * 11.4f;
            float maxR = lerpf(2.85f, 0.25f, std::pow(hFrac, 0.85f));
            float a = (float)ti * 2.39996f;
            float r = maxR * (0.45f + 0.55f * seededRand(pRng));
            Vec3 c{std::cos(a) * r, y, std::sin(a) * r};
            float sz = lerpf(1.75f, 0.85f, hFrac) * (0.85f + 0.30f * seededRand(pRng));
            Vec3 col = Vec3::lerp({0.38f, 0.54f, 0.34f}, {0.68f, 0.78f, 0.50f}, hFrac);
            addSpruceCard(c, a + seededRand(pRng) * 0.9f, 0.38f + seededRand(pRng) * 0.65f, sz, col);
            addSpruceCard(c, a + 1.57f, -0.32f - seededRand(pRng) * 0.55f, sz * 0.88f, col * 0.90f);
        }
    }

    // 2) Organic Multi-Lobed Broadleaf / Aspen Tree (golden-olive sunlit crowns)
    GeomBuilder btG, bcG;
    btG.addCyl(0, -0.3f, 0, 0.42f, 0.18f, 5.4f, 8, {0.66f,0.54f,0.42f}, {0.54f,0.42f,0.34f});
    auto addLobe = [&](GeomBuilder& g, float cx, float cy, float cz, float rx, float ry, float rz, const Vec3& c0, const Vec3& c1, float rough = 0.16f) {
        const int lat = 7, lon = 10;
        uint32_t base = (uint32_t)g.data.verts.size();
        for (int j = 0; j <= lat; ++j) {
            float v = (float)j / lat;
            float phi = v * kPi;
            float sp = std::sin(phi), cp = std::cos(phi);
            Vec3 c = Vec3::lerp(c0, c1, 1.0f - v);
            for (int i = 0; i <= lon; ++i) {
                float u = (float)i / lon, th = u * kTwoPi;
                Vec3 n{std::cos(th)*sp, cp, std::sin(th)*sp};
                float bump = 1.0f + (hash2(n.x*5.1f + cx, n.z*4.7f + cz) - 0.5f) * rough;
                g.addVert({cx + n.x*rx*bump, cy + n.y*ry*bump, cz + n.z*rz*bump}, n, {u, v}, c);
            }
        }
        for (int j = 0; j < lat; ++j) {
            for (int i = 0; i < lon; ++i) {
                uint32_t i0 = base + j*(lon+1) + i;
                g.addQuad(i0, i0+lon+1, i0+lon+2, i0+1);
            }
        }
    };
    {
        uint32_t lRng = 77123u;
        auto addLeafCard = [&](Vec3 center, float yaw, float tilt, float sz, Vec3 col) {
            float cy = std::cos(yaw), sy = std::sin(yaw);
            float ct = std::cos(tilt), st = std::sin(tilt);
            Vec3 right{cy, 0.0f, -sy};
            Vec3 up{sy * st, ct, cy * st};
            Vec3 outN = Vec3{center.x * 0.45f, (center.y - 4.2f) * 0.55f + 0.8f, center.z * 0.45f}.normalized();
            uint32_t b = (uint32_t)bcG.data.verts.size();
            bcG.addVert(center - right * sz - up * sz, outN, {0.0f, 1.0f}, col * 0.78f);
            bcG.addVert(center + right * sz - up * sz, outN, {1.0f, 1.0f}, col * 0.84f);
            bcG.addVert(center + right * sz + up * sz, outN, {1.0f, 0.0f}, col * 1.12f);
            bcG.addVert(center - right * sz + up * sz, outN, {0.0f, 0.0f}, col * 1.06f);
            bcG.addQuad(b, b+1, b+2, b+3);
        };
        for (int ci = 0; ci < 28; ++ci) {
            float a = (float)ci * 2.39996f;
            float r = 0.55f + 2.35f * std::sqrt((float)ci / 28.0f);
            float y = 4.6f + seededRand(lRng) * 3.8f - r * 0.32f;
            Vec3 c{std::cos(a) * r, y, std::sin(a) * r};
            float sz = 1.15f + seededRand(lRng) * 0.85f;
            Vec3 col = Vec3::lerp({0.58f, 0.72f, 0.50f}, {0.95f, 0.96f, 0.78f}, clampf((y - 4.2f) / 4.2f, 0.0f, 1.0f));
            addLeafCard(c, a + seededRand(lRng) * 1.2f, 0.35f + seededRand(lRng) * 0.85f, sz, col);
            addLeafCard(c, a + 1.57f, -0.35f - seededRand(lRng) * 0.65f, sz * 0.92f, col * 0.92f);
        }
    }

    // 3) Roadside shrubs & sculpted alpine boulders
    GeomBuilder shG, bdG;
    addLobe(shG, 0.0f, 0.55f, 0.0f, 1.15f, 0.78f, 1.05f, {0.06f,0.14f,0.05f}, {0.18f,0.32f,0.09f}, 0.26f);
    addLobe(shG, 0.7f, 0.42f, 0.4f, 0.78f, 0.56f, 0.72f, {0.05f,0.12f,0.04f}, {0.16f,0.28f,0.08f}, 0.26f);
    addLobe(bdG, 0.0f, 0.42f, 0.0f, 1.55f, 0.92f, 1.25f, {0.32f,0.31f,0.30f}, {0.58f,0.56f,0.52f}, 0.36f);
    bdG.computeSmoothNormals();

    // 4) 7-blade arched meadow grass clump (UV.y = height for root->tip AO, wind & wildflower shader!)
    GeomBuilder grG;
    for (int bi = 0; bi < 7; ++bi) {
        float ang = (float)bi / 7.0f * kTwoPi + (bi % 2) * 0.23f;
        float ca = std::cos(ang), sa = std::sin(ang);
        float ox = (float)(bi % 3 - 1) * 0.16f * ca;
        float oz = (float)(bi % 3 - 1) * 0.16f * sa;
        float hw = 0.082f, gh = 0.56f + (bi % 3) * 0.16f;
        float bend = 0.16f + (bi % 2) * 0.11f;
        uint32_t b0 = (uint32_t)grG.data.verts.size();
        grG.addVert({ox - ca*hw, 0.0f, oz - sa*hw}, {-sa, 0.45f, ca}, {0,0}, {1,1,1});
        grG.addVert({ox + ca*hw, 0.0f, oz + sa*hw}, {-sa, 0.45f, ca}, {1,0}, {1,1,1});
        grG.addVert({ox - ca*hw*0.55f + sa*bend*0.35f, gh*0.55f, oz - sa*hw*0.55f - ca*bend*0.35f}, {-sa, 0.65f, ca}, {0.1f,0.55f}, {1,1,1});
        grG.addVert({ox + ca*hw*0.55f + sa*bend*0.35f, gh*0.55f, oz + sa*hw*0.55f - ca*bend*0.35f}, {-sa, 0.65f, ca}, {0.9f,0.55f}, {1,1,1});
        grG.addVert({ox + sa*bend, gh, oz - ca*bend}, {-sa, 0.80f, ca}, {0.5f,1.0f}, {1,1,1});
        grG.addQuad(b0, b0+1, b0+3, b0+2);
        grG.addTri(b0+2, b0+3, b0+4);
    }

    std::vector<InstanceData> pines, broads, shrubs, boulders;
    pines.reserve(3200); broads.reserve(800); shrubs.reserve(900); boulders.reserve(600);
    uint32_t rng = 42197u;

    // Web-style grove-clustered forest + open sunlit meadows
    for (int i = 0; i < 6200; ++i) {
        float x = (seededRand(rng) * 2.0f - 1.0f) * 900.0f;
        float z = (seededRand(rng) * 2.0f - 1.0f) * 900.0f;
        if (std::hypot(x, z) > 960.0f) continue;
        TrackQuery q = track.queryNearest(x, z);
        if (q.dist < kRoadHalfW + 7.5f) continue;
        if (track.isNearSubRoute(x, z, 6.8f)) continue;
        if (q.sample.isTunnel && q.dist < 38.0f) continue;
        if (q.sample.isRiverFord && q.dist < 22.0f) continue;
        if (q.sample.isAirport && q.dist < 78.0f) continue;
        if (q.sample.isCity && q.dist < 42.0f) continue;

        float h = track.getTerrainHeight(x, z, &q);
        if (h < kLakeY + 1.4f || h > 112.0f) continue;
        float grove = fbm2D(x * 0.0055f + 2.2f, z * 0.0055f - 1.4f, 3);
        if (grove < 0.34f && q.dist > 34.0f) continue;

        float hx = track.getTerrainHeight(x + 2.5f, z);
        float hz = track.getTerrainHeight(x, z + 2.5f);
        if (std::hypot(hx - h, hz - h) / 2.5f > 0.78f) continue;

        bool nearLake = std::hypot((x - kLakeCX) / kLakeRX, (z - kLakeCZ) / kLakeRZ) < 1.35f;
        bool isBroad = (nearLake && seededRand(rng) < 0.45f) || (h < 34.0f && seededRand(rng) < 0.22f);
        InstanceData inst{x, h - 0.2f, z, isBroad ? (0.85f + seededRand(rng)*0.95f) : (0.75f + seededRand(rng)*1.15f), seededRand(rng)*kTwoPi, seededRand(rng), 0, 0};
        if (isBroad && broads.size() < 420) broads.push_back(inst);
        else if (pines.size() < 2200) pines.push_back(inst);
        if (pines.size() >= 2200 && broads.size() >= 420) break;
    }

    // Framing highway verge pines & aspens (skip Airport apron, City skyscrapers & Jungle palm trail!)
    for (int i = 0; i < kTrackN; i += 2) {
        const auto& sp = track.samples[i];
        if (sp.isAnyBridge || sp.isTunnel || sp.isRiverFord || sp.isAirport || sp.isCity || sp.isJungle) continue;
        for (float side : {-1.0f, 1.0f}) {
            if (seededRand(rng) > 0.68f) continue;
            float distOut = kRoadHalfW + 5.8f + seededRand(rng) * 15.0f;
            float wx = sp.pos.x + sp.right.x * side * distOut;
            float wz = sp.pos.z + sp.right.z * side * distOut;
            float h = track.getTerrainHeight(wx, wz);
            if (h < kLakeY + 1.5f) continue;
            if (seededRand(rng) < 0.22f) broads.push_back({wx, h - 0.15f, wz, 0.85f + seededRand(rng)*0.65f, seededRand(rng)*kTwoPi, seededRand(rng), 0, 0});
            else pines.push_back({wx, h - 0.2f, wz, 0.82f + seededRand(rng)*0.85f, seededRand(rng)*kTwoPi, seededRand(rng)*0.6f, 0, 0});
        }
    }

    // Dense Tropical Palm Trees & lush ferns along the Off-Road Jungle Rally Trail!
    std::vector<InstanceData> palms;
    palms.reserve(280);
    for (int i = 0; i < kTrackN; ++i) {
        const auto& sp = track.samples[i];
        if (!sp.isJungle) continue;
        for (float side : {-1.0f, 1.0f}) {
            for (int k = 0; k < 2; ++k) {
                float distOut = kRoadHalfW + (k == 0 ? (2.8f + seededRand(rng) * 6.5f) : (10.0f + seededRand(rng) * 26.0f));
                float wx = sp.pos.x + sp.right.x * side * distOut + sp.tan.x * (seededRand(rng) - 0.5f) * 6.0f;
                float wz = sp.pos.z + sp.right.z * side * distOut + sp.tan.z * (seededRand(rng) - 0.5f) * 6.0f;
                float h = track.getTerrainHeight(wx, wz);
                if (h < kLakeY + 0.5f) continue;
                palms.push_back({wx, h - 0.25f, wz, 0.85f + seededRand(rng) * 0.78f, seededRand(rng) * kTwoPi, seededRand(rng), 0, 0});
            }
            if (seededRand(rng) < 0.75f) {
                float sd = kRoadHalfW + 1.8f + seededRand(rng) * 10.0f;
                float wx = sp.pos.x + sp.right.x * side * sd, wz = sp.pos.z + sp.right.z * side * sd;
                float h = track.getTerrainHeight(wx, wz);
                if (h > kLakeY + 0.4f) shrubs.push_back({wx, h - 0.08f, wz, 0.95f + seededRand(rng) * 1.15f, seededRand(rng) * kTwoPi, seededRand(rng), 0, 0});
            }
        }
    }

    // Roadside shrubs
    for (int i = 0; i < kTrackN; ++i) {
        const auto& sp = track.samples[i];
        if (sp.isAnyBridge || sp.isTunnel || sp.isRiverFord || sp.isAirport || sp.isCity) continue;
        for (float side : {-1.0f, 1.0f}) {
            if (seededRand(rng) > 0.38f) continue;
            float d = kRoadHalfW + 2.4f + seededRand(rng) * 9.5f;
            float wx = sp.pos.x + sp.right.x * side * d, wz = sp.pos.z + sp.right.z * side * d;
            float h = track.getTerrainHeight(wx, wz);
            if (h < kLakeY + 0.8f) continue;
            shrubs.push_back({wx, h - 0.05f, wz, 0.65f + seededRand(rng)*0.95f, seededRand(rng)*kTwoPi, seededRand(rng), 0, 0});
        }
    }
    // Ornamental boulevard trees along Apex City sidewalk plaza planters!
    for (int i = 0; i < kTrackN; i += 10) {
        const auto& sp = track.samples[i];
        if (!sp.isCity) continue;
        for (float side : {-1.0f, 1.0f}) {
            float d = kRoadHalfW + 7.2f;
            float wx = sp.pos.x + sp.right.x * side * d, wz = sp.pos.z + sp.right.z * side * d;
            broads.push_back({wx, sp.pos.y + 0.08f, wz, 0.72f + seededRand(rng) * 0.25f, seededRand(rng) * kTwoPi, seededRand(rng), 0, 0});
        }
    }

    // Alpine boulders along road cuts, lake shoreline, riverbanks & submerged riverbed (caustics!)
    for (int i = 0; i < 420; ++i) {
        float x = 0, z = 0;
        if (i < 160) {
            const auto& sp = track.samples[(int)(seededRand(rng) * kTrackN) % kTrackN];
            if (sp.isAnyBridge || sp.isRiverFord) continue;
            float side = seededRand(rng) < 0.5f ? -1.0f : 1.0f;
            float d = kRoadHalfW + 3.2f + seededRand(rng) * 14.0f;
            x = sp.pos.x + sp.right.x * side * d;
            z = sp.pos.z + sp.right.z * side * d;
        } else if (i < 340) {
            float a = seededRand(rng) * kTwoPi, rr = 0.72f + seededRand(rng) * 0.52f;
            x = kLakeCX + std::cos(a) * kLakeRX * rr;
            z = kLakeCZ + std::sin(a) * kLakeRZ * rr;
        } else {
            x = lerpf(kRiverXMin + 50.0f, kRiverXMax - 60.0f, seededRand(rng));
            float side = seededRand(rng) < 0.5f ? -1.0f : 1.0f;
            z = riverCenterZ(x) + side * (2.5f + seededRand(rng) * (kRiverHalfW + 18.0f));
        }
        TrackQuery q = track.queryNearest(x, z);
        if (q.dist < kRoadHalfW + 2.8f) continue;
        if (track.isNearSubRoute(x, z, 6.8f)) continue;
        if (q.sample.isAirport && q.dist < 76.0f) continue;
        if (q.sample.isCity && q.dist < 42.0f) continue;
        float h = track.getTerrainHeight(x, z, &q);
        if (h < kLakeY - 3.6f) continue;
        boulders.push_back({x, h - 0.25f, z, 0.9f + seededRand(rng)*2.4f, seededRand(rng)*kTwoPi, seededRand(rng), 0, 0});
    }

    // 4b) Tropical Palm Tree (curved leaning ringed trunk + 9 arching scalloped palm fronds!)
    GeomBuilder palmTG, palmCG;
    {
        const int segs = 7, rings = 6;
        float lean = 1.65f, H = 10.6f;
        for (int r = 0; r <= rings; ++r) {
            float t = (float)r / rings;
            float cx = t * t * lean;
            float cy = -0.35f + t * H;
            float rad = lerpf(0.36f, 0.14f, t) * (1.0f + ((r % 2 == 0) ? 0.08f : -0.04f));
            Vec3 col = Vec3::lerp({0.46f, 0.34f, 0.24f}, {0.58f, 0.44f, 0.32f}, t);
            for (int i = 0; i <= segs; ++i) {
                float u = (float)i / segs, a = u * kTwoPi;
                palmTG.addVert({cx + std::cos(a) * rad, cy, std::sin(a) * rad}, {std::cos(a), 0.1f, std::sin(a)}, {u, t * 4.0f}, col);
            }
        }
        for (int r = 0; r < rings; ++r) {
            for (int i = 0; i < segs; ++i) {
                uint32_t i0 = r * (segs + 1) + i;
                palmTG.addQuad(i0, i0 + 1, i0 + segs + 2, i0 + segs + 1);
            }
        }
        // 9 arching double-sided tropical palm fronds radiating from crown apex
        Vec3 apex{lean, H - 0.2f, 0.0f};
        for (int fi = 0; fi < 9; ++fi) {
            float ang = (float)fi / 9.0f * kTwoPi + (fi % 2) * 0.18f;
            float dx = std::cos(ang), dz = std::sin(ang);
            float sx = -dz, sz = dx;
            float len = 4.2f + (fi % 3) * 0.55f;
            float rise = (fi % 2 == 0) ? 1.45f : 0.65f;
            Vec3 cBase{0.08f, 0.28f, 0.06f}, cMid{0.14f, 0.42f, 0.09f}, cTip{0.22f, 0.50f, 0.11f};
            uint32_t b = (uint32_t)palmCG.data.verts.size();
            palmCG.addVert(apex + Vec3{sx * 0.16f, 0.0f, sz * 0.16f}, {0, 1, 0}, {0, 0}, cBase);
            palmCG.addVert(apex - Vec3{sx * 0.16f, 0.0f, sz * 0.16f}, {0, 1, 0}, {1, 0}, cBase);
            palmCG.addVert(apex + Vec3{dx * len * 0.48f + sx * 0.72f, rise, dz * len * 0.48f + sz * 0.72f}, {0, 0.9f, 0}, {0, 0.5f}, cMid);
            palmCG.addVert(apex + Vec3{dx * len * 0.48f - sx * 0.72f, rise, dz * len * 0.48f - sz * 0.72f}, {0, 0.9f, 0}, {1, 0.5f}, cMid);
            palmCG.addVert(apex + Vec3{dx * len, rise - 2.35f, dz * len}, {dx * 0.4f, 0.4f, dz * 0.4f}, {0.5f, 1.0f}, cTip);
            palmCG.addQuad(b, b+1, b+3, b+2);
            palmCG.addTri(b+2, b+3, b+4);
        }
    }

    // 5) Lean low-poly LOD1 meshes (~12% triangles for trees > 135m away!)
    GeomBuilder ptLod1, pcLod1, btLod1, bcLod1;
    ptLod1.addCyl(0, -0.4f, 0, 0.42f, 0.12f, 12.6f, 5, {0.65f,0.50f,0.36f}, {0.50f,0.38f,0.28f}, false, true);
    // Leafy LOD1 evergreen cluster cards (no cones even in mid-distance!)
    {
        for (int ti = 0; ti < 10; ++ti) {
            float hf = (float)ti / 9.0f;
            float y = 3.0f + hf * 10.2f;
            float r = lerpf(1.85f, 0.15f, hf);
            float a = (float)ti * 2.39996f;
            Vec3 c{std::cos(a) * r, y, std::sin(a) * r};
            float sz = lerpf(2.35f, 1.15f, hf);
            float cy = std::cos(a), sy = std::sin(a);
            Vec3 right{cy, 0.0f, -sy}, up{0.0f, 1.0f, 0.0f};
            Vec3 col = Vec3::lerp({0.40f, 0.56f, 0.36f}, {0.72f, 0.80f, 0.52f}, hf);
            uint32_t b = (uint32_t)pcLod1.data.verts.size();
            pcLod1.addVert(c - right*sz - up*sz, {0,0.7f,0.7f}, {0,1}, col*0.8f);
            pcLod1.addVert(c + right*sz - up*sz, {0,0.7f,0.7f}, {1,1}, col*0.8f);
            pcLod1.addVert(c + right*sz + up*sz, {0,0.7f,0.7f}, {1,0}, col*1.05f);
            pcLod1.addVert(c - right*sz + up*sz, {0,0.7f,0.7f}, {0,0}, col*1.05f);
            pcLod1.addQuad(b, b+1, b+2, b+3);
        }
    }
    btLod1.addCyl(0, -0.3f, 0, 0.42f, 0.20f, 5.4f, 5, {0.66f,0.54f,0.42f}, {0.54f,0.42f,0.34f});
    {
        auto addLowLobe = [&](GeomBuilder& g, float cx, float cy, float cz, float rx, float ry, float rz, const Vec3& c0, const Vec3& c1) {
            const int lat = 4, lon = 6;
            uint32_t base = (uint32_t)g.data.verts.size();
            for (int j = 0; j <= lat; ++j) {
                float v = (float)j / lat, phi = v * kPi, sp = std::sin(phi), cp = std::cos(phi);
                Vec3 c = Vec3::lerp(c0, c1, 1.0f - v);
                for (int i = 0; i <= lon; ++i) {
                    float u = (float)i / lon, th = u * kTwoPi;
                    Vec3 n{std::cos(th)*sp, cp, std::sin(th)*sp};
                    g.addVert({cx + n.x*rx, cy + n.y*ry, cz + n.z*rz}, n, {u, v}, c);
                }
            }
            for (int j = 0; j < lat; ++j)
                for (int i = 0; i < lon; ++i) {
                    uint32_t i0 = base + j*(lon+1) + i;
                    g.addQuad(i0, i0+lon+1, i0+lon+2, i0+1);
                }
        };
        addLowLobe(bcLod1, 0.0f, 6.2f, 0.0f, 2.85f, 2.25f, 2.85f, {0.58f,0.72f,0.50f}, {0.92f,0.96f,0.76f});
    }

    // 5b) Low-poly LOD1 Palm & Boulder + 4-triangle cross-card LOD2 Impostors for distant pines/broadleaves (>340m)!
    GeomBuilder palmTLod1, palmCLod1, boulderLod1G, pineLod2G, broadLod2G;
    {
        palmTLod1.addCyl(0.0f, -0.35f, 0.0f, 0.34f, 0.14f, 10.6f, 4, {0.46f,0.34f,0.24f}, {0.58f,0.44f,0.32f}, false, true);
        Vec3 apex{0.0f, 10.2f, 0.0f};
        for (int fi = 0; fi < 5; ++fi) {
            float ang = (float)fi / 5.0f * kTwoPi;
            float dx = std::cos(ang), dz = std::sin(ang), sx = -dz, sz = dx;
            uint32_t b = (uint32_t)palmCLod1.data.verts.size();
            palmCLod1.addVert(apex + Vec3{sx*0.45f, 0.0f, sz*0.45f}, {0,1,0}, {0,0}, {0.09f,0.30f,0.07f});
            palmCLod1.addVert(apex - Vec3{sx*0.45f, 0.0f, sz*0.45f}, {0,1,0}, {1,0}, {0.09f,0.30f,0.07f});
            palmCLod1.addVert(apex + Vec3{dx*4.4f, -1.0f, dz*4.4f}, {dx*0.35f,0.6f,dz*0.35f}, {0.5f,1}, {0.20f,0.48f,0.10f});
            palmCLod1.addTri(b, b+1, b+2);
            palmCLod1.addTri(b, b+2, b+1); // double-sided far frond
        }
        // Simplified low-subdiv octahedral boulder LOD1
        const int bLat = 3, bLon = 5;
        for (int j = 0; j <= bLat; ++j) {
            float v = (float)j / bLat, phi = v * kPi, sp = std::sin(phi), cp = std::cos(phi);
            for (int i = 0; i <= bLon; ++i) {
                float u = (float)i / bLon, th = u * kTwoPi;
                Vec3 n{std::cos(th)*sp, cp, std::sin(th)*sp};
                float jag = 0.85f + 0.18f * std::sin(th * 2.0f + phi * 3.0f);
                Vec3 col = Vec3::lerp({0.42f,0.41f,0.39f}, {0.66f,0.64f,0.61f}, 0.5f + 0.5f * cp);
                boulderLod1G.addVert({n.x*1.15f*jag, n.y*0.85f*jag + 0.3f, n.z*1.05f*jag}, n, {u, v}, col);
            }
        }
        for (int j = 0; j < bLat; ++j)
            for (int i = 0; i < bLon; ++i) {
                uint32_t i0 = j*(bLon+1) + i;
                boulderLod1G.addQuad(i0, i0+bLon+1, i0+bLon+2, i0+1);
            }

        // Cross-card tree impostor helper (two orthogonal double-sided vertical silhouettes with soft upward foliage normals)
        [[maybe_unused]] auto addCrossTriCard = [&](GeomBuilder& g, float halfW, float baseY, float topY, const Vec3& cBot, const Vec3& cTop) {
            for (int p = 0; p < 2; ++p) {
                Vec3 ax = (p == 0) ? Vec3{1, 0, 0} : Vec3{0, 0, 1};
                Vec3 n  = (p == 0) ? Vec3{0, 0, 1} : Vec3{1, 0, 0};
                for (float sgn : {-1.0f, 1.0f}) {
                    Vec3 nn = (n * (sgn * 0.42f) + Vec3{0, 0.90f, 0}).normalized();
                    uint32_t b = (uint32_t)g.data.verts.size();
                    g.addVert(ax * (-halfW) + Vec3{0, baseY, 0}, nn, {0, 1}, cBot);
                    g.addVert(ax * ( halfW) + Vec3{0, baseY, 0}, nn, {1, 1}, cBot);
                    g.addVert(Vec3{0, topY, 0}, nn, {0.5f, 0}, cTop);
                    if (sgn > 0) g.addTri(b, b+1, b+2);
                    else g.addTri(b, b+2, b+1);
                }
            }
        };
        auto addCrossQuadCard = [&](GeomBuilder& g, float halfW, float baseY, float topY, const Vec3& cBot, const Vec3& cTop) {
            for (int p = 0; p < 2; ++p) {
                Vec3 ax = (p == 0) ? Vec3{1, 0, 0} : Vec3{0, 0, 1};
                Vec3 n  = (p == 0) ? Vec3{0, 0, 1} : Vec3{1, 0, 0};
                for (float sgn : {-1.0f, 1.0f}) {
                    Vec3 nn = (n * (sgn * 0.38f) + Vec3{0, 0.92f, 0}).normalized();
                    uint32_t b = (uint32_t)g.data.verts.size();
                    g.addVert(ax * (-halfW) + Vec3{0, baseY, 0}, nn, {0, 1}, cBot);
                    g.addVert(ax * ( halfW) + Vec3{0, baseY, 0}, nn, {1, 1}, cBot);
                    g.addVert(ax * ( halfW * 0.72f) + Vec3{0, topY, 0}, nn, {1, 0}, cTop);
                    g.addVert(ax * (-halfW * 0.72f) + Vec3{0, topY, 0}, nn, {0, 0}, cTop);
                    if (sgn > 0) g.addQuad(b, b+1, b+2, b+3);
                    else g.addQuad(b, b+3, b+2, b+1);
                }
            }
        };
        addCrossQuadCard(pineLod2G, 3.10f, 2.2f, 13.8f, {0.42f, 0.58f, 0.36f}, {0.72f, 0.80f, 0.54f});
        addCrossQuadCard(broadLod2G, 3.05f, 3.4f, 8.6f, {0.58f, 0.72f, 0.50f}, {0.92f, 0.96f, 0.76f});
    }

    // 6) Spatial 8x8 chunk bucketing so camera frustum culling skips off-screen chunks with ZERO per-frame CPU uploads!
    auto buildChunks = [](std::vector<InstanceData>& insts, float radPad, float heightMax, std::vector<ForestChunk>& outChunks) {
        const int G = 8;
        const float span = 1960.0f, half = span * 0.5f, cell = span / G;
        std::vector<std::vector<InstanceData>> buckets(G * G);
        for (const auto& d : insts) {
            int cx = std::clamp((int)((d.x + half) / cell), 0, G - 1);
            int cz = std::clamp((int)((d.z + half) / cell), 0, G - 1);
            buckets[cz * G + cx].push_back(d);
        }
        insts.clear();
        outChunks.clear();
        for (int b = 0; b < G * G; ++b) {
            if (buckets[b].empty()) continue;
            uint32_t first = (uint32_t)insts.size();
            Vec3 bmin{1e9f, 1e9f, 1e9f}, bmax{-1e9f, -1e9f, -1e9f};
            for (const auto& d : buckets[b]) {
                insts.push_back(d);
                float r = radPad * d.scale;
                float h = heightMax * d.scale;
                bmin.x = std::min(bmin.x, d.x - r); bmin.y = std::min(bmin.y, d.y - 1.0f); bmin.z = std::min(bmin.z, d.z - r);
                bmax.x = std::max(bmax.x, d.x + r); bmax.y = std::max(bmax.y, d.y + h);    bmax.z = std::max(bmax.z, d.z + r);
            }
            ForestChunk fc{};
            fc.first = first;
            fc.count = (uint32_t)buckets[b].size();
            fc.aabbMin = bmin;
            fc.aabbMax = bmax;
            fc.center = (bmin + bmax) * 0.5f;
            outChunks.push_back(fc);
        }
    };

    buildChunks(pines, 3.8f, 15.2f, fm.pineChunks);
    buildChunks(broads, 4.2f, 9.6f, fm.broadChunks);
    buildChunks(palms, 5.2f, 12.8f, fm.palmChunks);
    buildChunks(shrubs, 2.0f, 1.8f, fm.shrubChunks);
    // Instanced photogrammetry cliff/rock outcrops tucked into steep highway embankments & cut hillsides!
    for (int i = 0; i < kTrackN; i += 3) {
        const auto& sp = track.samples[i];
        if (sp.isAnyBridge || sp.isCity || sp.isAirport) continue;
        for (float side : {-1.0f, 1.0f}) {
            float d = kRoadHalfW + 3.0f + seededRand(rng) * 7.5f;
            float wx = sp.pos.x + sp.right.x * side * d;
            float wz = sp.pos.z + sp.right.z * side * d;
            float h = track.getTerrainHeight(wx, wz);
            if (h < kLakeY + 0.6f) continue;
            float hx = track.getTerrainHeight(wx + 2.4f, wz);
            float hz = track.getTerrainHeight(wx, wz + 2.4f);
            float slope = std::hypot(hx - h, hz - h) / 2.4f;
            // Cluster large dramatic cliff faces on steep road cuts & hillsides!
            if (slope > 0.34f || sp.isTunnel || (h > sp.pos.y + 1.8f && seededRand(rng) < 0.55f)) {
                float sc = (slope > 0.55f ? 1.55f : 1.05f) + seededRand(rng) * 1.45f;
                boulders.push_back({wx, h - 0.55f * sc, wz, sc, seededRand(rng) * kTwoPi, seededRand(rng), 0, 0});
                if (slope > 0.52f && seededRand(rng) < 0.65f) {
                    float d2 = d + 3.5f + seededRand(rng) * 5.5f;
                    float wx2 = sp.pos.x + sp.right.x * side * d2;
                    float wz2 = sp.pos.z + sp.right.z * side * d2;
                    float h2 = track.getTerrainHeight(wx2, wz2);
                    if (h2 > kLakeY + 1.5f) {
                        float sc2 = 1.8f + seededRand(rng) * 1.8f;
                        boulders.push_back({wx2, h2 - 0.65f * sc2, wz2, sc2, seededRand(rng) * kTwoPi, seededRand(rng), 0, 0});
                    }
                }
            }
        }
    }
    buildChunks(boulders, 2.6f, 2.8f, fm.boulderChunks);

    if (io) {
        std::vector<uint8_t> tb;
        if ((io->readBinaryAsset("models/real_tree.apxtree", tb) || io->readBinaryAsset("src/main/assets/models/real_tree.apxtree", tb))
            && tb.size() >= 16 && std::memcmp(tb.data(), "APXT", 4) == 0) {
            size_t off = 16; MeshData* dsts[2] = {&ptG.data, &pcG.data}; bool ok = true;
            for (int pi = 0; pi < 2; ++pi) {
                if (off + 8 > tb.size()) { ok = false; break; }
                uint32_t vc = 0, ic = 0;
                std::memcpy(&vc, tb.data() + off, 4); std::memcpy(&ic, tb.data() + off + 4, 4); off += 8;
                size_t vb = (size_t)vc * 36, ib = (size_t)ic * 4;
                if (off + vb + ib > tb.size()) { ok = false; break; }
                if (vc > 0 && ic >= 3) {
                    dsts[pi]->verts.resize(vc);
                    for (uint32_t i = 0; i < vc; ++i) {
                        const uint8_t* p = tb.data() + off + (size_t)i * 36;
                        float f[8]; std::memcpy(f, p, 32);
                        dsts[pi]->verts[i] = {f[0],f[1],f[2],f[3],f[4],f[5],f[6],f[7], p[32]/255.0f,p[33]/255.0f,p[34]/255.0f};
                    }
                    dsts[pi]->indices.resize(ic);
                    std::memcpy(dsts[pi]->indices.data(), tb.data() + off + vb, ib);
                }
                off += vb + ib;
            }
            if (ok && !pcG.data.indices.empty()) APEX_LOGI("Loaded real 3D TREE.fbx (%zu trunk, %zu leaf tris)", ptG.data.indices.size()/3, pcG.data.indices.size()/3);
        }
        std::vector<uint8_t> gb;
        if ((io->readBinaryAsset("models/real_grass.apxmesh", gb) || io->readBinaryAsset("src/main/assets/models/real_grass.apxmesh", gb))
            && gb.size() >= 16 && std::memcmp(gb.data(), "APXM", 4) == 0) {
            uint32_t vc = 0, ic = 0;
            std::memcpy(&vc, gb.data() + 8, 4); std::memcpy(&ic, gb.data() + 12, 4);
            size_t vb = (size_t)vc * 36, ib = (size_t)ic * 4;
            if (vc > 0 && ic >= 3 && 16 + vb + ib <= gb.size()) {
                grG.data.verts.resize(vc);
                for (uint32_t i = 0; i < vc; ++i) {
                    const uint8_t* p = gb.data() + 16 + (size_t)i * 36;
                    float f[8]; std::memcpy(f, p, 32);
                    grG.data.verts[i] = {f[0],f[1],f[2],f[3],f[4],f[5],f[6],f[7], 1.0f,1.0f,1.0f};
                }
                grG.data.indices.resize(ic);
                std::memcpy(grG.data.indices.data(), gb.data() + 16 + vb, ib);
                APEX_LOGI("Loaded real 3D grass.glb tuft (%u tris/clump)", ic / 3);
            }
        }
    }
    const bool kc = vk.rtSupported;
    fm.pineTrunk = vk.createInstancedMesh(ptG.data, pines, 0, kc);
    fm.pineCrown = vk.createInstancedMesh(pcG.data, pines, 0, kc);
    fm.broadTrunk = vk.createInstancedMesh(btG.data, broads, 0, false);
    fm.broadCrown = vk.createInstancedMesh(bcG.data, broads, 0, kc);
    fm.palmTrunk = vk.createInstancedMesh(palmTG.data, palms, 0, false);
    fm.palmCrown = vk.createInstancedMesh(palmCG.data, palms, 0, kc);
    fm.shrub = vk.createInstancedMesh(shG.data, shrubs, 0, false);
    if (io) {
        auto loadApxMesh = [&](const char* rel, MeshData& dst) -> bool {
            std::vector<uint8_t> mb;
            if (!io->readBinaryAsset(rel, mb) && !io->readBinaryAsset(std::string("src/main/assets/") + rel, mb)) return false;
            if (mb.size() < 16 || std::memcmp(mb.data(), "APXM", 4) != 0) return false;
            uint32_t vc = 0, ic = 0;
            std::memcpy(&vc, mb.data() + 8, 4); std::memcpy(&ic, mb.data() + 12, 4);
            size_t vb = (size_t)vc * 36, ib = (size_t)ic * 4;
            if (vc == 0 || ic < 3 || 16 + vb + ib > mb.size()) return false;
            dst.verts.resize(vc);
            for (uint32_t i = 0; i < vc; ++i) {
                const uint8_t* p = mb.data() + 16 + (size_t)i * 36;
                float f[8]; std::memcpy(f, p, 32);
                dst.verts[i] = {f[0],f[1],f[2],f[3],f[4],f[5],f[6],f[7], p[32]/255.0f,p[33]/255.0f,p[34]/255.0f};
            }
            dst.indices.resize(ic);
            std::memcpy(dst.indices.data(), mb.data() + 16 + vb, ib);
            return true;
        };
        if (loadApxMesh("models/cliff_rock.apxmesh", bdG.data)) {
            APEX_LOGI("Loaded real photogrammetry cliff/rock mesh (%zu tris, %zu instances)", bdG.data.indices.size()/3, boulders.size());
        }
        loadApxMesh("models/cliff_lod1.apxmesh", boulderLod1G.data);
    }
    fm.boulder = vk.createInstancedMesh(bdG.data, boulders, 0, kc);
    fm.pineTrunkLod1 = vk.uploadMesh(ptLod1.data, false);
    fm.pineCrownLod1 = vk.uploadMesh(pcLod1.data, false);
    fm.broadTrunkLod1 = vk.uploadMesh(btLod1.data, false);
    fm.broadCrownLod1 = vk.uploadMesh(bcLod1.data, false);
    fm.palmTrunkLod1 = vk.uploadMesh(palmTLod1.data, false);
    fm.palmCrownLod1 = vk.uploadMesh(palmCLod1.data, false);
    fm.boulderLod1 = vk.uploadMesh(boulderLod1G.data, false);
    fm.pineLod2 = vk.uploadMesh(pineLod2G.data, false);
    fm.broadLod2 = vk.uploadMesh(broadLod2G.data, false);
    fm.pineInsts = std::move(pines);
    fm.broadInsts = std::move(broads);
    fm.palmInsts = std::move(palms);
    fm.boulderInsts = std::move(boulders);
    fm.grassScratch.reserve(kMaxGrass);
    fm.grass = vk.createInstancedMesh(grG.data, {}, kMaxGrass, false);
    return fm;
}

void ForestMeshes::releaseCpuData() {
    pineTrunk.base.releaseCpuData();
    pineCrown.base.releaseCpuData();
    broadCrown.base.releaseCpuData();
    palmCrown.base.releaseCpuData();
    boulder.base.releaseCpuData();
}

void ForestMeshes::updateGrassRing(VkContext& vk, const TrackData& track, float cx, float cz, int quality, double nowMs, bool force) {
    if (!force && (nowMs - lastGrassMs) < 120.0) return;
    float step = quality == 2 ? 1.85f : (quality == 1 ? 2.25f : 3.05f);
    float rad  = quality == 2 ? 84.0f : (quality == 1 ? 74.0f : 62.0f);
    int gx0 = (int)std::floor(cx / step), gz0 = (int)std::floor(cz / step);
    if (!force && std::abs(gx0 - lastGX) < 2 && std::abs(gz0 - lastGZ) < 2) return;
    lastGX = gx0; lastGZ = gz0; lastGrassMs = nowMs;

    int half = (int)std::ceil(rad / step);
    grassScratch.clear();
    for (int dz = -half; dz <= half; ++dz) {
        for (int dx = -half; dx <= half; ++dx) {
            if (grassScratch.size() >= kMaxGrass) break;
            int ix = gx0 + dx, iz = gz0 + dz;
            float h1 = hash2(ix * 1.13f, iz * 1.71f);
            float h2 = hash2(ix * 3.71f + 7.2f, iz * 2.31f - 1.9f);
            float wx = (ix + (h1 - 0.5f) * 0.92f) * step;
            float wz = (iz + (h2 - 0.5f) * 0.92f) * step;
            if ((wx-cx)*(wx-cx) + (wz-cz)*(wz-cz) > rad*rad) continue;
            TrackQuery q = track.queryNearest(wx, wz);
            if (q.dist < kRoadHalfW + 1.0f) continue;
        if (track.isNearSubRoute(wx, wz, 6.8f)) continue;
            if ((q.sample.isAnyBridge || q.sample.isRiverFord) && q.dist < 16.0f) continue;
            if (q.sample.isAirport && q.dist < 68.0f) continue;
            if (q.sample.isCity && q.dist < 32.0f) continue;
            float wy = track.getTerrainHeight(wx, wz, &q);
            if (wy < kLakeY + 0.65f || wy > 98.0f) continue;
            if (std::fabs(track.getTerrainHeight(wx + 1.4f, wz) - wy) > 0.85f) continue;
            float h3 = hash2(ix * 5.3f, iz * 4.1f);
            grassScratch.push_back({wx, wy - 0.06f, wz, 0.72f + h3*0.62f, h1*kTwoPi, h2, (h3-0.5f)*0.35f, (h1-0.5f)*0.35f});
        }
    }
    vk.updateInstances(grass, grassScratch.data(), (uint32_t)grassScratch.size());
}

void ForestMeshes::destroy(VkContext& vk) {
    vk.destroyInstancedMesh(pineTrunk);
    vk.destroyInstancedMesh(pineCrown);
    vk.destroyInstancedMesh(broadTrunk);
    vk.destroyInstancedMesh(broadCrown);
    vk.destroyInstancedMesh(palmTrunk);
    vk.destroyInstancedMesh(palmCrown);
    vk.destroyInstancedMesh(shrub);
    vk.destroyInstancedMesh(boulder);
    vk.destroyInstancedMesh(grass);
    vk.destroyMesh(pineTrunkLod1);
    vk.destroyMesh(pineCrownLod1);
    vk.destroyMesh(broadTrunkLod1);
    vk.destroyMesh(broadCrownLod1);
    vk.destroyMesh(palmTrunkLod1);
    vk.destroyMesh(palmCrownLod1);
    vk.destroyMesh(boulderLod1);
    vk.destroyMesh(pineLod2);
    vk.destroyMesh(broadLod2);
}

} // namespace apex
