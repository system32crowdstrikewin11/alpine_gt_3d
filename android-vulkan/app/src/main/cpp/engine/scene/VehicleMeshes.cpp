#include "VehicleMeshes.h"
#include "GeomBuilder.h"
#include <cmath>
#include <algorithm>

namespace apex {

const CarPaint kCarPaints[6] = {
    {"SOLARIS RED",   {0.68f, 0.03f, 0.04f}, {1.00f, 0.22f, 0.12f}, 0.42f, 0.18f},
    {"ALPINE SILVER", {0.72f, 0.76f, 0.83f}, {0.98f, 0.99f, 1.00f}, 0.88f, 0.12f},
    {"MONACO BLUE",   {0.04f, 0.20f, 0.78f}, {0.26f, 0.60f, 1.00f}, 0.48f, 0.16f},
    {"EMERALD",       {0.02f, 0.42f, 0.22f}, {0.18f, 0.86f, 0.50f}, 0.44f, 0.17f},
    {"BURNT COPPER",  {0.78f, 0.28f, 0.03f}, {1.00f, 0.64f, 0.18f}, 0.54f, 0.16f},
    {"OBSIDIAN",      {0.08f, 0.09f, 0.12f}, {0.36f, 0.44f, 0.60f}, 0.58f, 0.14f},
};

void CarMeshes::destroy(VkContext& vk) {
    vk.destroyMesh(body); vk.destroyMesh(glass); vk.destroyMesh(trim);
    vk.destroyMesh(chrome); vk.destroyMesh(head); vk.destroyMesh(tail);
    vk.destroyMesh(tire); vk.destroyMesh(rim); vk.destroyMesh(brake);
    vk.destroyMesh(tfBody); vk.destroyMesh(tfGlass);
    vk.destroyMesh(flameOuter); vk.destroyMesh(flameInner); vk.destroyMesh(cone);
    vk.destroyMesh(smokeQuad); vk.destroyMesh(fwdArrow);
}

// Closed smooth cross-section station loft with strictly outward CCW normals (fixes hollow rear cap!)
static void addClosedLoftGT(GeomBuilder& bodyG) {
    struct Station {
        float z;
        float wBot, wLow, wMid, wShoulder, wTop;
        float yBot, yLow, yMid, yShoulder, yTop;
        float crown; // subtle arched centerline raise
    };
    // 13 stations from rear transom (-2.28m) to aggressive nose (+2.30m)
    const Station st[] = {
        {-2.28f, 0.88f, 0.96f, 0.98f, 0.88f, 0.66f,  0.26f, 0.46f, 0.72f, 0.88f, 0.90f, 0.02f},
        {-2.05f, 0.94f, 1.02f, 1.04f, 0.94f, 0.72f,  0.22f, 0.44f, 0.74f, 0.92f, 0.95f, 0.03f},
        {-1.62f, 0.98f, 1.07f, 1.09f, 0.98f, 0.74f,  0.19f, 0.44f, 0.78f, 0.96f, 1.00f, 0.03f},
        {-1.22f, 0.99f, 1.08f, 1.10f, 0.96f, 0.70f,  0.18f, 0.45f, 0.78f, 0.95f, 1.02f, 0.04f},
        {-0.76f, 0.96f, 1.03f, 1.05f, 0.90f, 0.62f,  0.18f, 0.42f, 0.73f, 0.90f, 0.96f, 0.03f},
        {-0.18f, 0.95f, 1.01f, 1.03f, 0.88f, 0.64f,  0.18f, 0.42f, 0.72f, 0.89f, 0.92f, 0.02f},
        { 0.42f, 0.96f, 1.03f, 1.05f, 0.92f, 0.72f,  0.18f, 0.43f, 0.74f, 0.89f, 0.90f, 0.02f},
        { 0.96f, 0.98f, 1.06f, 1.08f, 0.96f, 0.78f,  0.18f, 0.44f, 0.73f, 0.83f, 0.82f, 0.02f},
        { 1.44f, 0.98f, 1.05f, 1.07f, 0.94f, 0.76f,  0.18f, 0.42f, 0.67f, 0.75f, 0.72f, 0.03f},
        { 1.88f, 0.94f, 1.00f, 1.01f, 0.88f, 0.68f,  0.19f, 0.37f, 0.56f, 0.63f, 0.60f, 0.02f},
        { 2.16f, 0.84f, 0.89f, 0.89f, 0.76f, 0.56f,  0.20f, 0.32f, 0.46f, 0.52f, 0.50f, 0.01f},
        { 2.30f, 0.66f, 0.70f, 0.70f, 0.58f, 0.42f,  0.22f, 0.29f, 0.38f, 0.43f, 0.42f, 0.00f},
    };
    const int NS = (int)(sizeof(st) / sizeof(st[0]));
    // 10-point symmetric ring going clockwise viewed from +Z: left bottom -> left top -> center -> right top -> right bottom
    const int NP = 10;
    std::vector<uint32_t> rings(NS * NP);
    for (int i = 0; i < NS; ++i) {
        const auto& s = st[i];
        float v = (float)i / (NS - 1);
        Vec3 pts[NP] = {
            {-s.wBot,      s.yBot,               s.z},
            {-s.wLow,      s.yLow,               s.z},
            {-s.wMid,      s.yMid,               s.z},
            {-s.wShoulder, s.yShoulder,          s.z},
            {-s.wTop,      s.yTop,               s.z},
            { 0.0f,        s.yTop + s.crown,     s.z},
            { s.wTop,      s.yTop,               s.z},
            { s.wShoulder, s.yShoulder,          s.z},
            { s.wMid,      s.yMid,               s.z},
            { s.wBot,      s.yBot,               s.z},
        };
        for (int p = 0; p < NP; ++p) {
            rings[i * NP + p] = bodyG.addVert(pts[p], {0, 1, 0}, {(float)p / (NP - 1), v}, {1, 1, 1});
        }
    }
    // Side & top quads (outward CCW normal: d-a = +Z, b-a = up/right -> (+Z) x (+Y) = -X left, (+Z) x (+X) = +Y top)
    for (int i = 0; i < NS - 1; ++i) {
        for (int p = 0; p < NP; ++p) {
            int pn = (p + 1) % NP;
            uint32_t a = rings[i * NP + p];
            uint32_t b = rings[i * NP + pn];
            uint32_t c = rings[(i + 1) * NP + pn];
            uint32_t d = rings[(i + 1) * NP + p];
            bodyG.addQuad(a, d, c, b);
        }
    }
    bodyG.computeSmoothNormals();

    // Separate flat-shaded rear transom & front nose caps so normals stay razor-crisp (-Z / +Z)!
    auto addCap = [&](int si, float nzSign, float cz, float cy) {
        const auto& s = st[si];
        Vec3 n{0, 0, nzSign};
        Vec3 pts[NP] = {
            {-s.wBot,      s.yBot,           s.z},
            {-s.wLow,      s.yLow,           s.z},
            {-s.wMid,      s.yMid,           s.z},
            {-s.wShoulder, s.yShoulder,      s.z},
            {-s.wTop,      s.yTop,           s.z},
            { 0.0f,        s.yTop + s.crown, s.z},
            { s.wTop,      s.yTop,           s.z},
            { s.wShoulder, s.yShoulder,      s.z},
            { s.wMid,      s.yMid,           s.z},
            { s.wBot,      s.yBot,           s.z},
        };
        uint32_t center = bodyG.addVert({0, cy, cz}, n, {0.5f, 0.5f}, {1, 1, 1});
        uint32_t base = (uint32_t)bodyG.data.verts.size();
        for (int p = 0; p < NP; ++p) bodyG.addVert(pts[p], n, {0.5f + pts[p].x * 0.4f, pts[p].y}, {1, 1, 1});
        for (int p = 0; p < NP; ++p) {
            int pn = (p + 1) % NP;
            // Looking from -Z toward +Z, p goes clockwise (left-down -> left-up -> top -> right), so CCW outward -Z is (center, pn, p)
            if (nzSign < 0.0f) bodyG.addTri(center, base + pn, base + p);
            else bodyG.addTri(center, base + p, base + pn);
        }
    };
    addCap(0, -1.0f, -2.28f, 0.58f);
    addCap(NS - 1, 1.0f, 2.30f, 0.32f);
}

// Sleek sculpted teardrop panoramic supercar canopy sitting proudly on the beltline
static void addCanopyAndPillars(GeomBuilder& bodyG, GeomBuilder& glassG) {
    struct CSt { float z, wB, wT, yB, yT; };
    const CSt cs[] = {
        {-1.42f, 0.72f, 0.48f, 0.96f, 1.01f}, // rear fastback edge
        {-0.96f, 0.76f, 0.54f, 0.92f, 1.18f}, // rear glass slope
        {-0.36f, 0.78f, 0.58f, 0.89f, 1.25f}, // roof apex
        { 0.24f, 0.77f, 0.56f, 0.88f, 1.21f}, // windshield header
        { 0.88f, 0.74f, 0.62f, 0.84f, 0.90f}, // cowl / windshield base
    };
    const int NC = (int)(sizeof(cs) / sizeof(cs[0]));
    const int NP = 8;
    std::vector<uint32_t> rings(NC * NP);
    for (int i = 0; i < NC; ++i) {
        const auto& s = cs[i];
        Vec3 pts[NP] = {
            {-s.wB, s.yB, s.z},
            {-s.wB * 0.92f, (s.yB + s.yT) * 0.52f, s.z},
            {-s.wT, s.yT - 0.01f, s.z},
            { 0.0f, s.yT + 0.025f, s.z},
            { s.wT, s.yT - 0.01f, s.z},
            { s.wB * 0.92f, (s.yB + s.yT) * 0.52f, s.z},
            { s.wB, s.yB, s.z},
            { 0.0f, s.yB, s.z},
        };
        for (int p = 0; p < NP; ++p) {
            rings[i * NP + p] = glassG.addVert(pts[p], {0, 1, 0}, {(float)p / (NP - 1), (float)i / (NC - 1)}, {1, 1, 1});
        }
    }
    for (int i = 0; i < NC - 1; ++i) {
        for (int p = 0; p < NP; ++p) {
            int pn = (p + 1) % NP;
            glassG.addQuad(rings[i * NP + p], rings[(i + 1) * NP + p], rings[(i + 1) * NP + pn], rings[i * NP + pn]);
        }
    }
    glassG.computeSmoothNormals();

    // Painted roof cap panel spanning between windshield header & rear deck for authentic GT contrast
    bodyG.addBox(0.0f, 1.245f, -0.06f, 1.06f, 0.038f, 0.72f, {1, 1, 1});
    // Subtle rear engine deck louvers / twin flying buttresses flanking fastback glass
    for (float s : {-1.0f, 1.0f}) {
        bodyG.addBox(s * 0.62f, 1.05f, -1.18f, 0.14f, 0.12f, 0.86f, {1, 1, 1});
    }
}

static void addTubeX(GeomBuilder& g, float x0, float x1, float r, int seg, const Vec3& c, bool capOut = false, bool capIn = false) {
    uint32_t base = (uint32_t)g.data.verts.size();
    for (int i = 0; i <= seg; ++i) {
        float a = (float)i / seg * kTwoPi;
        float cy = std::cos(a), sz = std::sin(a);
        g.addVert({x0, cy * r, sz * r}, {0, cy, sz}, {(float)i / seg, 0}, c);
        g.addVert({x1, cy * r, sz * r}, {0, cy, sz}, {(float)i / seg, 1}, c);
    }
    for (int i = 0; i < seg; ++i) g.addQuad(base + i * 2, base + i * 2 + 1, base + i * 2 + 3, base + i * 2 + 2);
    if (capOut) {
        uint32_t cc = g.addVert({x1, 0, 0}, {1, 0, 0}, {0.5f, 0.5f}, c);
        for (int i = 0; i < seg; ++i) {
            float a0 = (float)i / seg * kTwoPi, a1 = (float)(i + 1) / seg * kTwoPi;
            uint32_t p1 = g.addVert({x1, std::cos(a0) * r, std::sin(a0) * r}, {1, 0, 0}, {0.5f, 0.5f}, c);
            uint32_t p2 = g.addVert({x1, std::cos(a1) * r, std::sin(a1) * r}, {1, 0, 0}, {0.5f, 0.5f}, c);
            g.addTri(cc, p2, p1);
        }
    }
    if (capIn) {
        uint32_t cc = g.addVert({x0, 0, 0}, {-1, 0, 0}, {0.5f, 0.5f}, c);
        for (int i = 0; i < seg; ++i) {
            float a0 = (float)i / seg * kTwoPi, a1 = (float)(i + 1) / seg * kTwoPi;
            uint32_t p1 = g.addVert({x0, std::cos(a0) * r, std::sin(a0) * r}, {-1, 0, 0}, {0.5f, 0.5f}, c);
            uint32_t p2 = g.addVert({x0, std::cos(a1) * r, std::sin(a1) * r}, {-1, 0, 0}, {0.5f, 0.5f}, c);
            g.addTri(cc, p1, p2);
        }
    }
}

static void addExhaustPipeZ(GeomBuilder& chromeG, GeomBuilder& trimG, float cx, float cy, float cz, float r, float len) {
    const int seg = 14;
    uint32_t b = (uint32_t)chromeG.data.verts.size();
    for (int i = 0; i <= seg; ++i) {
        float a = (float)i / seg * kTwoPi;
        float ca = std::cos(a), sa = std::sin(a);
        chromeG.addVert({cx + ca * r, cy + sa * r, cz}, {ca, sa, 0}, {(float)i / seg, 0}, {1, 1, 1});
        chromeG.addVert({cx + ca * r, cy + sa * r, cz - len}, {ca, sa, 0}, {(float)i / seg, 1}, {1, 1, 1});
    }
    for (int i = 0; i < seg; ++i) chromeG.addQuad(b + i * 2, b + i * 2 + 2, b + i * 2 + 3, b + i * 2 + 1);
    // Bright bevel lip & dark recessed exhaust inner cap
    uint32_t inner = trimG.addVert({cx, cy, cz - len + 0.01f}, {0, 0, -1}, {0.5f, 0.5f}, {0.06f, 0.06f, 0.07f});
    uint32_t rimB = (uint32_t)trimG.data.verts.size();
    for (int i = 0; i <= seg; ++i) {
        float a = (float)i / seg * kTwoPi;
        trimG.addVert({cx + std::cos(a) * r * 0.86f, cy + std::sin(a) * r * 0.86f, cz - len}, {0, 0, -1}, {0.5f, 0.5f}, {0.04f, 0.04f, 0.05f});
    }
    for (int i = 0; i < seg; ++i) trimG.addTri(inner, rimB + i + 1, rimB + i);
}

static void addFlameCone(GeomBuilder& g, float rBase, float len, int seg) {
    uint32_t tip = g.addVert({0, 0, -len}, {0, 0, -1}, {0.5f, 1.0f}, {1, 1, 1});
    uint32_t base = (uint32_t)g.data.verts.size();
    for (int i = 0; i <= seg; ++i) {
        float u = (float)i / seg, a = u * kTwoPi;
        g.addVert({std::cos(a) * rBase, std::sin(a) * rBase, 0.0f}, {std::cos(a), std::sin(a), 0.2f}, {u, 0.0f}, {1, 1, 1});
    }
    for (int i = 0; i < seg; ++i) g.addTri(base + i, base + i + 1, tip);
}

CarMeshes buildVehicleMeshes(VkContext& vk) {
    CarMeshes cm;
    GeomBuilder bodyG, glassG, trimG, chromeG, headG, tailG;
    addClosedLoftGT(bodyG);
    addCanopyAndPillars(bodyG, glassG);

    // Side mirrors (sleek aero housings)
    for (float s : {-1.0f, 1.0f}) {
        bodyG.addBox(s * 1.06f, 0.90f, 0.52f, 0.22f, 0.085f, 0.16f, {1, 1, 1});
        trimG.addBox(s * 0.95f, 0.87f, 0.52f, 0.12f, 0.06f, 0.07f, {1, 1, 1});
        // Door side-intake aero blades & sculpted skirts
        trimG.addBox(s * 1.02f, 0.62f, -0.66f, 0.08f, 0.26f, 0.62f, {1, 1, 1});
        trimG.addBox(s * 1.00f, 0.20f, -0.02f, 0.14f, 0.075f, 2.75f, {1, 1, 1});
        // Front splitter corner canards
        trimG.addBox(s * 1.02f, 0.30f, 2.04f, 0.10f, 0.08f, 0.28f, {1, 1, 1});
    }

    // Aggressive carbon front splitter & recessed grille
    trimG.addBox(0.0f, 0.19f,  2.14f, 2.06f, 0.05f, 0.54f, {1, 1, 1});
    trimG.addBox(0.0f, 0.32f,  2.29f, 1.24f, 0.18f, 0.06f, {1, 1, 1});
    // Deep rear GT diffuser + 5 vertical aero fins
    trimG.addBox(0.0f, 0.27f, -2.23f, 1.90f, 0.22f, 0.22f, {1, 1, 1});
    for (float fx : {-0.76f, -0.32f, 0.0f, 0.32f, 0.76f}) {
        trimG.addBox(fx, 0.27f, -2.31f, 0.035f, 0.20f, 0.16f, {1, 1, 1});
    }
    // Lower rear license-plate & vent recess
    trimG.addBox(0.0f, 0.56f, -2.29f, 1.72f, 0.14f, 0.04f, {1, 1, 1});

    // Swan-neck carbon-accented GT rear wing with sculpted endplates
    trimG.addBox(0.0f, 1.22f, -2.06f, 2.04f, 0.052f, 0.34f, {1, 1, 1});
    bodyG.addBox(0.0f, 1.25f, -2.07f, 2.02f, 0.018f, 0.30f, {1, 1, 1}); // painted upper foil lip
    trimG.addBox(-0.52f, 1.04f, -2.00f, 0.055f, 0.42f, 0.22f, {1, 1, 1});
    trimG.addBox( 0.52f, 1.04f, -2.00f, 0.055f, 0.42f, 0.22f, {1, 1, 1});
    trimG.addBox(-1.02f, 1.22f, -2.06f, 0.036f, 0.24f, 0.44f, {1, 1, 1});
    trimG.addBox( 1.02f, 1.22f, -2.06f, 0.036f, 0.24f, 0.44f, {1, 1, 1});

    // Quad tubular chrome exhaust tips protruding from rear diffuser
    cm.exhaustXs = {-0.58f, -0.43f, 0.43f, 0.58f};
    for (float ex : cm.exhaustXs) {
        addExhaustPipeZ(chromeG, trimG, ex, 0.26f, -2.24f, 0.052f, 0.15f);
    }

    // Glowing HDR LED headlights (dual blade DRLs) & crisp full-width rear LED light bar + center brake strip
    headG.addBox(-0.68f, 0.52f, 2.18f, 0.36f, 0.07f, 0.14f, {1, 1, 1});
    headG.addBox( 0.68f, 0.52f, 2.18f, 0.36f, 0.07f, 0.14f, {1, 1, 1});
    // Rear full-width crisp LED light bar proud of rear transom (-2.28 -> -2.31)
    tailG.addBox( 0.00f, 0.74f, -2.30f, 1.72f, 0.068f, 0.045f, {1, 1, 1});
    tailG.addBox(-0.76f, 0.74f, -2.31f, 0.24f, 0.105f, 0.040f, {1, 1, 1});
    tailG.addBox( 0.76f, 0.74f, -2.31f, 0.24f, 0.105f, 0.040f, {1, 1, 1});
    tailG.addBox( 0.00f, 0.90f, -2.29f, 0.56f, 0.025f, 0.035f, {1, 1, 1});

    // Proper Contoured Supercar Wheels (FIXED: brake rotor recessed inside spokes, NOT sticking out!)
    GeomBuilder tireG, rimG, brakeG;
    // Rounded-shoulder 28-segment wide tire (inner radius = 0.235, outer = 0.355)
    {
        const int seg = 28;
        const float rIn = 0.235f, rOut = 0.355f, wH = 0.145f;
        const float prof[6][2] = {
            {-wH, rIn}, {-wH * 1.04f, 0.30f}, {-wH * 0.90f, rOut},
            { wH * 0.90f, rOut}, { wH * 1.04f, 0.30f}, { wH, rIn}
        };
        uint32_t base = (uint32_t)tireG.data.verts.size();
        for (int i = 0; i <= seg; ++i) {
            float a = (float)i / seg * kTwoPi;
            float cy = std::cos(a), sz = std::sin(a);
            for (int p = 0; p < 6; ++p) {
                Vec3 pos{prof[p][0], cy * prof[p][1], sz * prof[p][1]};
                Vec3 n{p < 2 ? -0.7f : (p > 3 ? 0.7f : 0.0f), cy, sz};
                tireG.addVert(pos, n.normalized(), {(float)i / seg, (float)p / 5.0f}, {1, 1, 1});
            }
        }
        for (int i = 0; i < seg; ++i) {
            for (int p = 0; p < 5; ++p) {
                uint32_t a = base + i * 6 + p;
                uint32_t b = base + (i + 1) * 6 + p;
                tireG.addQuad(a, b, b + 1, a + 1);
            }
        }
    }
    // Deep-dish forged 10-spoke alloy rim barrel + Y-spokes + center cap
    {
        addTubeX(rimG, -0.146f, 0.146f, 0.235f, 24, {1, 1, 1}, false, false);
        addTubeX(rimG,  0.115f, 0.148f, 0.055f, 12, {1, 1, 1}, true, true);
        addTubeX(rimG, -0.148f, -0.115f, 0.055f, 12, {1, 1, 1}, true, true);
        for (int sp = 0; sp < 5; ++sp) {
            float baseAng = (float)sp / 5.0f * kTwoPi;
            for (float fork : {-0.18f, 0.18f}) {
                float a = baseAng + fork;
                float cy = std::cos(a), sz = std::sin(a);
                // Spoke bar running radially from hub to outer rim lip on BOTH sides
                for (float sx : {-0.128f, 0.128f}) {
                    Vec3 p0{sx, cy * 0.05f, sz * 0.05f};
                    Vec3 p1{sx, cy * 0.23f, sz * 0.23f};
                    Vec3 tan{0, -sz * 0.017f, cy * 0.017f};
                    Vec3 out{sx > 0 ? 0.012f : -0.012f, 0, 0};
                    uint32_t q = (uint32_t)rimG.data.verts.size();
                    Vec3 n{sx > 0 ? 1.0f : -1.0f, 0, 0};
                    rimG.addVert(p0 - tan + out, n, {0, 0}, {1, 1, 1});
                    rimG.addVert(p0 + tan + out, n, {1, 0}, {1, 1, 1});
                    rimG.addVert(p1 + tan + out * 0.5f, n, {1, 1}, {1, 1, 1});
                    rimG.addVert(p1 - tan + out * 0.5f, n, {0, 1}, {1, 1, 1});
                    if (sx > 0) rimG.addQuad(q, q + 3, q + 2, q + 1);
                    else rimG.addQuad(q, q + 1, q + 2, q + 3);
                }
            }
        }
    }
    // Recessed steel brake disc sitting safely BEHIND the rim spokes
    addTubeX(brakeG, -0.085f, 0.085f, 0.175f, 18, {0.72f, 0.74f, 0.78f}, true, true);
    cm.wheelOffsets = {
        {-0.96f, 0.355f,  1.38f, true,  1.0f},
        { 0.96f, 0.355f,  1.38f, true,  1.0f},
        {-0.99f, 0.365f, -1.38f, false, 1.0f},
        { 0.99f, 0.365f, -1.38f, false, 1.0f},
    };

    // Sculpted AI traffic sedan
    GeomBuilder tfBodyG, tfGlassG;
    tfBodyG.addBox(0, 0.54f, 0, 1.88f, 0.54f, 4.35f, {1, 1, 1});
    tfBodyG.addBox(0, 1.02f, -0.18f, 1.54f, 0.44f, 2.15f, {1, 1, 1});
    tfGlassG.addBox(0, 1.02f, -0.18f, 1.58f, 0.34f, 1.92f, {1, 1, 1});
    for (auto wo : cm.wheelOffsets) tfBodyG.addBox(wo.x * 0.94f, 0.32f, wo.z, 0.24f, 0.62f, 0.62f, {0.14f, 0.14f, 0.16f});

    // Exhaust HDR flame cones
    GeomBuilder foG, fiG, coneG;
    addFlameCone(foG, 0.095f, 1.55f, 12);
    addFlameCone(fiG, 0.052f, 1.05f, 10);
    // Soft volumetric headlight cone extending +Z
    coneG.addVert({-0.16f, 0.0f, 0.0f}, {0, 1, 0}, {0.35f, 0.0f}, {1, 1, 1});
    coneG.addVert({ 0.16f, 0.0f, 0.0f}, {0, 1, 0}, {0.65f, 0.0f}, {1, 1, 1});
    coneG.addVert({ 3.80f, -0.68f, 30.0f}, {0, 1, 0}, {1.0f, 1.0f}, {1, 1, 1});
    coneG.addVert({-3.80f, -0.68f, 30.0f}, {0, 1, 0}, {0.0f, 1.0f}, {1, 1, 1});
    coneG.addQuad(0, 1, 2, 3);

    // Smoke billboard quad
    GeomBuilder smG;
    smG.addVert({-0.5f,-0.5f,0}, {0,0,1}, {0,0}, {1,1,1});
    smG.addVert({ 0.5f,-0.5f,0}, {0,0,1}, {1,0}, {1,1,1});
    smG.addVert({ 0.5f, 0.5f,0}, {0,0,1}, {1,1}, {1,1,1});
    smG.addVert({-0.5f, 0.5f,0}, {0,0,1}, {0,1}, {1,1,1});
    smG.addQuad(0, 1, 2, 3);

    // Glowing Forward (+Z) Guide Arrow for Manual Correction Mode
    GeomBuilder arrG;
    auto flatQ = [&](float x0, float z0, float x1, float z1, float y, float v0, float v1) {
        uint32_t b = (uint32_t)arrG.data.verts.size();
        arrG.addVert({x0,y,z0},{0,1,0},{0,v0},{1,1,1});
        arrG.addVert({x1,y,z0},{0,1,0},{1,v0},{1,1,1});
        arrG.addVert({x1,y,z1},{0,1,0},{1,v1},{1,1,1});
        arrG.addVert({x0,y,z1},{0,1,0},{0,v1},{1,1,1});
        arrG.addQuad(b, b+1, b+2, b+3);
    };
    auto flatT = [&](float ax, float az, float bx, float bz, float cx, float cz, float y, float v0, float v1) {
        uint32_t b = (uint32_t)arrG.data.verts.size();
        arrG.addVert({ax,y,az},{0,1,0},{0.0f,v0},{1,1,1});
        arrG.addVert({bx,y,bz},{0,1,0},{1.0f,v0},{1,1,1});
        arrG.addVert({cx,y,cz},{0,1,0},{0.5f,v1},{1,1,1});
        arrG.addTri(b, b+1, b+2);
    };
    flatQ(-0.14f, -2.85f, 0.14f, 2.55f, 0.14f, 0.0f, 0.44f);
    flatQ(-0.46f,  2.55f, 0.46f, 4.60f, 0.14f, 0.44f, 0.72f);
    flatT(-1.40f,  4.55f, 1.40f, 4.55f, 0.0f, 6.75f, 0.14f, 0.72f, 1.0f);

    cm.body = vk.uploadMesh(bodyG.data);
    cm.glass = vk.uploadMesh(glassG.data);
    cm.trim = vk.uploadMesh(trimG.data);
    cm.chrome = vk.uploadMesh(chromeG.data);
    cm.head = vk.uploadMesh(headG.data);
    cm.tail = vk.uploadMesh(tailG.data);
    cm.tire = vk.uploadMesh(tireG.data);
    cm.rim = vk.uploadMesh(rimG.data);
    cm.brake = vk.uploadMesh(brakeG.data);
    cm.tfBody = vk.uploadMesh(tfBodyG.data);
    cm.tfGlass = vk.uploadMesh(tfGlassG.data);
    cm.flameOuter = vk.uploadMesh(foG.data);
    cm.flameInner = vk.uploadMesh(fiG.data);
    cm.cone = vk.uploadMesh(coneG.data);
    cm.smokeQuad = vk.uploadMesh(smG.data);
    cm.fwdArrow = vk.uploadMesh(arrG.data);
    return cm;
}

} // namespace apex
