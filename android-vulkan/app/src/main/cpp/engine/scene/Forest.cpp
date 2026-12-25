#include "Forest.h"
#include "GeomBuilder.h"
#include <cmath>

namespace apex {

static constexpr uint32_t kMaxGrass = 16000;

static float seededRand(uint32_t& s) {
    s = s * 1664525u + 1013904223u;
    return (float)(s & 0xFFFFFFu) / (float)0x1000000u;
}

// Scalloped drooping evergreen branch whorl for majestic realistic alpine spruces
static void addPineTier(GeomBuilder& g, float y0, float h, float rBot, float rTop, int seg, float rotOff, const Vec3& cIn, const Vec3& cTip) {
    uint32_t tipIdx = g.addVert({0, y0 + h, 0}, {0, 1, 0}, {0.5f, 1.0f}, cTip);
    uint32_t baseIdx = (uint32_t)g.data.verts.size();
    for (int i = 0; i <= seg; ++i) {
        float u = (float)i / seg;
        float a = u * kTwoPi + rotOff;
        // Alternate protruding branch tips and recessed valleys with slight droop
        bool lobe = (i % 2 == 0);
        float r = rBot * (lobe ? 1.12f : 0.72f);
        float dy = lobe ? -0.32f : 0.16f;
        Vec3 p{std::cos(a) * r, y0 + dy, std::sin(a) * r};
        Vec3 n = Vec3{std::cos(a) * 0.86f, 0.50f, std::sin(a) * 0.86f}.normalized();
        Vec3 col = lobe ? cTip : cIn;
        g.addVert(p, n, {u, 0.0f}, col);
    }
    for (int i = 0; i < seg; ++i) g.addTri(baseIdx + i, baseIdx + i + 1, tipIdx);
    // Soft underside fill so low cameras never see hollow floating skirts
    uint32_t botC = g.addVert({0, y0 + 0.12f, 0}, {0, -1, 0}, {0.5f, 0.5f}, cIn * 0.55f);
    uint32_t botR = (uint32_t)g.data.verts.size();
    for (int i = 0; i <= seg; ++i) {
        float a = (float)i / seg * kTwoPi + rotOff;
        bool lobe = (i % 2 == 0);
        float r = rBot * (lobe ? 1.12f : 0.72f);
        float dy = lobe ? -0.32f : 0.16f;
        g.addVert({std::cos(a) * r, y0 + dy, std::sin(a) * r}, {0, -0.85f, 0}, {0, 0}, cIn * 0.65f);
    }
    for (int i = 0; i < seg; ++i) g.addTri(botC, botR + i + 1, botR + i);
    (void)rTop;
}

ForestMeshes buildForestAndProps(VkContext& vk, const TrackData& track) {
    ForestMeshes fm;

    // 1) Towering 15m Alpine Spruce with 6 scalloped drooping whorls + rich inner-crown AO
    GeomBuilder ptG, pcG;
    ptG.addCyl(0, -0.4f, 0, 0.42f, 0.10f, 12.8f, 8, {0.72f,0.58f,0.44f}, {0.58f,0.44f,0.34f}, false, true);
    addPineTier(pcG,  2.2f, 4.0f, 3.35f, 0.1f, 14, 0.00f, {0.03f,0.09f,0.04f}, {0.08f,0.22f,0.08f});
    addPineTier(pcG,  4.5f, 3.8f, 2.90f, 0.1f, 14, 0.45f, {0.035f,0.10f,0.045f}, {0.09f,0.24f,0.085f});
    addPineTier(pcG,  6.7f, 3.5f, 2.40f, 0.1f, 12, 0.22f, {0.04f,0.11f,0.05f}, {0.10f,0.26f,0.09f});
    addPineTier(pcG,  8.7f, 3.2f, 1.92f, 0.1f, 12, 0.68f, {0.045f,0.12f,0.055f}, {0.11f,0.28f,0.095f});
    addPineTier(pcG, 10.6f, 2.8f, 1.38f, 0.1f, 10, 0.15f, {0.05f,0.14f,0.06f}, {0.13f,0.31f,0.105f});
    addPineTier(pcG, 12.2f, 2.5f, 0.88f, 0.0f, 10, 0.52f, {0.06f,0.16f,0.065f}, {0.15f,0.34f,0.115f});

    // 2) Organic Multi-Lobed Broadleaf / Aspen Tree (7 overlapping displaced clusters)
    GeomBuilder btG, bcG;
    btG.addCyl(0, -0.3f, 0, 0.42f, 0.18f, 5.4f, 8, {0.68f,0.56f,0.44f}, {0.56f,0.45f,0.36f});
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
    addLobe(bcG,  0.0f, 6.2f,  0.0f, 2.35f, 1.95f, 2.35f, {0.11f,0.26f,0.09f}, {0.34f,0.56f,0.16f}, 0.22f);
    addLobe(bcG,  1.5f, 5.5f,  0.9f, 1.65f, 1.45f, 1.55f, {0.10f,0.24f,0.09f}, {0.31f,0.52f,0.15f}, 0.22f);
    addLobe(bcG, -1.4f, 5.4f, -0.8f, 1.60f, 1.38f, 1.52f, {0.10f,0.23f,0.08f}, {0.29f,0.49f,0.14f}, 0.22f);
    addLobe(bcG,  0.8f, 5.8f, -1.3f, 1.45f, 1.30f, 1.45f, {0.11f,0.25f,0.09f}, {0.32f,0.52f,0.15f}, 0.22f);
    addLobe(bcG, -1.1f, 5.7f,  1.2f, 1.52f, 1.32f, 1.40f, {0.12f,0.27f,0.10f}, {0.36f,0.58f,0.17f}, 0.22f);
    addLobe(bcG,  0.1f, 7.6f,  0.2f, 1.55f, 1.35f, 1.50f, {0.15f,0.32f,0.11f}, {0.42f,0.62f,0.19f}, 0.22f);

    // 3) Shrub & jagged alpine granite boulders
    GeomBuilder shG, bdG;
    addLobe(shG,  0.0f, 0.55f,  0.0f, 1.15f, 0.78f, 1.05f, {0.08f,0.20f,0.07f}, {0.26f,0.46f,0.14f}, 0.26f);
    addLobe(shG,  0.7f, 0.42f,  0.4f, 0.78f, 0.56f, 0.72f, {0.07f,0.18f,0.06f}, {0.22f,0.42f,0.12f}, 0.26f);
    addLobe(bdG,  0.0f, 0.42f,  0.0f, 1.55f, 0.92f, 1.25f, {0.34f,0.35f,0.37f}, {0.58f,0.57f,0.54f}, 0.36f);
    bdG.computeSmoothNormals();

    // 4) Lush 7-blade arched meadow grass clump (emerald base -> warm sunlit tip)
    GeomBuilder grG;
    for (int bi = 0; bi < 7; ++bi) {
        float ang = (float)bi / 7.0f * kTwoPi + (bi % 2) * 0.23f;
        float ca = std::cos(ang), sa = std::sin(ang);
        float ox = (float)(bi % 3 - 1) * 0.14f * ca;
        float oz = (float)(bi % 3 - 1) * 0.14f * sa;
        float hw = 0.082f, gh = 0.58f + (bi % 3) * 0.16f;
        float bend = 0.14f + (bi % 2) * 0.10f;
        uint32_t b0 = (uint32_t)grG.data.verts.size();
        grG.addVert({ox - ca*hw, 0.0f, oz - sa*hw}, {-sa, 0.45f, ca}, {0,0}, {0.08f,0.22f,0.06f});
        grG.addVert({ox + ca*hw, 0.0f, oz + sa*hw}, {-sa, 0.45f, ca}, {1,0}, {0.08f,0.22f,0.06f});
        grG.addVert({ox - ca*hw*0.55f + sa*bend*0.35f, gh*0.55f, oz - sa*hw*0.55f - ca*bend*0.35f}, {-sa, 0.65f, ca}, {0.1f,0.55f}, {0.18f,0.40f,0.10f});
        grG.addVert({ox + ca*hw*0.55f + sa*bend*0.35f, gh*0.55f, oz + sa*hw*0.55f - ca*bend*0.35f}, {-sa, 0.65f, ca}, {0.9f,0.55f}, {0.18f,0.40f,0.10f});
        grG.addVert({ox + sa*bend, gh, oz - ca*bend}, {-sa, 0.80f, ca}, {0.5f,1.0f}, {0.36f,0.60f,0.16f});
        grG.addQuad(b0, b0+1, b0+3, b0+2);
        grG.addTri(b0+2, b0+3, b0+4);
    }

    std::vector<InstanceData> pines, broads, shrubs, boulders;
    pines.reserve(4000); broads.reserve(1000); shrubs.reserve(900); boulders.reserve(600);
    uint32_t rng = 13379u;
    // Dense basin forest (3200 candidate placements!)
    for (int i = 0; i < 3200; ++i) {
        float a = seededRand(rng) * kTwoPi;
        float r = 65.0f + std::sqrt(seededRand(rng)) * 840.0f;
        float wx = std::cos(a) * r, wz = std::sin(a) * r;
        TrackQuery q = track.queryNearest(wx, wz);
        if (q.dist < kRoadHalfW + 6.5f) continue;
        float wy = track.getTerrainHeight(wx, wz, &q);
        if (wy < kLakeY + 0.9f || wy > 90.0f) continue;
        float slope = std::fabs(track.getTerrainHeight(wx + 2.0f, wz) - wy);
        if (slope > 1.55f) continue;
        InstanceData inst{wx, wy - 0.35f, wz, 0.82f + seededRand(rng) * 0.95f, seededRand(rng) * kTwoPi, seededRand(rng), (seededRand(rng)-0.5f)*0.07f, (seededRand(rng)-0.5f)*0.07f};
        if (wy < 36.0f && seededRand(rng) < 0.24f) broads.push_back(inst);
        else pines.push_back(inst);
    }
    // Lush towering double-row roadside corridor framing golden sunset god-rays!
    for (int i = 0; i < kTrackN; i += 2) {
        const auto& sp = track.samples[i];
        if (sp.isAnyBridge || sp.isTunnel) continue;
        for (float side : {-1.0f, 1.0f}) {
            if (seededRand(rng) > 0.82f) continue;
            float distOut = kRoadHalfW + 7.2f + seededRand(rng) * 20.0f;
            float wx = sp.pos.x + sp.right.x * side * distOut;
            float wz = sp.pos.z + sp.right.z * side * distOut;
            TrackQuery q = track.queryNearest(wx, wz);
            if (q.dist < kRoadHalfW + 6.2f) continue;
            float wy = track.getTerrainHeight(wx, wz, &q);
            if (wy < kLakeY + 0.9f || wy > 92.0f) continue;
            InstanceData inst{wx, wy - 0.32f, wz, 0.88f + seededRand(rng)*0.72f, seededRand(rng)*kTwoPi, seededRand(rng), (seededRand(rng)-0.5f)*0.05f, (seededRand(rng)-0.5f)*0.05f};
            if (seededRand(rng) < 0.22f) broads.push_back(inst);
            else pines.push_back(inst);
        }
    }
    for (int i = 0; i < 1100; ++i) {
        const auto& sp = track.samples[(int)(seededRand(rng) * kTrackN) % kTrackN];
        if (sp.isAnyBridge) continue;
        float side = seededRand(rng) < 0.5f ? -1.0f : 1.0f;
        float d = kRoadHalfW + 3.2f + seededRand(rng) * 28.0f;
        float wx = sp.pos.x + sp.right.x * side * d, wz = sp.pos.z + sp.right.z * side * d;
        float wy = track.getTerrainHeight(wx, wz);
        if (wy < kLakeY + 0.45f || wy > 96.0f) continue;
        InstanceData inst{wx, wy - 0.18f, wz, 0.65f + seededRand(rng)*1.15f, seededRand(rng)*kTwoPi, seededRand(rng), 0, 0};
        if (seededRand(rng) < 0.58f) shrubs.push_back(inst);
        else boulders.push_back(inst);
    }

    fm.pineTrunk = vk.createInstancedMesh(ptG.data, pines);
    fm.pineCrown = vk.createInstancedMesh(pcG.data, pines);
    fm.broadTrunk = vk.createInstancedMesh(btG.data, broads);
    fm.broadCrown = vk.createInstancedMesh(bcG.data, broads);
    fm.shrub = vk.createInstancedMesh(shG.data, shrubs);
    fm.boulder = vk.createInstancedMesh(bdG.data, boulders);
    fm.grassScratch.reserve(kMaxGrass);
    fm.grass = vk.createInstancedMesh(grG.data, {}, kMaxGrass);
    return fm;
}

void ForestMeshes::updateGrassRing(VkContext& vk, const TrackData& track, float cx, float cz, int quality, double nowMs, bool force) {
    if (!force && (nowMs - lastGrassMs) < 120.0) return;
    float step = quality == 2 ? 1.65f : (quality == 1 ? 2.05f : 2.75f);
    float rad  = quality == 2 ? 84.0f : (quality == 1 ? 72.0f : 58.0f);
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
            if (q.dist < kRoadHalfW + 1.05f) continue;
            if (q.sample.isAnyBridge && q.dist < 16.0f) continue;
            float wy = track.getTerrainHeight(wx, wz, &q);
            if (wy < kLakeY + 0.65f || wy > 94.0f) continue;
            float h3 = hash2(ix * 5.3f, iz * 4.1f);
            grassScratch.push_back({wx, wy - 0.06f, wz, 0.72f + h3*0.72f, h1*kTwoPi, h2, (h3-0.5f)*0.25f, (h1-0.5f)*0.25f});
        }
    }
    vk.updateInstances(grass, grassScratch.data(), (uint32_t)grassScratch.size());
}

void ForestMeshes::destroy(VkContext& vk) {
    vk.destroyInstancedMesh(pineTrunk);
    vk.destroyInstancedMesh(pineCrown);
    vk.destroyInstancedMesh(broadTrunk);
    vk.destroyInstancedMesh(broadCrown);
    vk.destroyInstancedMesh(shrub);
    vk.destroyInstancedMesh(boulder);
    vk.destroyInstancedMesh(grass);
}

} // namespace apex
