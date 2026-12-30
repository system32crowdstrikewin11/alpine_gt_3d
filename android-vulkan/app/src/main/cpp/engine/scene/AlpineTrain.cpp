#include "AlpineTrain.h"
#include <cmath>
#include <algorithm>

namespace apex {

static constexpr float kRailOffset = 31.0f; // Safely outside highway shoulder & buildings
static constexpr float kRailDeckElev = 5.4f;
static constexpr float kTrainSpeedMps = 22.0f; // ~79 km/h scenic Alpine Express!

static void pushBox(MeshData& md, Vec3 c, Vec3 hx, Vec3 hy, Vec3 hz, Vec3 col) {
    auto addFace = [&](Vec3 n, Vec3 p0, Vec3 p1, Vec3 p2, Vec3 p3) {
        uint32_t b = (uint32_t)md.verts.size();
        md.verts.push_back({p0.x, p0.y, p0.z, n.x, n.y, n.z, 0.0f, 0.0f, col.x, col.y, col.z});
        md.verts.push_back({p1.x, p1.y, p1.z, n.x, n.y, n.z, 1.0f, 0.0f, col.x, col.y, col.z});
        md.verts.push_back({p2.x, p2.y, p2.z, n.x, n.y, n.z, 1.0f, 1.0f, col.x, col.y, col.z});
        md.verts.push_back({p3.x, p3.y, p3.z, n.x, n.y, n.z, 0.0f, 1.0f, col.x, col.y, col.z});
        md.indices.insert(md.indices.end(), {b, b + 1, b + 2, b, b + 2, b + 3});
    };
    Vec3 nx = hx.normalized(), ny = hy.normalized(), nz = hz.normalized();
    addFace( nz, c - hx - hy + hz, c + hx - hy + hz, c + hx + hy + hz, c - hx + hy + hz);
    addFace(nz * -1.0f, c + hx - hy - hz, c - hx - hy - hz, c - hx + hy - hz, c + hx + hy - hz);
    addFace( nx, c + hx - hy + hz, c + hx - hy - hz, c + hx + hy - hz, c + hx + hy + hz);
    addFace(nx * -1.0f, c - hx - hy - hz, c - hx - hy + hz, c - hx + hy + hz, c - hx + hy - hz);
    addFace( ny, c - hx + hy + hz, c + hx + hy + hz, c + hx + hy - hz, c - hx + hy - hz);
    addFace(ny * -1.0f, c - hx - hy - hz, c + hx - hy - hz, c + hx - hy + hz, c - hx - hy + hz);
}

static void pushAxisBox(MeshData& md, float cx, float cy, float cz, float wx, float wy, float wz, Vec3 col) {
    pushBox(md, {cx, cy, cz}, {wx * 0.5f, 0, 0}, {0, wy * 0.5f, 0}, {0, 0, wz * 0.5f}, col);
}

static TrackSample sampleRailTrack(const TrackData& track, float s) {
    float wrapS = std::fmod(s, track.totalLen);
    if (wrapS < 0.0f) wrapS += track.totalLen;
    TrackSample sp = track.sampleAtS(wrapS);
    Vec3 p = sp.pos + sp.right * kRailOffset;
    float gy = track.getTerrainHeight(p.x, p.z);
    // Smooth viaduct elevation above terrain, highway & lake!
    float subClear = track.isNearSubRoute(p.x, p.z, 18.0f) ? 7.4f : 3.4f;
    p.y = std::max({sp.pos.y + kRailDeckElev, gy + subClear, kLakeY + 6.0f});
    sp.pos = p;
    return sp;
}

void buildAlpineTrainMeshes(VkContext& vk, const TrackData& track, WorldMeshes& wm) {
    MeshData trackMd, locoMd, coachMd, glowMd;
    const int kRailSegs = 260;
    const float ds = track.totalLen / (float)kRailSegs;

    // 1) Elevated Viaduct Bed, Concrete Piers, Timber Sleepers & Twin Steel Rails
    for (int i = 0; i < kRailSegs; ++i) {
        TrackSample a = sampleRailTrack(track, (float)i * ds);
        TrackSample b = sampleRailTrack(track, (float)(i + 1) * ds);
        Vec3 mid = (a.pos + b.pos) * 0.5f;
        Vec3 d = b.pos - a.pos;
        float len = std::max(std::sqrt(d.x*d.x + d.y*d.y + d.z*d.z), 0.1f);
        Vec3 fwd = d * (1.0f / len);
        Vec3 rgt = Vec3{fwd.z, 0.0f, -fwd.x}.normalized();
        Vec3 up  = Vec3::cross(rgt, fwd).normalized();
        if (up.y < 0.0f) up = up * -1.0f;

        // Concrete viaduct box girder deck
        pushBox(trackMd, mid - up * 0.45f, rgt * 2.15f, up * 0.42f, fwd * (len * 0.52f), {0.42f, 0.44f, 0.47f});
        // Twin steel rails (1.435m standard gauge)
        for (float side : {-0.72f, 0.72f}) {
            pushBox(trackMd, mid + rgt * side + up * 0.08f, rgt * 0.06f, up * 0.09f, fwd * (len * 0.52f), {0.68f, 0.72f, 0.76f});
        }
        // Timber sleepers every segment
        pushBox(trackMd, mid - up * 0.01f, rgt * 1.35f, up * 0.05f, fwd * 0.16f, {0.26f, 0.19f, 0.14f});
        // Support viaduct column down to terrain every 3rd segment
        if (i % 3 == 0 && !track.isNearSubRoute(a.pos.x, a.pos.z, 10.5f)) {
            float gy = track.getTerrainHeight(a.pos.x, a.pos.z);
            float colTop = a.pos.y - 0.80f;
            float colBot = std::min(gy - 1.5f, kLakeY - 2.0f);
            float colH = std::max(colTop - colBot, 2.0f);
            pushBox(trackMd, {a.pos.x, colBot + colH * 0.5f, a.pos.z}, rgt * 0.85f, {0, colH * 0.5f, 0}, fwd * 0.85f, {0.36f, 0.38f, 0.41f});
        }
    }

    // 2) Alpine Express Aerodynamic Locomotive (length 15.2m, width 2.95m, height 3.9m)
    // Lower dark bogie skirt & coupler frame
    pushAxisBox(locoMd, 0.0f, 0.55f,  0.0f, 2.75f, 0.65f, 14.6f, {0.16f, 0.18f, 0.21f});
    // Main crimson-red Alpine Express body + white racing stripe
    pushAxisBox(locoMd, 0.0f, 2.15f, -0.4f, 2.96f, 2.55f, 13.0f, {0.78f, 0.12f, 0.14f});
    pushAxisBox(locoMd, 0.0f, 1.52f,  0.0f, 3.00f, 0.34f, 14.2f, {0.92f, 0.93f, 0.95f});
    // Tapered aerodynamic nose cone (+Z)
    pushAxisBox(locoMd, 0.0f, 1.75f,  6.85f, 2.72f, 1.65f, 2.0f, {0.80f, 0.13f, 0.15f});
    pushAxisBox(locoMd, 0.0f, 1.15f,  7.75f, 2.45f, 0.72f, 0.9f, {0.20f, 0.22f, 0.26f});
    // Dark tinted panoramic cab windshield & side windows
    pushAxisBox(locoMd, 0.0f, 2.65f,  6.35f, 2.58f, 0.92f, 1.15f, {0.10f, 0.16f, 0.24f});
    // Roof fairing + electrical pantograph frame
    pushAxisBox(locoMd, 0.0f, 3.60f, -0.4f, 2.40f, 0.36f, 12.2f, {0.28f, 0.30f, 0.34f});
    pushAxisBox(locoMd, 0.0f, 4.10f, -3.5f, 1.65f, 0.10f, 0.22f, {0.72f, 0.75f, 0.80f});
    pushAxisBox(locoMd, 0.0f, 3.88f, -3.5f, 0.12f, 0.45f, 1.40f, {0.55f, 0.58f, 0.62f});

    // Locomotive glowing dual headlights + warm cab strip (emissive mesh!)
    pushAxisBox(glowMd, -0.82f, 1.38f,  8.18f, 0.42f, 0.24f, 0.12f, {1.0f, 0.95f, 0.78f});
    pushAxisBox(glowMd,  0.82f, 1.38f,  8.18f, 0.42f, 0.24f, 0.12f, {1.0f, 0.95f, 0.78f});
    pushAxisBox(glowMd,  0.00f, 3.12f,  6.88f, 0.65f, 0.16f, 0.10f, {1.0f, 0.90f, 0.60f});

    // 3) Articulated Panoramic Passenger Coach (length 14.4m)
    pushAxisBox(coachMd, 0.0f, 0.55f,  0.0f, 2.75f, 0.65f, 13.8f, {0.16f, 0.18f, 0.21f});
    pushAxisBox(coachMd, 0.0f, 2.15f,  0.0f, 2.94f, 2.55f, 14.0f, {0.88f, 0.90f, 0.93f});
    pushAxisBox(coachMd, 0.0f, 1.25f,  0.0f, 2.98f, 0.62f, 14.05f, {0.76f, 0.12f, 0.15f});
    pushAxisBox(coachMd, 0.0f, 3.56f,  0.0f, 2.50f, 0.30f, 13.6f, {0.30f, 0.33f, 0.37f});
    // Panoramic dark tinted passenger window ribbon along both flanks + warm lit interior panes
    for (float side : {-1.49f, 1.49f}) {
        pushAxisBox(coachMd, side, 2.42f, 0.0f, 0.04f, 1.05f, 12.6f, {0.12f, 0.18f, 0.26f});
        for (int wi = -2; wi <= 2; ++wi) {
            pushAxisBox(coachMd, side * 1.008f, 2.42f, (float)wi * 2.35f, 0.03f, 0.78f, 1.55f, {0.96f, 0.84f, 0.58f});
        }
    }
    // Rubber inter-car vestibule bellows
    pushAxisBox(coachMd, 0.0f, 2.05f, 7.25f, 2.15f, 2.20f, 0.65f, {0.14f, 0.15f, 0.17f});

    wm.trainTrackMesh = vk.uploadMesh(trackMd, false);
    wm.trainLocoMesh  = vk.uploadMesh(locoMd, false);
    wm.trainCoachMesh = vk.uploadMesh(coachMd, false);
    wm.trainGlowMesh  = vk.uploadMesh(glowMd, false);
}

AlpineTrainState evaluateAlpineTrain(const TrackData& track, float timeSec) {
    AlpineTrainState st{};
    float headS = std::fmod(timeSec * kTrainSpeedMps, track.totalLen);
    if (headS < 0.0f) headS += track.totalLen;
    const float kSpacing = 15.6f;

    for (int i = 0; i < AlpineTrainState::kCarCount; ++i) {
        float carS = headS - (float)i * kSpacing;
        TrackSample spF = sampleRailTrack(track, carS + 4.0f);
        TrackSample spB = sampleRailTrack(track, carS - 4.0f);
        Vec3 pos = (spF.pos + spB.pos) * 0.5f;
        Vec3 d = spF.pos - spB.pos;
        float horiz = std::max(std::hypot(d.x, d.z), 1e-4f);
        float yaw = std::atan2(d.x, d.z);
        float pitch = -std::atan2(d.y, horiz);
        st.cars[i].pos = pos;
        st.cars[i].yaw = yaw;
        st.cars[i].model = Mat4::fromPosYawPitchRoll(pos.x, pos.y + 0.14f, pos.z, yaw, pitch, 0.0f);
    }
    st.headPos = st.cars[0].pos;
    return st;
}

} // namespace apex
