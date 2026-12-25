#include "VehicleMeshes.h"
#include "GeomBuilder.h"
#include <cmath>

namespace apex {

const CarPaint kCarPaints[6] = {
    {"SOLARIS RED",   {0.78f, 0.08f, 0.08f}, {1.00f, 0.36f, 0.18f}, 0.72f, 0.20f},
    {"ALPINE SILVER", {0.74f, 0.78f, 0.84f}, {0.96f, 0.98f, 1.00f}, 0.88f, 0.16f},
    {"MONACO BLUE",   {0.08f, 0.24f, 0.76f}, {0.32f, 0.62f, 1.00f}, 0.76f, 0.18f},
    {"EMERALD",       {0.04f, 0.42f, 0.26f}, {0.22f, 0.86f, 0.56f}, 0.74f, 0.20f},
    {"BURNT COPPER",  {0.78f, 0.34f, 0.06f}, {1.00f, 0.68f, 0.22f}, 0.80f, 0.19f},
    {"OBSIDIAN",      {0.10f, 0.11f, 0.14f}, {0.38f, 0.44f, 0.56f}, 0.82f, 0.17f},
};

void CarMeshes::destroy(VkContext& vk) {
    vk.destroyMesh(body); vk.destroyMesh(glass); vk.destroyMesh(trim);
    vk.destroyMesh(chrome); vk.destroyMesh(head); vk.destroyMesh(tail);
    vk.destroyMesh(tire); vk.destroyMesh(rim); vk.destroyMesh(brake);
    vk.destroyMesh(tfBody); vk.destroyMesh(tfGlass);
    vk.destroyMesh(flameOuter); vk.destroyMesh(flameInner); vk.destroyMesh(cone);
    vk.destroyMesh(smokeQuad); vk.destroyMesh(fwdArrow);
}

// Sculpted wide-body GT silhouette via lofted cross-section stations from tail (-2.26m) to nose (+2.24m)
static void addLoftedBody(GeomBuilder& bodyG, GeomBuilder& glassG) {
    struct Station { float z, wBot, wMid, wTop, yBot, yMid, yTop; };
    const Station st[] = {
        {-2.26f, 0.90f, 0.96f, 0.72f, 0.24f, 0.78f, 0.92f},
        {-1.85f, 1.00f, 1.04f, 0.76f, 0.20f, 0.80f, 0.98f},
        {-1.15f, 1.04f, 1.07f, 0.72f, 0.18f, 0.78f, 1.21f},
        {-0.25f, 1.00f, 1.02f, 0.68f, 0.18f, 0.74f, 1.24f},
        { 0.55f, 1.02f, 1.04f, 0.74f, 0.18f, 0.72f, 0.96f},
        { 1.35f, 1.00f, 1.03f, 0.82f, 0.18f, 0.64f, 0.74f},
        { 1.98f, 0.92f, 0.94f, 0.76f, 0.19f, 0.52f, 0.58f},
        { 2.26f, 0.76f, 0.78f, 0.60f, 0.21f, 0.42f, 0.47f},
    };
    const int NS = sizeof(st) / sizeof(st[0]);
    const int NP = 6; // symmetric ring around cross-section (0..5)
    std::vector<uint32_t> rings(NS * (NP + 1));
    for (int i = 0; i < NS; ++i) {
        const auto& s = st[i];
        float v = (float)i / (NS - 1);
        Vec3 pts[NP + 1] = {
            {-s.wBot, s.yBot, s.z}, {-s.wMid, s.yMid, s.z}, {-s.wTop, s.yTop, s.z},
            { s.wTop, s.yTop, s.z}, { s.wMid, s.yMid, s.z}, { s.wBot, s.yBot, s.z},
            {-s.wBot, s.yBot, s.z}
        };
        for (int p = 0; p <= NP; ++p) {
            rings[i * (NP + 1) + p] = bodyG.addVert(pts[p], {0,1,0}, {(float)p / NP, v}, {1,1,1});
        }
    }
    for (int i = 0; i < NS - 1; ++i) {
        for (int p = 0; p < NP; ++p) {
            uint32_t a = rings[i*(NP+1)+p], b = rings[i*(NP+1)+p+1];
            uint32_t c = rings[(i+1)*(NP+1)+p+1], d = rings[(i+1)*(NP+1)+p];
            bodyG.addQuad(a, d, c, b);
        }
    }
    // End caps
    uint32_t rC = bodyG.addVert({0, 0.56f, -2.26f}, {0,0,-1}, {0.5f,0.5f}, {1,1,1});
    uint32_t fC = bodyG.addVert({0, 0.34f,  2.26f}, {0,0, 1}, {0.5f,0.5f}, {1,1,1});
    for (int p = 0; p < NP; ++p) {
        bodyG.addTri(rC, rings[p], rings[p+1]);
        uint32_t base = (NS-1)*(NP+1);
        bodyG.addTri(fC, rings[base+p+1], rings[base+p]);
    }
    bodyG.computeSmoothNormals();

    // Tinted greenhouse canopy glass slightly proud over cabin stations
    glassG.addBox(0.0f, 1.03f, -0.22f, 1.44f, 0.44f, 2.02f, {1,1,1});
    for (auto& v : glassG.data.verts) {
        if (v.py > 1.05f) {
            v.px *= 0.88f;
            if (v.pz > 0.0f) v.pz *= 0.84f;
            if (v.pz < 0.0f) v.pz *= 0.90f;
            v.py = 1.245f;
        }
    }
    glassG.computeSmoothNormals();
}

static void addFlameCone(GeomBuilder& g, float rBase, float len, int seg) {
    // Tapered exhaust plasma cone extending along -Z with UV.y 0 (base) -> 1 (tip)
    uint32_t tip = g.addVert({0, 0, -len}, {0, 0, -1}, {0.5f, 1.0f}, {1,1,1});
    uint32_t base = (uint32_t)g.data.verts.size();
    for (int i = 0; i <= seg; ++i) {
        float u = (float)i / seg, a = u * kTwoPi;
        g.addVert({std::cos(a)*rBase, std::sin(a)*rBase, 0.0f}, {std::cos(a), std::sin(a), 0.2f}, {u, 0.0f}, {1,1,1});
    }
    for (int i = 0; i < seg; ++i) g.addTri(base + i, base + i + 1, tip);
}

CarMeshes buildVehicleMeshes(VkContext& vk) {
    CarMeshes cm;
    GeomBuilder bodyG, glassG, trimG, chromeG, headG, tailG;
    addLoftedBody(bodyG, glassG);

    // Side mirrors
    for (float s : {-1.0f, 1.0f}) {
        bodyG.addBox(s * 1.04f, 0.88f, 0.56f, 0.22f, 0.10f, 0.18f, {1,1,1});
        trimG.addBox(s * 0.96f, 0.85f, 0.56f, 0.10f, 0.08f, 0.08f, {1,1,1});
    }
    // Carbon rear GT wing + pylons + front splitter + rear diffuser + side skirts
    trimG.addBox(0.0f, 0.20f,  2.14f, 2.04f, 0.06f, 0.48f, {1,1,1});
    trimG.addBox(0.0f, 0.28f, -2.14f, 1.88f, 0.20f, 0.36f, {1,1,1});
    trimG.addBox(-0.98f, 0.20f, -0.05f, 0.18f, 0.09f, 2.90f, {1,1,1});
    trimG.addBox( 0.98f, 0.20f, -0.05f, 0.18f, 0.09f, 2.90f, {1,1,1});
    // Aggressive GT rear wing
    bodyG.addBox(0.0f, 1.24f, -2.02f, 1.98f, 0.06f, 0.34f, {1,1,1});
    trimG.addBox(-0.56f, 1.04f, -2.00f, 0.06f, 0.40f, 0.20f, {1,1,1});
    trimG.addBox( 0.56f, 1.04f, -2.00f, 0.06f, 0.40f, 0.20f, {1,1,1});
    trimG.addBox(-1.00f, 1.24f, -2.02f, 0.04f, 0.22f, 0.40f, {1,1,1});
    trimG.addBox( 1.00f, 1.24f, -2.02f, 0.04f, 0.22f, 0.40f, {1,1,1});

    // Quad chrome exhaust tips
    cm.exhaustXs = {-0.60f, -0.44f, 0.44f, 0.60f};
    for (float ex : cm.exhaustXs) {
        chromeG.addBox(ex, 0.25f, -2.30f, 0.10f, 0.09f, 0.14f, {1,1,1});
    }
    // Emissive LED DRL headlights & full-width tail light bar
    headG.addBox(-0.68f, 0.50f, 2.16f, 0.38f, 0.09f, 0.16f, {1,1,1});
    headG.addBox( 0.68f, 0.50f, 2.16f, 0.38f, 0.09f, 0.16f, {1,1,1});
    tailG.addBox( 0.00f, 0.78f, -2.26f, 1.72f, 0.08f, 0.06f, {1,1,1});

    // Wheel meshes (revolved around X axis!)
    GeomBuilder tireG, rimG, brakeG;
    auto addWheelCyl = [&](GeomBuilder& g, float rOut, float wHalf, int seg, const Vec3& c) {
        uint32_t base = (uint32_t)g.data.verts.size();
        for (int i = 0; i <= seg; ++i) {
            float a = (float)i / seg * kTwoPi;
            float cy = std::cos(a), sz = std::sin(a);
            g.addVert({-wHalf, cy*rOut, sz*rOut}, {0, cy, sz}, {(float)i/seg, 0}, c);
            g.addVert({ wHalf, cy*rOut, sz*rOut}, {0, cy, sz}, {(float)i/seg, 1}, c);
        }
        for (int i = 0; i < seg; ++i) g.addQuad(base+i*2, base+i*2+1, base+i*2+3, base+i*2+2);
        // Side caps
        for (float sx : {-wHalf, wHalf}) {
            uint32_t cc = g.addVert({sx, 0, 0}, {sx > 0 ? 1.0f : -1.0f, 0, 0}, {0.5f, 0.5f}, c);
            for (int i = 0; i < seg; ++i) {
                float a0 = (float)i/seg*kTwoPi, a1 = (float)(i+1)/seg*kTwoPi;
                uint32_t p1 = g.addVert({sx, std::cos(a0)*rOut, std::sin(a0)*rOut}, {sx>0?1.0f:-1.0f,0,0}, {0.5f,0.5f}, c);
                uint32_t p2 = g.addVert({sx, std::cos(a1)*rOut, std::sin(a1)*rOut}, {sx>0?1.0f:-1.0f,0,0}, {0.5f,0.5f}, c);
                if (sx > 0) g.addTri(cc, p1, p2); else g.addTri(cc, p2, p1);
            }
        }
    };
    addWheelCyl(tireG, 0.355f, 0.145f, 18, {1,1,1});
    addWheelCyl(rimG,  0.235f, 0.152f, 12, {1,1,1});
    addWheelCyl(brakeG, 0.18f, 0.156f, 10, {1,1,1});
    cm.wheelOffsets = {
        {-0.96f, 0.355f,  1.38f, true,  1.0f},
        { 0.96f, 0.355f,  1.38f, true,  1.0f},
        {-0.98f, 0.365f, -1.36f, false, 1.0f},
        { 0.98f, 0.365f, -1.36f, false, 1.0f},
    };

    // AI traffic sedan
    GeomBuilder tfBodyG, tfGlassG;
    tfBodyG.addBox(0, 0.56f, 0, 1.88f, 0.58f, 4.35f, {1,1,1});
    tfBodyG.addBox(0, 1.06f, -0.15f, 1.56f, 0.50f, 2.25f, {1,1,1});
    tfGlassG.addBox(0, 1.06f, -0.15f, 1.60f, 0.38f, 1.98f, {1,1,1});
    for (auto wo : cm.wheelOffsets) tfBodyG.addBox(wo.x * 0.94f, 0.33f, wo.z, 0.24f, 0.64f, 0.64f, {0.16f,0.16f,0.18f});

    // Exhaust HDR flame cones
    GeomBuilder foG, fiG, coneG;
    addFlameCone(foG, 0.085f, 1.35f, 10);
    addFlameCone(fiG, 0.048f, 0.92f, 8);
    // Volumetric headlight cone extending +Z
    coneG.addVert({-0.18f,  0.0f, 0.0f}, {0,1,0}, {0.3f, 0.0f}, {1,1,1});
    coneG.addVert({ 0.18f,  0.0f, 0.0f}, {0,1,0}, {0.7f, 0.0f}, {1,1,1});
    coneG.addVert({ 3.20f, -0.7f, 26.0f}, {0,1,0}, {1.0f, 1.0f}, {1,1,1});
    coneG.addVert({-3.20f, -0.7f, 26.0f}, {0,1,0}, {0.0f, 1.0f}, {1,1,1});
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
