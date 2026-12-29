#include "JetMeshes.h"
#include "../platform/Platform.h"
#include <cstring>
#include "GeomBuilder.h"
#include <cmath>
#include <algorithm>

namespace apex {

void JetMeshes::destroy(VkContext& vk) {
    vk.destroyMesh(body);
    vk.destroyMesh(trim);
    vk.destroyMesh(canopy);
    vk.destroyMesh(cockpit);
    vk.destroyMesh(gear);
    vk.destroyMesh(navRed);
    vk.destroyMesh(navGreen);
    vk.destroyMesh(navWhite);
    vk.destroyMesh(flameOuter);
    vk.destroyMesh(flameInner);
    vk.destroyMesh(vaporCone);
}

static void addAirfoilQuad(GeomBuilder& g, const Vec3& p0, const Vec3& p1, const Vec3& p2, const Vec3& p3,
                           const Vec3& c, bool flip = false) {
    uint32_t b = (uint32_t)g.data.verts.size();
    Vec3 n = flip ? Vec3::cross(p3 - p0, p1 - p0).normalized()
                  : Vec3::cross(p1 - p0, p3 - p0).normalized();
    g.addVert(p0, n, {0,0}, c); g.addVert(p1, n, {1,0}, c);
    g.addVert(p2, n, {1,1}, c); g.addVert(p3, n, {0,1}, c);
    if (flip) g.addQuad(b, b+3, b+2, b+1);
    else      g.addQuad(b, b+1, b+2, b+3);
}

static void addSweptPanel(GeomBuilder& g,
                          const Vec3& rLE, const Vec3& rTE, float rThick,
                          const Vec3& tLE, const Vec3& tTE, float tThick,
                          const Vec3& upHint, const Vec3& colTop, const Vec3& colBot) {
    // 6-station diamond supersonic airfoil cross-section lofted root -> tip (super crisp & watertight!)
    auto makeSec = [&](const Vec3& le, const Vec3& te, float th) {
        Vec3 c35 = Vec3::lerp(le, te, 0.34f);
        Vec3 c68 = Vec3::lerp(le, te, 0.68f);
        return std::vector<Vec3>{
            le,
            c35 + upHint * (th * 0.55f),
            c68 + upHint * (th * 0.36f),
            te,
            c68 - upHint * (th * 0.30f),
            c35 - upHint * (th * 0.45f),
        };
    };
    auto A = makeSec(rLE, rTE, rThick);
    auto B = makeSec(tLE, tTE, tThick);
    const int N = 6;
    for (int i = 0; i < N; ++i) {
        int j = (i + 1) % N;
        bool top = (i < 3);
        Vec3 c = top ? colTop : colBot;
        addAirfoilQuad(g, A[i], B[i], B[j], A[j], c, false);
    }
    // Tip cap
    Vec3 tipC{0,0,0};
    for (const auto& p : B) tipC = tipC + p;
    tipC = tipC * (1.0f / (float)N);
    Vec3 tn = Vec3::cross(B[1] - B[0], B[4] - B[0]).normalized();
    uint32_t tb = (uint32_t)g.data.verts.size();
    for (int i = 0; i < N; ++i) g.addVert(B[i], tn, {0,0}, colTop);
    g.addVert(tipC, tn, {0.5f,0.5f}, colTop);
    for (int i = 0; i < N; ++i) {
        g.data.indices.push_back(tb + i);
        g.data.indices.push_back(tb + ((i + 1) % N));
        g.data.indices.push_back(tb + N);
    }
    // Root cap
    Vec3 rtC{0,0,0};
    for (const auto& p : A) rtC = rtC + p;
    rtC = rtC * (1.0f / (float)N);
    uint32_t rb = (uint32_t)g.data.verts.size();
    for (int i = 0; i < N; ++i) g.addVert(A[i], tn * -1.0f, {0,0}, colBot);
    g.addVert(rtC, tn * -1.0f, {0.5f,0.5f}, colBot);
    for (int i = 0; i < N; ++i) {
        g.data.indices.push_back(rb + ((i + 1) % N));
        g.data.indices.push_back(rb + i);
        g.data.indices.push_back(rb + N);
    }
}

static void addLoftRings(GeomBuilder& g, const std::vector<std::vector<Vec3>>& rings,
                         const Vec3& cTop, const Vec3& cBot, bool capFront = true, bool capBack = true) {
    int R = (int)rings.size();
    int N = (int)rings[0].size();
    uint32_t base = (uint32_t)g.data.verts.size();
    for (int r = 0; r < R; ++r) {
        float v = (float)r / (float)std::max(1, R - 1);
        for (int i = 0; i <= N; ++i) {
            const Vec3& p = rings[r][i % N];
            Vec3 c = (p.y > 1.72f) ? cTop : cBot;
            g.addVert(p, {0,1,0}, {(float)i / (float)N, v}, c);
        }
    }
    int stride = N + 1;
    for (int r = 0; r < R - 1; ++r) {
        for (int i = 0; i < N; ++i) {
            uint32_t i0 = base + r * stride + i;
            uint32_t i1 = i0 + 1;
            uint32_t i2 = i0 + stride + 1;
            uint32_t i3 = i0 + stride;
            g.addQuad(i0, i1, i2, i3);
        }
    }
    if (capFront) {
        Vec3 fc{0,0,0};
        for (int i = 0; i < N; ++i) fc = fc + rings[0][i];
        fc = fc * (1.0f / N);
        uint32_t ci = (uint32_t)g.data.verts.size();
        g.addVert(fc, {0,0,1}, {0.5f,0.5f}, cTop);
        for (int i = 0; i < N; ++i) {
            g.data.indices.push_back(ci);
            g.data.indices.push_back(base + i + 1);
            g.data.indices.push_back(base + i);
        }
    }
    if (capBack) {
        Vec3 bc{0,0,0};
        for (int i = 0; i < N; ++i) bc = bc + rings[R-1][i];
        bc = bc * (1.0f / N);
        uint32_t rLast = base + (R - 1) * stride;
        uint32_t ci = (uint32_t)g.data.verts.size();
        g.addVert(bc, {0,0,-1}, {0.5f,0.5f}, cBot);
        for (int i = 0; i < N; ++i) {
            g.data.indices.push_back(ci);
            g.data.indices.push_back(rLast + i);
            g.data.indices.push_back(rLast + i + 1);
        }
    }
}

static void addCylZ(GeomBuilder& g, float cx, float cy, float z0, float z1, float r0, float r1, int seg, const Vec3& c, bool cap = true) {
    uint32_t base = (uint32_t)g.data.verts.size();
    for (int i = 0; i <= seg; ++i) {
        float a = ((float)i / seg) * kTwoPi;
        float ca = std::cos(a), sa = std::sin(a);
        g.addVert({cx + ca * r0, cy + sa * r0, z0}, {ca, sa, 0}, {(float)i/seg, 0}, c);
        g.addVert({cx + ca * r1, cy + sa * r1, z1}, {ca, sa, 0}, {(float)i/seg, 1}, c);
    }
    for (int i = 0; i < seg; ++i) {
        uint32_t i0 = base + i * 2;
        g.addQuad(i0, i0 + 1, i0 + 3, i0 + 2);
    }
    if (cap) {
        uint32_t c0 = (uint32_t)g.data.verts.size();
        g.addVert({cx, cy, z0}, {0,0,-1}, {0.5f,0.5f}, c);
        for (int i = 0; i < seg; ++i) { g.data.indices.push_back(c0); g.data.indices.push_back(base + i*2 + 2); g.data.indices.push_back(base + i*2); }
        uint32_t c1 = (uint32_t)g.data.verts.size();
        g.addVert({cx, cy, z1}, {0,0,1}, {0.5f,0.5f}, c);
        for (int i = 0; i < seg; ++i) { g.data.indices.push_back(c1); g.data.indices.push_back(base + i*2 + 1); g.data.indices.push_back(base + i*2 + 3); }
    }
}

static void addWheel(GeomBuilder& g, float cx, float cy, float cz, float rad, float width) {
    // Axle along X
    int seg = 14;
    uint32_t base = (uint32_t)g.data.verts.size();
    float hx = width * 0.5f;
    for (int i = 0; i <= seg; ++i) {
        float a = ((float)i / seg) * kTwoPi;
        float ca = std::cos(a), sa = std::sin(a);
        g.addVert({cx - hx, cy + sa * rad, cz + ca * rad}, {0, sa, ca}, {(float)i/seg, 0}, {0.10f,0.10f,0.12f});
        g.addVert({cx + hx, cy + sa * rad, cz + ca * rad}, {0, sa, ca}, {(float)i/seg, 1}, {0.10f,0.10f,0.12f});
    }
    for (int i = 0; i < seg; ++i) {
        uint32_t i0 = base + i * 2;
        g.addQuad(i0, i0 + 2, i0 + 3, i0 + 1);
    }
    uint32_t cL = (uint32_t)g.data.verts.size();
    g.addVert({cx - hx, cy, cz}, {-1,0,0}, {0.5f,0.5f}, {0.62f,0.65f,0.70f});
    uint32_t cR = (uint32_t)g.data.verts.size();
    g.addVert({cx + hx, cy, cz}, { 1,0,0}, {0.5f,0.5f}, {0.62f,0.65f,0.70f});
    for (int i = 0; i < seg; ++i) {
        g.data.indices.push_back(cL); g.data.indices.push_back(base + i*2); g.data.indices.push_back(base + i*2 + 2);
        g.data.indices.push_back(cR); g.data.indices.push_back(base + i*2 + 3); g.data.indices.push_back(base + i*2 + 1);
    }
}

JetMeshes buildJetMeshes(VkContext& vk, const PlatformIO* io) {
    JetMeshes jm;
    GeomBuilder bodyG, trimG, canopyG, cockpitG, gearG, navRG, navGG, navWG, fOutG, fInG, vapG;

    // Stealth tactical two-tone grey-slate paint (top darker gunmetal, belly lighter ghost grey)
    const Vec3 cTop{0.46f, 0.50f, 0.56f};
    const Vec3 cBot{0.68f, 0.72f, 0.78f};
    const Vec3 cDark{0.14f, 0.16f, 0.19f};
    const Vec3 cAccent{0.92f, 0.36f, 0.10f}; // high-vis squadron stripe accent!

    // 1) Multi-station lofted chined stealth fuselage (nose z=+7.8m -> tail z=-6.4m; landing gear bottom y=0.0!)
    {
        struct Station { float z, cy, hw, hhTop, hhBot, chineDrop; };
        const Station st[] = {
            {  6.20f, 1.72f, 0.52f, 0.42f, 0.36f, 0.02f }, // forward radar radome join
            {  4.60f, 1.78f, 0.88f, 0.68f, 0.56f, 0.06f }, // forward cockpit chine
            {  2.80f, 1.82f, 1.24f, 0.80f, 0.66f, 0.10f }, // mid cockpit / DSI intake start
            {  1.00f, 1.84f, 1.62f, 0.88f, 0.72f, 0.12f }, // LERX wide stealth blending body
            { -1.20f, 1.82f, 1.86f, 0.84f, 0.70f, 0.10f }, // broad engine nacelle center
            { -3.60f, 1.78f, 1.76f, 0.76f, 0.62f, 0.06f }, // twin engine bay
            { -5.60f, 1.74f, 1.54f, 0.60f, 0.50f, 0.03f }, // exhaust deck shroud
            { -6.35f, 1.72f, 1.38f, 0.48f, 0.40f, 0.00f }, // tail beaver-tail edge
        };
        const int seg = 16;
        std::vector<std::vector<Vec3>> rings;
        for (const auto& s : st) {
            std::vector<Vec3> ring;
            for (int i = 0; i < seg; ++i) {
                float a = ((float)i / seg) * kTwoPi; // 0 = +X chine, PI/2 = top spine, PI = -X chine, 3PI/2 = belly
                float ca = std::cos(a), sa = std::sin(a);
                // Crisp stealth chine sharpness on sides (|sa| tiny -> pushed wide), smooth dorsal spine on top
                float chine = std::pow(std::fabs(ca), 0.72f) * (ca >= 0 ? 1.0f : -1.0f);
                float vy = sa >= 0 ? std::pow(sa, 0.85f) * s.hhTop : -std::pow(-sa, 0.90f) * s.hhBot;
                if (std::fabs(sa) < 0.25f) vy -= s.chineDrop * (1.0f - std::fabs(sa) * 4.0f);
                // Twin dorsal engine humps toward the rear
                if (s.z < 0.0f && sa > 0.25f) {
                    float hump = std::exp(-std::pow((std::fabs(chine) - 0.42f) * 3.8f, 2.0f)) * 0.24f * smoothstep(0.0f, -2.5f, s.z);
                    vy += hump;
                }
                ring.push_back({chine * s.hw, s.cy + vy, s.z});
            }
            rings.push_back(std::move(ring));
        }
        addLoftRings(bodyG, rings, cTop, cBot, false, true);
    }

    // 2) Pointed dark-composite radar nosecone + pitot spike
    addCylZ(trimG, 0.0f, 1.72f, 6.18f, 8.20f, 0.50f, 0.03f, 16, cDark, true);
    addCylZ(trimG, 0.0f, 1.72f, 8.20f, 9.05f, 0.028f, 0.008f, 8, {0.72f,0.75f,0.80f}, true);

    // 3) Diverterless Supersonic Side Intakes (DSI) + recessed dark fan bays
    for (float side : {-1.0f, 1.0f}) {
        addSweptPanel(bodyG,
            {side * 0.92f, 1.56f,  2.75f}, {side * 1.12f, 1.62f, -2.40f}, 0.82f,
            {side * 1.68f, 1.58f,  2.10f}, {side * 1.88f, 1.62f, -2.20f}, 0.64f,
            {0,1,0}, cTop, cBot);
        // Dark intake mouth recess facing forward (+Z)
        bodyG.addBox(side * 1.28f, 1.54f, 2.66f, 0.62f, 0.58f, 0.14f, cDark);
        trimG.addBox(side * 1.28f, 1.54f, 2.52f, 0.56f, 0.52f, 0.24f, {0.06f,0.06f,0.08f});
    }

    // 4) High-visibility Gold/Iridium Tinted Stealth Bubble Canopy + Interior Cockpit!
    {
        struct CSt { float z, cy, hw, hh; };
        const CSt cs[] = {
            { 4.55f, 2.28f, 0.34f, 0.16f },
            { 3.85f, 2.48f, 0.54f, 0.44f },
            { 2.75f, 2.52f, 0.58f, 0.54f },
            { 1.55f, 2.48f, 0.52f, 0.44f },
            { 0.55f, 2.38f, 0.36f, 0.22f },
        };
        std::vector<std::vector<Vec3>> cRings;
        for (const auto& s : cs) {
            std::vector<Vec3> r;
            for (int i = 0; i < 12; ++i) {
                float a = ((float)i / 12.0f) * kPi; // upper dome only
                r.push_back({std::cos(a) * s.hw, s.cy + std::sin(a) * s.hh, s.z});
            }
            for (int i = 1; i < 4; ++i) {
                float t = (float)i / 4.0f;
                r.push_back({lerpf(-s.hw, s.hw, t), s.cy, s.z});
            }
            cRings.push_back(std::move(r));
        }
        addLoftRings(canopyG, cRings, {0.88f, 0.68f, 0.22f}, {0.14f, 0.18f, 0.24f}, true, true);

        // Cockpit interior: dark tub, Martin-Baker ejection seat, glareshield, glowing green HUD, pilot helmet!
        cockpitG.addBox(0.0f, 2.26f, 2.85f, 0.86f, 0.24f, 2.30f, {0.12f,0.13f,0.15f});
        cockpitG.addBox(0.0f, 2.66f, 2.22f, 0.44f, 0.66f, 0.26f, {0.22f,0.24f,0.26f}); // ejection seat back
        cockpitG.addBox(0.0f, 3.04f, 2.20f, 0.34f, 0.18f, 0.22f, {0.92f,0.72f,0.16f}); // headrest stripe
        cockpitG.addBox(0.0f, 2.52f, 3.55f, 0.62f, 0.26f, 0.42f, {0.16f,0.17f,0.20f}); // glareshield
        cockpitG.addSphere(0.0f, 2.82f, 2.62f, 0.19f, 8, 12, {0.88f,0.90f,0.94f});     // pilot flight helmet
        cockpitG.addSphere(0.0f, 2.82f, 2.71f, 0.14f, 6, 10, {0.06f,0.08f,0.12f});     // tinted visor
        navWG.addBox(0.0f, 2.74f, 3.45f, 0.26f, 0.22f, 0.02f, {0.16f, 1.0f, 0.44f});    // green holographic HUD!
    }

    // 5) Swept Trapezoidal Stealth Main Wings + Wingtip Missile Rails + 4 AIM Missiles + 2 Drop Tanks!
    for (float side : {-1.0f, 1.0f}) {
        // Main swept delta wing (span ~10.8m)
        addSweptPanel(bodyG,
            {side * 1.48f, 1.82f,  1.25f}, {side * 1.48f, 1.80f, -3.55f}, 0.32f,
            {side * 5.45f, 1.76f, -1.85f}, {side * 5.45f, 1.75f, -3.25f}, 0.10f,
            {0,1,0}, cTop, cBot);
        // Squadron high-vis stripe on wing upper surface
        bodyG.addBox(side * 3.45f, 1.90f, -2.05f, 0.62f, 0.05f, 1.15f, cAccent);
        // Wingtip launch rail
        trimG.addBox(side * 5.50f, 1.76f, -2.45f, 0.14f, 0.14f, 1.85f, cDark);
        // Wingtip AIM-9X Sidewinder missile
        addCylZ(trimG, side * 5.55f, 1.76f, -3.25f, -1.20f, 0.075f, 0.075f, 8, {0.90f,0.92f,0.95f}, true);
        addCylZ(trimG, side * 5.55f, 1.76f, -1.20f, -0.95f, 0.075f, 0.015f, 8, cDark, true);
        // Underwing AIM-120 AMRAAM pylon + missile
        trimG.addBox(side * 3.85f, 1.56f, -2.10f, 0.08f, 0.36f, 1.10f, cDark);
        addCylZ(trimG, side * 3.85f, 1.32f, -3.15f, -0.70f, 0.095f, 0.095f, 8, {0.88f,0.90f,0.94f}, true);
        addCylZ(trimG, side * 3.85f, 1.32f, -0.70f, -0.40f, 0.095f, 0.018f, 8, cDark, true);
        // Underwing supersonic drop fuel tank
        trimG.addBox(side * 2.55f, 1.50f, -1.20f, 0.10f, 0.44f, 1.30f, cDark);
        addCylZ(bodyG, side * 2.55f, 1.12f, -2.65f, 0.55f, 0.24f, 0.24f, 10, cBot, true);
        addCylZ(bodyG, side * 2.55f, 1.12f,  0.55f, 1.25f, 0.24f, 0.02f, 10, cBot, true);
        addCylZ(bodyG, side * 2.55f, 1.12f, -3.30f, -2.65f, 0.04f, 0.24f, 10, cBot, true);

        // Horizontal all-moving stabilator
        addSweptPanel(bodyG,
            {side * 1.32f, 1.78f, -4.15f}, {side * 1.32f, 1.78f, -6.25f}, 0.18f,
            {side * 3.45f, 1.74f, -5.55f}, {side * 3.45f, 1.74f, -6.60f}, 0.07f,
            {0,1,0}, cTop, cBot);

        // Twin canted vertical tail fins (outward 24° stealth cant!)
        Vec3 cantN = Vec3{side * 0.91f, 0.41f, 0.0f}.normalized();
        addSweptPanel(bodyG,
            {side * 1.20f, 2.08f, -3.35f}, {side * 1.20f, 2.08f, -6.05f}, 0.20f,
            {side * 2.15f, 4.35f, -5.15f}, {side * 2.15f, 4.35f, -6.30f}, 0.08f,
            cantN, cTop, cBot);
        // Squadron tail tip stripe
        bodyG.addBox(side * 2.08f, 4.18f, -5.72f, 0.12f, 0.22f, 1.05f, cAccent);

        // Twin serrated thrust-vectoring exhaust nozzles
        addCylZ(trimG, side * 0.72f, 1.74f, -6.85f, -5.85f, 0.56f, 0.62f, 12, {0.20f,0.22f,0.26f}, true);
        addCylZ(trimG, side * 0.72f, 1.74f, -7.12f, -6.70f, 0.46f, 0.56f, 12, {0.34f,0.32f,0.30f}, false);
        // Hot dark turbine iris ring
        addCylZ(trimG, side * 0.72f, 1.74f, -6.86f, -6.65f, 0.40f, 0.40f, 10, {0.06f,0.06f,0.08f}, true);

        // Twin HDR Afterburner Plasma Cones (outer sheath + inner Mach shock-diamond core!)
        addCylZ(fOutG, side * 0.72f, 1.74f, -12.60f, -6.75f, 0.02f, 0.44f, 10, {1,1,1}, false);
        addCylZ(fInG,  side * 0.72f, 1.74f, -10.80f, -6.75f, 0.01f, 0.27f, 8,  {1,1,1}, false);
    }

    // Navigation strobes: port red, starboard green, dorsal white anti-collision strobe!
    navRG.addSphere(-5.55f, 1.78f, -2.55f, 0.11f, 6, 8, {1.0f, 0.12f, 0.08f});
    navGG.addSphere( 5.55f, 1.78f, -2.55f, 0.11f, 6, 8, {0.10f, 1.0f, 0.30f});
    navWG.addSphere( 0.0f,  2.65f, -3.50f, 0.10f, 6, 8, {1.0f, 0.96f, 0.88f});
    navWG.addSphere( 2.15f, 4.40f, -5.75f, 0.09f, 6, 8, {1.0f, 0.92f, 0.85f});
    navWG.addSphere(-2.15f, 4.40f, -5.75f, 0.09f, 6, 8, {1.0f, 0.92f, 0.85f});

    // 6) Retractable Tricycle Landing Gear (tires sit flush on y=0.0!)
    // Nose gear
    gearG.addCyl(0.0f, 0.28f, 4.65f, 0.075f, 0.09f, 1.25f, 8, {0.72f,0.74f,0.78f}, {0.82f,0.84f,0.88f}, false, false);
    addWheel(gearG, -0.14f, 0.26f, 4.65f, 0.26f, 0.14f);
    addWheel(gearG,  0.14f, 0.26f, 4.65f, 0.26f, 0.14f);
    // Main landing gear struts + thick tires
    for (float side : {-1.0f, 1.0f}) {
        gearG.addCyl(side * 1.55f, 0.38f, -1.65f, 0.10f, 0.12f, 1.28f, 8, {0.70f,0.72f,0.76f}, {0.80f,0.82f,0.86f}, false, false);
        gearG.addBox(side * 1.38f, 0.95f, -1.65f, 0.42f, 0.09f, 0.10f, {0.42f,0.44f,0.48f});
        addWheel(gearG, side * 1.62f, 0.38f, -1.65f, 0.38f, 0.24f);
    }

    // 7) Transonic Mach 1+ Vapor Cone Ring (rendered transparently via pipeFxAlpha_)
    addCylZ(vapG, 0.0f, 1.85f, -2.85f, 0.55f, 4.20f, 0.55f, 20, {0.95f,0.97f,1.0f}, false);

    bool loadedF15 = false;
    if (io) {
        std::vector<uint8_t> jb;
        if ((io->readBinaryAsset("models/f15_eagle.apxjet", jb) || io->readBinaryAsset("src/main/assets/models/f15_eagle.apxjet", jb))
            && jb.size() >= 16 && std::memcmp(jb.data(), "APXJ", 4) == 0) {
            size_t off = 16; MeshData* dsts[4] = {&bodyG.data, &trimG.data, &canopyG.data, &gearG.data}; bool ok = true;
            for (int pi = 0; pi < 4; ++pi) { dsts[pi]->verts.clear(); dsts[pi]->indices.clear(); }
            cockpitG.data.verts.clear(); cockpitG.data.indices.clear();
            for (int pi = 0; pi < 4; ++pi) {
                if (off + 8 > jb.size()) { ok = false; break; }
                uint32_t vc = 0, ic = 0;
                std::memcpy(&vc, jb.data() + off, 4); std::memcpy(&ic, jb.data() + off + 4, 4); off += 8;
                size_t vb = (size_t)vc * 28, ib = (size_t)ic * 4;
                if (off + vb + ib > jb.size()) { ok = false; break; }
                if (vc > 0 && ic >= 3) {
                    dsts[pi]->verts.resize(vc);
                    for (uint32_t i = 0; i < vc; ++i) {
                        const uint8_t* p = jb.data() + off + (size_t)i * 28;
                        float f[6]; std::memcpy(f, p, 24);
                        dsts[pi]->verts[i] = {f[0],f[1],f[2],f[3],f[4],f[5], 0.0f,0.0f, p[24]/255.0f,p[25]/255.0f,p[26]/255.0f};
                    }
                    dsts[pi]->indices.resize(ic);
                    std::memcpy(dsts[pi]->indices.data(), jb.data() + off + vb, ib);
                }
                off += vb + ib;
            }
            if (ok && bodyG.data.indices.size() >= 3) {
                loadedF15 = true;
                APEX_LOGI("Loaded real McDonnell Douglas F-15 Eagle (%zu body tris)", bodyG.data.indices.size()/3);
            }
        }
    }
    if (!loadedF15) {
        bodyG.computeSmoothNormals();
        canopyG.computeSmoothNormals();
        trimG.computeSmoothNormals();
    }

    jm.body = vk.uploadMesh(bodyG.data, true);     // keepCpu for RT BLAS!
    jm.canopy = vk.uploadMesh(canopyG.data, true); // keepCpu for RT BLAS!
    jm.trim = vk.uploadMesh(trimG.data, false);
    jm.cockpit = vk.uploadMesh(cockpitG.data, false);
    jm.gear = vk.uploadMesh(gearG.data, false);
    jm.navRed = vk.uploadMesh(navRG.data, false);
    jm.navGreen = vk.uploadMesh(navGG.data, false);
    jm.navWhite = vk.uploadMesh(navWG.data, false);
    jm.flameOuter = vk.uploadMesh(fOutG.data, false);
    jm.flameInner = vk.uploadMesh(fInG.data, false);
    jm.vaporCone = vk.uploadMesh(vapG.data, false);
    return jm;
}

} // namespace apex
