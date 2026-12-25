#include "Forest.h"
#include "GeomBuilder.h"
#include <cmath>

namespace apex {

static constexpr uint32_t kMaxGrass = 8000;

static float seededRand(uint32_t& s) {
    s = s * 1664525u + 1013904223u;
    return (float)(s & 0xFFFFFFu) / (float)0x1000000u;
}

ForestMeshes buildForestAndProps(VkContext& vk, const TrackData& track) {
    ForestMeshes fm;

    // Pine trunk & tiered conifer crown prototypes
    GeomBuilder ptG, pcG;
    ptG.addCyl(0, 0.0f, 0, 0.34f, 0.14f, 7.2f, 7, {0.75f,0.62f,0.48f}, {0.65f,0.52f,0.40f}, false, true);
    pcG.addCyl(0, 2.1f, 0, 2.75f, 0.12f, 3.8f, 8, {0.10f,0.24f,0.12f}, {0.18f,0.36f,0.16f}, false, true);
    pcG.addCyl(0, 4.3f, 0, 2.25f, 0.10f, 3.5f, 8, {0.11f,0.27f,0.13f}, {0.20f,0.40f,0.17f}, false, true);
    pcG.addCyl(0, 6.2f, 0, 1.55f, 0.05f, 3.1f, 7, {0.13f,0.30f,0.14f}, {0.24f,0.45f,0.19f}, false, true);
    pcG.computeSmoothNormals();

    // Broadleaf trunk & lush rounded crown
    GeomBuilder btG, bcG;
    btG.addCyl(0, 0.0f, 0, 0.38f, 0.20f, 4.2f, 7, {0.72f,0.58f,0.45f}, {0.60f,0.48f,0.38f});
    auto addLobe = [&](GeomBuilder& g, float cx, float cy, float cz, float rx, float ry, float rz, const Vec3& c0, const Vec3& c1) {
        const int lat = 6, lon = 9;
        uint32_t base = (uint32_t)g.data.verts.size();
        for (int j = 0; j <= lat; ++j) {
            float v = (float)j / lat;
            float phi = v * kPi;
            float sp = std::sin(phi), cp = std::cos(phi);
            Vec3 c = Vec3::lerp(c0, c1, 1.0f - v);
            for (int i = 0; i <= lon; ++i) {
                float u = (float)i / lon, th = u * kTwoPi;
                Vec3 n{std::cos(th)*sp, cp, std::sin(th)*sp};
                g.addVert({cx + n.x*rx, cy + n.y*ry, cz + n.z*rz}, n, {u, v}, c);
            }
        }
        for (int j = 0; j < lat; ++j) {
            for (int i = 0; i < lon; ++i) {
                uint32_t i0 = base + j*(lon+1) + i;
                g.addQuad(i0, i0+lon+1, i0+lon+2, i0+1);
            }
        }
    };
    addLobe(bcG,  0.0f, 5.4f,  0.0f, 2.35f, 1.95f, 2.25f, {0.16f,0.34f,0.12f}, {0.36f,0.56f,0.18f});
    addLobe(bcG,  1.2f, 4.9f,  0.8f, 1.55f, 1.35f, 1.45f, {0.15f,0.32f,0.12f}, {0.34f,0.54f,0.18f});
    addLobe(bcG, -1.1f, 4.7f, -0.7f, 1.50f, 1.25f, 1.45f, {0.14f,0.30f,0.11f}, {0.31f,0.50f,0.16f});

    // Shrub & granite boulder prototypes
    GeomBuilder shG, bdG;
    addLobe(shG, 0, 0.55f, 0, 1.05f, 0.72f, 0.95f, {0.12f,0.28f,0.10f}, {0.26f,0.46f,0.16f});
    addLobe(bdG, 0, 0.45f, 0, 1.35f, 0.85f, 1.10f, {0.42f,0.42f,0.44f}, {0.62f,0.61f,0.58f});
    for (auto& v : bdG.data.verts) {
        float w = 0.82f + 0.34f * hash2(v.px * 3.1f + v.py * 2.2f, v.pz * 2.9f);
        v.px *= w; v.py *= w; v.pz *= w;
    }
    bdG.computeSmoothNormals();

    // 5-blade crossed meadow grass clump
    GeomBuilder grG;
    for (int bi = 0; bi < 5; ++bi) {
        float ang = (float)bi / 5.0f * kTwoPi;
        float ca = std::cos(ang), sa = std::sin(ang);
        float ox = (float)(bi % 2 ? 0.14f : -0.10f) * ca;
        float oz = (float)(bi % 2 ? 0.14f : -0.10f) * sa;
        float hw = 0.095f, gh = 0.66f + (bi % 3) * 0.14f;
        uint32_t b0 = (uint32_t)grG.data.verts.size();
        grG.addVert({ox - ca*hw, 0.0f, oz - sa*hw}, {-sa, 0.4f, ca}, {0,0}, {0.14f,0.28f,0.09f});
        grG.addVert({ox + ca*hw, 0.0f, oz + sa*hw}, {-sa, 0.4f, ca}, {1,0}, {0.14f,0.28f,0.09f});
        grG.addVert({ox + ca*0.04f, gh, oz + sa*0.04f}, {-sa, 0.7f, ca}, {0.5f,1}, {0.38f,0.62f,0.18f});
        grG.addTri(b0, b0+1, b0+2);
    }

    std::vector<InstanceData> pines, broads, shrubs, boulders;
    uint32_t rng = 13379u;
    for (int i = 0; i < 1900; ++i) {
        float a = seededRand(rng) * kTwoPi;
        float r = 90.0f + std::sqrt(seededRand(rng)) * 780.0f;
        float wx = std::cos(a) * r, wz = std::sin(a) * r;
        TrackQuery q = track.queryNearest(wx, wz);
        if (q.dist < kRoadHalfW + 8.5f) continue;
        float wy = track.getTerrainHeight(wx, wz, &q);
        if (wy < kLakeY + 1.1f || wy > 86.0f) continue;
        float slope = std::fabs(track.getTerrainHeight(wx + 2.0f, wz) - wy);
        if (slope > 1.35f) continue;
        InstanceData inst{wx, wy - 0.35f, wz, 0.85f + seededRand(rng) * 0.95f, seededRand(rng) * kTwoPi, seededRand(rng), (seededRand(rng)-0.5f)*0.08f, (seededRand(rng)-0.5f)*0.08f};
        if (wy < 32.0f && seededRand(rng) < 0.28f) broads.push_back(inst);
        else pines.push_back(inst);
    }
    // Scenic roadside trees framing the highway
    for (int i = 0; i < kTrackN; i += 4) {
        const auto& sp = track.samples[i];
        if (sp.isAnyBridge || sp.isTunnel) continue;
        for (float side : {-1.0f, 1.0f}) {
            if (seededRand(rng) > 0.65f) continue;
            float distOut = kRoadHalfW + 10.5f + seededRand(rng) * 18.0f;
            float wx = sp.pos.x + sp.right.x * side * distOut;
            float wz = sp.pos.z + sp.right.z * side * distOut;
            TrackQuery q = track.queryNearest(wx, wz);
            if (q.dist < kRoadHalfW + 8.5f) continue;
            float wy = track.getTerrainHeight(wx, wz, &q);
            if (wy < kLakeY + 1.0f || wy > 88.0f) continue;
            InstanceData inst{wx, wy - 0.3f, wz, 0.9f + seededRand(rng)*0.75f, seededRand(rng)*kTwoPi, seededRand(rng), 0, 0};
            if (seededRand(rng) < 0.30f) broads.push_back(inst);
            else pines.push_back(inst);
        }
    }
    for (int i = 0; i < 600; ++i) {
        const auto& sp = track.samples[(int)(seededRand(rng) * kTrackN) % kTrackN];
        if (sp.isAnyBridge) continue;
        float side = seededRand(rng) < 0.5f ? -1.0f : 1.0f;
        float d = kRoadHalfW + 3.8f + seededRand(rng) * 26.0f;
        float wx = sp.pos.x + sp.right.x * side * d, wz = sp.pos.z + sp.right.z * side * d;
        float wy = track.getTerrainHeight(wx, wz);
        if (wy < kLakeY + 0.5f || wy > 95.0f) continue;
        InstanceData inst{wx, wy - 0.15f, wz, 0.65f + seededRand(rng)*1.1f, seededRand(rng)*kTwoPi, seededRand(rng), 0, 0};
        if (seededRand(rng) < 0.55f) shrubs.push_back(inst);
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
    float step = quality == 2 ? 2.15f : (quality == 1 ? 2.65f : 3.50f);
    float rad  = quality == 2 ? 78.0f : (quality == 1 ? 66.0f : 54.0f);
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
            float wx = (ix + (h1 - 0.5f) * 0.9f) * step;
            float wz = (iz + (h2 - 0.5f) * 0.9f) * step;
            if ((wx-cx)*(wx-cx) + (wz-cz)*(wz-cz) > rad*rad) continue;
            TrackQuery q = track.queryNearest(wx, wz);
            if (q.dist < kRoadHalfW + 1.2f) continue;
            if (q.sample.isAnyBridge && q.dist < 16.0f) continue;
            float wy = track.getTerrainHeight(wx, wz, &q);
            if (wy < kLakeY + 0.65f || wy > 92.0f) continue;
            float h3 = hash2(ix * 5.3f, iz * 4.1f);
            grassScratch.push_back({wx, wy - 0.05f, wz, 0.72f + h3*0.62f, h1*kTwoPi, h2, (h3-0.5f)*0.3f, (h1-0.5f)*0.3f});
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
