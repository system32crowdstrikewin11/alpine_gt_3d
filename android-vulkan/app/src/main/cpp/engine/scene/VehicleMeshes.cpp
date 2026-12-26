#include "VehicleMeshes.h"
#include "GeomBuilder.h"
#include <cmath>
#include <algorithm>
#include <vector>

namespace apex {

// Exact WebGL2 CAR_PAINTS palette (alpine_gt_3d_v2.html:1122-1129)
const CarPaint kCarPaints[6] = {
    {"SOLARIS RED",   {0.620f, 0.020f, 0.018f}, {0.950f, 0.180f, 0.080f}, 0.42f, 0.24f},
    {"ALPINE SILVER", {0.560f, 0.600f, 0.660f}, {0.900f, 0.940f, 0.980f}, 0.82f, 0.20f},
    {"MONACO BLUE",   {0.025f, 0.140f, 0.560f}, {0.160f, 0.520f, 0.940f}, 0.52f, 0.22f},
    {"EMERALD",       {0.015f, 0.260f, 0.120f}, {0.080f, 0.580f, 0.320f}, 0.48f, 0.23f},
    {"BURNT COPPER",  {0.580f, 0.160f, 0.020f}, {0.950f, 0.460f, 0.120f}, 0.62f, 0.22f},
    {"OBSIDIAN",      {0.030f, 0.035f, 0.050f}, {0.180f, 0.250f, 0.380f}, 0.72f, 0.18f},
};

void CarMeshes::destroy(VkContext& vk) {
    vk.destroyMesh(body); vk.destroyMesh(glass); vk.destroyMesh(trim);
    vk.destroyMesh(chrome); vk.destroyMesh(head); vk.destroyMesh(tail);
    vk.destroyMesh(tire); vk.destroyMesh(rim); vk.destroyMesh(brake);
    vk.destroyMesh(tfBody); vk.destroyMesh(tfGlass);
    vk.destroyMesh(flameOuter); vk.destroyMesh(flameInner); vk.destroyMesh(cone);
    vk.destroyMesh(smokeQuad); vk.destroyMesh(fwdArrow);
}

struct BodyStation {
    float z, wBot, wHip, wTop, yBot, yHip, yTop, crown;
};

struct CanopyStation {
    float z, wBot, wTop, yBot, yTop;
};

struct RingPt {
    float x, y, ao;
};

template <typename StationT, typename RingFn>
static void addLoft(GeomBuilder& G, const std::vector<StationT>& stList, RingFn ringFn) {
    std::vector<std::vector<RingPt>> rings;
    rings.reserve(stList.size());
    for (const auto& s : stList) rings.push_back(ringFn(s));
    const size_t NS = stList.size();
    const size_t M = rings[0].size();
    const uint32_t base = (uint32_t)G.data.verts.size();

    std::vector<std::vector<Vec3>> gridP(NS, std::vector<Vec3>(M));
    std::vector<std::vector<Vec3>> gridN(NS, std::vector<Vec3>(M, {0, 0, 0}));
    for (size_t si = 0; si < NS; ++si) {
        for (size_t j = 0; j < M; ++j) {
            gridP[si][j] = {rings[si][j].x, rings[si][j].y, stList[si].z};
        }
    }
    for (size_t si = 0; si + 1 < NS; ++si) {
        for (size_t j = 0; j < M; ++j) {
            size_t jn = (j + 1) % M;
            Vec3 p00 = gridP[si][j], p01 = gridP[si][jn];
            Vec3 p10 = gridP[si + 1][j];
            Vec3 e1 = p01 - p00;
            Vec3 e2 = p10 - p00;
            Vec3 fn = Vec3::cross(e1, e2);
            gridN[si][j] += fn; gridN[si][jn] += fn;
            gridN[si + 1][j] += fn; gridN[si + 1][jn] += fn;
        }
    }
    for (size_t si = 0; si < NS; ++si) {
        for (size_t j = 0; j < M; ++j) {
            Vec3 n = gridN[si][j].normalized();
            float ao = rings[si][j].ao;
            G.addVert(gridP[si][j], n, {(float)j / (float)M, (float)si / (float)(NS - 1)}, {ao, ao, ao});
        }
    }
    for (size_t si = 0; si + 1 < NS; ++si) {
        for (size_t j = 0; j < M; ++j) {
            uint32_t jn = (uint32_t)((j + 1) % M);
            uint32_t a = base + (uint32_t)(si * M + j);
            uint32_t b = base + (uint32_t)(si * M + jn);
            uint32_t c = base + (uint32_t)((si + 1) * M + jn);
            uint32_t d = base + (uint32_t)((si + 1) * M + j);
            G.addQuad(a, b, c, d);
        }
    }
    // Crisp flat-shaded outward-facing rear (-Z) and front (+Z) end caps
    for (int endIdx = 0; endIdx < 2; ++endIdx) {
        size_t end = endIdx == 0 ? 0 : (NS - 1);
        float z = stList[end].z;
        Vec3 fn = endIdx == 0 ? Vec3{0, 0, -1} : Vec3{0, 0, 1};
        float cy = 0.0f;
        for (size_t j = 0; j < M; ++j) cy += gridP[end][j].y;
        cy /= (float)M;
        uint32_t cc = G.addVert({0, cy, z}, fn, {0.5f, 0.5f}, {0.72f, 0.72f, 0.72f});
        std::vector<uint32_t> rIdx(M);
        for (size_t j = 0; j < M; ++j) {
            float ao = rings[end][j].ao * 0.90f;
            rIdx[j] = G.addVert(gridP[end][j], fn, {0.5f, 0.5f}, {ao, ao, ao});
        }
        for (size_t j = 0; j < M; ++j) {
            size_t jn = (j + 1) % M;
            if (endIdx == 0) G.addTri(cc, rIdx[jn], rIdx[j]);
            else G.addTri(cc, rIdx[j], rIdx[jn]);
        }
    }
}

static void addColorBox(GeomBuilder& g, float cx, float cy, float cz, float sx, float sy, float sz,
                        const Vec3& c, float botAO = 1.0f, float topAO = 1.0f) {
    float hx = sx * 0.5f, hy = sy * 0.5f, hz = sz * 0.5f;
    Vec3 cb = c * botAO, ct = c * topAO;
    auto quad = [&](Vec3 n, Vec3 p0, Vec3 p1, Vec3 p2, Vec3 p3, Vec3 c0, Vec3 c1, Vec3 c2, Vec3 c3) {
        uint32_t b = (uint32_t)g.data.verts.size();
        g.addVert(p0, n, {0, 0}, c0); g.addVert(p1, n, {1, 0}, c1);
        g.addVert(p2, n, {1, 1}, c2); g.addVert(p3, n, {0, 1}, c3);
        g.addQuad(b, b + 1, b + 2, b + 3);
    };
    quad({ 1,0,0}, {cx+hx,cy-hy,cz+hz},{cx+hx,cy-hy,cz-hz},{cx+hx,cy+hy,cz-hz},{cx+hx,cy+hy,cz+hz}, cb,cb,ct,ct);
    quad({-1,0,0}, {cx-hx,cy-hy,cz-hz},{cx-hx,cy-hy,cz+hz},{cx-hx,cy+hy,cz+hz},{cx-hx,cy+hy,cz-hz}, cb,cb,ct,ct);
    quad({ 0,1,0}, {cx-hx,cy+hy,cz+hz},{cx+hx,cy+hy,cz+hz},{cx+hx,cy+hy,cz-hz},{cx-hx,cy+hy,cz-hz}, ct,ct,ct,ct);
    quad({0,-1,0}, {cx-hx,cy-hy,cz-hz},{cx+hx,cy-hy,cz-hz},{cx+hx,cy-hy,cz+hz},{cx-hx,cy-hy,cz+hz}, cb,cb,cb,cb);
    quad({ 0,0,1}, {cx-hx,cy-hy,cz+hz},{cx+hx,cy-hy,cz+hz},{cx+hx,cy+hy,cz+hz},{cx-hx,cy+hy,cz+hz}, cb,cb,ct,ct);
    quad({0,0,-1}, {cx+hx,cy-hy,cz-hz},{cx-hx,cy-hy,cz-hz},{cx-hx,cy+hy,cz-hz},{cx+hx,cy+hy,cz-hz}, cb,cb,ct,ct);
}

static void addWheelRing(GeomBuilder& G, float r0, float r1, float x0, float x1, const Vec3& col, int seg = 22) {
    uint32_t base = (uint32_t)G.data.verts.size();
    for (int i = 0; i <= seg; ++i) {
        float a = ((float)i / seg) * kTwoPi;
        float ca = std::cos(a), sa = std::sin(a);
        G.addVert({x0, ca * r0, sa * r0}, Vec3{-0.4f, ca, sa}.normalized(), {(float)i / seg, 0.0f}, col);
        G.addVert({x1, ca * r1, sa * r1}, Vec3{ 0.4f, ca, sa}.normalized(), {(float)i / seg, 1.0f}, col);
    }
    for (int i = 0; i < seg; ++i) {
        uint32_t i0 = base + i * 2;
        G.addQuad(i0, i0 + 2, i0 + 3, i0 + 1);
        G.addQuad(i0, i0 + 1, i0 + 3, i0 + 2);
    }
}

static void addFlameCone(GeomBuilder& G, float rBase, float rTip, float len, int seg) {
    uint32_t base = (uint32_t)G.data.verts.size();
    for (int i = 0; i <= seg; ++i) {
        float u = (float)i / seg, ang = u * kTwoPi;
        float ca = std::cos(ang), sa = std::sin(ang);
        G.addVert({ca * rBase, sa * rBase, 0.0f}, Vec3{ca, sa, 0.2f}.normalized(), {u, 0.0f}, {1,1,1});
        G.addVert({ca * rTip,  sa * rTip, -len},  Vec3{ca, sa, 0.2f}.normalized(), {u, 1.0f}, {1,1,1});
    }
    for (int i = 0; i < seg; ++i) {
        uint32_t a = base + i * 2;
        G.addQuad(a, a + 1, a + 3, a + 2);
        G.addQuad(a, a + 2, a + 3, a + 1);
    }
}

// Verbatim port of alpine_gt_3d_v2.html buildSupercarMeshes (lines 3897-4179)
CarMeshes buildVehicleMeshes(VkContext& vk) {
    CarMeshes cm;
    GeomBuilder bodyG, glassG, trimG, chromeG, headG, tailG;

    auto sampleRing = [](const BodyStation& S) -> std::vector<RingPt> {
        bool nearW = (std::fabs(S.z - 1.36f) < 0.38f || std::fabs(S.z + 1.34f) < 0.40f);
        float aw = nearW ? 0.34f : 0.52f;
        float am = nearW ? 0.38f : 0.72f;
        float yArch = nearW ? (S.yBot + 0.42f) : (S.yBot + 0.14f);
        return {
            { 0.0f,           S.yBot - 0.02f,                     0.38f},
            { S.wBot * 0.82f, S.yBot,                             aw},
            { S.wBot,         yArch,                              am},
            { S.wHip,         lerpf(S.yBot, S.yHip, 0.62f),       0.92f},
            { S.wHip * 0.99f, S.yHip,                             1.00f},
            { S.wTop,         S.yTop,                             1.00f},
            { 0.0f,           S.yTop + S.crown,                   1.02f},
            {-S.wTop,         S.yTop,                             1.00f},
            {-S.wHip * 0.99f, S.yHip,                             1.00f},
            {-S.wHip,         lerpf(S.yBot, S.yHip, 0.62f),       0.92f},
            {-S.wBot,         yArch,                              am},
            {-S.wBot * 0.82f, S.yBot,                             aw},
        };
    };

    const std::vector<BodyStation> stations = {
        {-2.28f, 0.94f, 0.99f, 0.78f, 0.21f, 0.76f, 0.87f, 0.03f}, // sculpted rear lip/ducktail
        {-2.12f, 0.95f, 1.02f, 0.83f, 0.20f, 0.79f, 0.93f, 0.04f},
        {-1.85f, 0.97f, 1.05f, 0.86f, 0.18f, 0.83f, 0.97f, 0.04f},
        {-1.58f, 0.99f, 1.08f, 0.87f, 0.18f, 0.86f, 1.00f, 0.04f},
        {-1.34f, 1.00f, 1.11f, 0.87f, 0.19f, 0.88f, 1.01f, 0.04f}, // wide rear haunch flare
        {-1.02f, 0.98f, 1.06f, 0.84f, 0.17f, 0.83f, 0.97f, 0.03f},
        {-0.64f, 0.94f, 0.98f, 0.80f, 0.17f, 0.77f, 0.92f, 0.02f}, // deep aero side-intake cove
        {-0.18f, 0.93f, 0.97f, 0.79f, 0.16f, 0.76f, 0.90f, 0.02f},
        { 0.30f, 0.95f, 0.99f, 0.80f, 0.17f, 0.78f, 0.90f, 0.02f},
        { 0.76f, 0.96f, 1.02f, 0.81f, 0.17f, 0.80f, 0.88f, 0.03f},
        { 1.12f, 0.97f, 1.04f, 0.81f, 0.18f, 0.81f, 0.86f, 0.02f},
        { 1.36f, 0.97f, 1.05f, 0.80f, 0.18f, 0.80f, 0.84f, 0.02f}, // front fender crest
        { 1.68f, 0.94f, 0.99f, 0.76f, 0.18f, 0.72f, 0.75f, 0.01f},
        { 1.96f, 0.89f, 0.93f, 0.69f, 0.17f, 0.60f, 0.64f, 0.01f},
        { 2.18f, 0.81f, 0.85f, 0.60f, 0.17f, 0.50f, 0.54f, 0.01f},
        { 2.31f, 0.64f, 0.70f, 0.46f, 0.19f, 0.41f, 0.45f, 0.00f}, // razor nose
    };
    addLoft(bodyG, stations, sampleRing);

    // Teardrop fastback glass canopy / greenhouse + rear louvered engine bay cover
    const std::vector<CanopyStation> canopyStations = {
        {-1.62f, 0.64f, 0.48f, 0.96f, 0.99f},
        {-1.15f, 0.74f, 0.58f, 0.96f, 1.14f},
        {-0.48f, 0.77f, 0.60f, 0.92f, 1.25f},
        { 0.08f, 0.76f, 0.59f, 0.90f, 1.24f},
        { 0.56f, 0.73f, 0.56f, 0.88f, 1.11f},
        { 0.96f, 0.70f, 0.56f, 0.84f, 0.86f},
    };
    addLoft(glassG, canopyStations, [](const CanopyStation& S) -> std::vector<RingPt> {
        return {
            { 0.0f,   S.yBot - 0.04f, 0.30f},
            { S.wBot, S.yBot,         0.88f},
            { S.wTop, S.yTop,         1.00f},
            { 0.0f,   S.yTop + 0.04f, 1.02f},
            {-S.wTop, S.yTop,         1.00f},
            {-S.wBot, S.yBot,         0.88f},
        };
    });

    // Sculpted V12 engine bay visible through rear glass + intake plenum & red cam covers!
    addColorBox(trimG,   0.0f, 0.94f, -1.26f, 0.82f, 0.14f, 0.62f, {0.10f, 0.10f, 0.12f});
    addColorBox(chromeG, 0.0f, 1.01f, -1.24f, 0.46f, 0.05f, 0.50f, {0.82f, 0.84f, 0.88f});
    for (float s : {-1.0f, 1.0f}) {
        addColorBox(tailG, s * 0.25f, 1.01f, -1.24f, 0.08f, 0.04f, 0.46f, {0.82f, 0.08f, 0.06f});
        // Carbon engine bay diagonal X-brace struts
        addColorBox(chromeG, s * 0.28f, 1.05f, -1.16f, 0.025f, 0.025f, 0.44f, {0.72f, 0.75f, 0.80f});
    }
    // Rear engine louvers
    for (float lz : {-1.48f, -1.36f, -1.24f, -1.12f}) {
        addColorBox(trimG, 0.0f, 1.06f + (lz + 1.48f) * 0.25f, lz, 0.92f, 0.018f, 0.045f, {0.12f, 0.12f, 0.14f});
    }

    // Smooth curved body-colored roof crown + aero roof scoop / snorkel
    const std::vector<CanopyStation> roofStations = {
        {-0.72f, 0.55f, 0.42f, 1.19f, 1.23f},
        {-0.28f, 0.57f, 0.44f, 1.22f, 1.27f},
        { 0.14f, 0.56f, 0.43f, 1.21f, 1.26f},
    };
    addLoft(bodyG, roofStations, [](const CanopyStation& S) -> std::vector<RingPt> {
        return {
            { 0.0f,   S.yBot,          0.85f},
            { S.wBot, S.yBot,          0.95f},
            { S.wTop, S.yTop,          1.00f},
            { 0.0f,   S.yTop + 0.025f, 1.02f},
            {-S.wTop, S.yTop,          1.00f},
            {-S.wBot, S.yBot,          0.95f},
        };
    });
    addColorBox(trimG, 0.0f, 1.26f, -0.34f, 0.24f, 0.075f, 0.50f, {0.10f, 0.10f, 0.12f});
    addColorBox(bodyG, 0.0f, 1.28f, -0.38f, 0.20f, 0.055f, 0.44f, {1.0f, 1.0f, 1.0f}, 0.85f, 1.0f);

    // Side aero mirror stalks + sculpted mirror caps + amber LED turn strips
    for (float s : {-1.0f, 1.0f}) {
        addColorBox(trimG, s * 0.84f, 0.87f, 0.56f, 0.26f, 0.040f, 0.068f, {0.14f, 0.14f, 0.16f});
        addColorBox(bodyG, s * 0.99f, 0.91f, 0.54f, 0.22f, 0.088f, 0.135f, {1.0f, 1.0f, 1.0f}, 0.86f, 1.0f);
        addColorBox(headG, s * 1.05f, 0.91f, 0.60f, 0.10f, 0.020f, 0.032f, {1.0f, 0.72f, 0.24f});
    }

    // Swan-neck GT rear wing spoiler (twin sculpted stanchions + airfoil + Gurney flap + endplates)
    for (float s : {-1.0f, 1.0f}) {
        addColorBox(trimG, s * 0.42f, 1.08f, -1.96f, 0.045f, 0.36f, 0.24f, {0.12f, 0.12f, 0.14f});
        addColorBox(trimG, s * 0.92f, 1.24f, -2.07f, 0.032f, 0.26f, 0.42f, {0.14f, 0.14f, 0.16f});
        addColorBox(tailG, s * 0.94f, 1.24f, -2.28f, 0.015f, 0.18f, 0.035f, {0.95f, 0.14f, 0.10f});
    }
    addColorBox(bodyG, 0.0f, 1.26f, -2.09f, 1.86f, 0.055f, 0.34f, {1.0f, 1.0f, 1.0f}, 0.82f, 1.0f);
    addColorBox(trimG, 0.0f, 1.30f, -2.25f, 1.84f, 0.028f, 0.03f, {0.10f, 0.10f, 0.12f}); // Gurney flap

    // Carbon front splitter + corner dive-planes (canards) + hood extractor vent + side-skirt winglets + 7-fin diffuser!
    addColorBox(trimG, 0.0f, 0.145f, 2.21f, 1.86f, 0.05f, 0.40f, {0.12f, 0.12f, 0.14f});
    addColorBox(trimG, 0.0f, 0.72f,  1.44f, 0.68f, 0.03f, 0.30f, {0.06f, 0.06f, 0.07f}); // hood vent
    addColorBox(trimG, 0.0f, 0.17f, -2.18f, 1.84f, 0.18f, 0.38f, {0.10f, 0.10f, 0.12f});
    for (float fx : {-0.72f, -0.48f, -0.24f, 0.0f, 0.24f, 0.48f, 0.72f}) {
        addColorBox(trimG, fx, 0.185f, -2.30f, 0.026f, 0.16f, 0.22f, {0.08f, 0.08f, 0.10f});
    }
    // Central vertical F1 rain light inside diffuser!
    addColorBox(tailG, 0.0f, 0.22f, -2.38f, 0.06f, 0.13f, 0.04f, {1.4f, 0.14f, 0.10f});
    for (float s : {-1.0f, 1.0f}) {
        addColorBox(trimG, s * 0.90f, 0.26f, 2.08f, 0.16f, 0.032f, 0.24f, {0.12f, 0.12f, 0.14f}); // front canard
        addColorBox(trimG, s * 0.94f, 0.17f, 0.00f, 0.13f, 0.055f, 1.86f, {0.13f, 0.13f, 0.15f}); // side skirt
        addColorBox(trimG, s * 0.98f, 0.22f, -0.82f, 0.05f, 0.18f, 0.26f, {0.13f, 0.13f, 0.15f}); // rear aero fin
        // Recessed side intake cove + horizontal splitter vane (tucked flush!)
        addColorBox(trimG, s * 0.935f, 0.52f, -0.66f, 0.055f, 0.24f, 0.34f, {0.04f, 0.04f, 0.05f});
        addColorBox(chromeG, s * 0.968f, 0.52f, -0.66f, 0.018f, 0.025f, 0.30f, {0.36f, 0.38f, 0.42f});
        // Dark wheel-well liners tucked cleanly inside fenders
        addColorBox(trimG, s * 0.72f, 0.38f,  1.36f, 0.34f, 0.42f, 0.72f, {0.04f, 0.04f, 0.05f});
        addColorBox(trimG, s * 0.72f, 0.39f, -1.34f, 0.36f, 0.44f, 0.74f, {0.04f, 0.04f, 0.05f});
        // Side brake cooling ducts
        addColorBox(trimG, s * 0.62f, 0.30f, 2.24f, 0.32f, 0.16f, 0.10f, {0.05f, 0.05f, 0.06f});
    }
    // Front air intake mesh grille + horizontal aero slats
    addColorBox(trimG, 0.0f, 0.31f, 2.28f, 1.06f, 0.17f, 0.08f, {0.05f, 0.05f, 0.06f});
    for (float gy : {0.26f, 0.31f, 0.36f}) {
        addColorBox(chromeG, 0.0f, gy, 2.315f, 1.00f, 0.012f, 0.025f, {0.42f, 0.44f, 0.48f});
    }

    // Quad cylindrical 12-sided titanium exhaust pipes with heat-blued outer rim + hollow dark throat!
    cm.exhaustXs = {-0.60f, -0.44f, 0.44f, 0.60f};
    for (float ex : cm.exhaustXs) {
        const int seg = 12;
        uint32_t qb = (uint32_t)chromeG.data.verts.size();
        for (int i = 0; i <= seg; ++i) {
            float a = ((float)i / seg) * kTwoPi;
            float ca = std::cos(a), sa = std::sin(a);
            chromeG.addVert({ex + ca * 0.046f, 0.25f + sa * 0.046f, -2.24f}, {ca, sa, 0.0f}, {(float)i/seg, 0.0f}, {0.72f, 0.74f, 0.78f});
            chromeG.addVert({ex + ca * 0.048f, 0.25f + sa * 0.048f, -2.38f}, {ca, sa, -0.15f}, {(float)i/seg, 1.0f}, {0.42f, 0.66f, 0.96f}); // titanium heat blue tip!
        }
        for (int i = 0; i < seg; ++i) {
            uint32_t i0 = qb + i * 2;
            chromeG.addQuad(i0, i0 + 2, i0 + 3, i0 + 1);
            chromeG.addQuad(i0, i0 + 1, i0 + 3, i0 + 2);
        }
        addColorBox(trimG, ex, 0.25f, -2.36f, 0.056f, 0.056f, 0.03f, {0.02f, 0.02f, 0.025f});
    }

    // Twin-projector LED headlights sitting cleanly proud on the nose slope + signature DRL blades
    for (float s : {-1.0f, 1.0f}) {
        addColorBox(trimG, s * 0.60f, 0.545f, 2.08f, 0.36f, 0.095f, 0.14f, {0.05f, 0.05f, 0.07f});
        addColorBox(headG, s * 0.60f, 0.585f, 2.13f, 0.33f, 0.026f, 0.10f, {1.25f, 1.22f, 1.15f});
        addColorBox(headG, s * 0.51f, 0.540f, 2.14f, 0.080f, 0.052f, 0.05f, {1.5f, 1.46f, 1.38f});
        addColorBox(headG, s * 0.67f, 0.540f, 2.13f, 0.080f, 0.052f, 0.05f, {1.4f, 1.38f, 1.35f});
    }
    // Signature recessed black rear fascia + twin-blade LED tail-light bar + license plate recess (PROUD of z=-2.28!)
    addColorBox(trimG, 0.0f, 0.66f, -2.295f, 1.66f, 0.24f, 0.045f, {0.04f, 0.04f, 0.055f});
    addColorBox(trimG, 0.0f, 0.44f, -2.295f, 1.24f, 0.14f, 0.042f, {0.05f, 0.05f, 0.065f});
    addColorBox(chromeG, 0.0f, 0.44f, -2.318f, 0.38f, 0.10f, 0.016f, {0.72f, 0.74f, 0.78f}); // metallic rear plate
    addColorBox(tailG, 0.0f, 0.73f, -2.318f, 1.56f, 0.036f, 0.036f, {1.35f, 0.10f, 0.08f});
    addColorBox(tailG, 0.0f, 0.67f, -2.318f, 1.50f, 0.026f, 0.036f, {1.20f, 0.08f, 0.06f});
    for (float s : {-1.0f, 1.0f}) {
        addColorBox(tailG, s * 0.87f, 0.70f, -2.21f, 0.12f, 0.085f, 0.24f, {1.30f, 0.10f, 0.08f});
        // Rear cooling mesh vent bezels flanking plate
        addColorBox(chromeG, s * 0.48f, 0.44f, -2.316f, 0.34f, 0.016f, 0.014f, {0.28f, 0.30f, 0.34f});
        addColorBox(chromeG, s * 0.48f, 0.48f, -2.316f, 0.34f, 0.016f, 0.014f, {0.28f, 0.30f, 0.34f});
    }

    // 20" concave forged twin-spoke wheel (tire + alloy barrel + center-lock anodized nut + slotted rotor + 6-piston Brembo caliper!)
    GeomBuilder tireG, rimG, brakeG;
    const float R_OUT = 0.355f, R_RIM = 0.245f, W = 0.30f;
    addWheelRing(tireG, R_OUT, R_OUT, -W * 0.5f,  W * 0.5f,  {0.07f, 0.07f, 0.08f}, 28);
    addWheelRing(tireG, R_RIM, R_OUT,  W * 0.5f,  W * 0.42f, {0.09f, 0.09f, 0.10f}, 28);
    addWheelRing(tireG, R_OUT, R_RIM, -W * 0.42f, -W * 0.5f, {0.09f, 0.09f, 0.10f}, 28);
    addWheelRing(rimG,  R_RIM, R_RIM, -W * 0.36f,  W * 0.24f, {0.34f, 0.36f, 0.40f}, 28);
    addWheelRing(rimG,  R_RIM * 0.90f, R_RIM, W * 0.24f, W * 0.48f, {0.84f, 0.86f, 0.90f}, 28);
    auto addRadialSpoke = [&](GeomBuilder& G, float xFace, float xSign, float ang, float r0, float r1, float hw, const Vec3& col) {
        float ca = std::cos(ang), sa = std::sin(ang);
        float ty = -sa * hw, tz = ca * hw;
        Vec3 n{xSign, 0.0f, 0.0f};
        Vec3 p0{xFace, ca * r0 - ty, sa * r0 - tz};
        Vec3 p1{xFace, ca * r0 + ty, sa * r0 + tz};
        Vec3 p2{xFace + xSign * 0.028f, ca * r1 + ty * 0.72f, sa * r1 + tz * 0.72f}; // concave dish!
        Vec3 p3{xFace + xSign * 0.028f, ca * r1 - ty * 0.72f, sa * r1 - tz * 0.72f};
        uint32_t q = (uint32_t)G.data.verts.size();
        G.addVert(p0, n, {0,0}, col); G.addVert(p1, n, {1,0}, col);
        G.addVert(p2, n, {1,1}, col); G.addVert(p3, n, {0,1}, col);
        G.addQuad(q, q+1, q+2, q+3);
        G.addQuad(q, q+3, q+2, q+1);
    };
    for (int sp = 0; sp < 5; ++sp) {
        float baseA = ((float)sp / 5.0f) * kTwoPi;
        for (float fork : {-0.17f, 0.17f}) {
            addRadialSpoke(rimG,  W * 0.36f,  1.0f, baseA + fork, 0.052f, R_RIM * 0.95f, 0.015f, {0.90f, 0.92f, 0.96f});
            addRadialSpoke(rimG, -W * 0.32f, -1.0f, baseA + fork, 0.052f, R_RIM * 0.95f, 0.015f, {0.68f, 0.70f, 0.74f});
        }
    }
    addColorBox(rimG, 0.0f, 0.0f, 0.0f, W * 0.88f, 0.11f, 0.11f, {0.22f, 0.24f, 0.28f});
    addColorBox(brakeG, W * 0.42f, 0.0f, 0.0f, 0.04f, 0.068f, 0.068f, {0.92f, 0.14f, 0.10f}); // red center-lock nut!
    addWheelRing(brakeG, 0.06f, 0.195f, W * 0.13f, W * 0.175f, {0.64f, 0.66f, 0.70f}, 24);
    addWheelRing(brakeG, 0.02f, 0.08f,  W * 0.15f, W * 0.20f,  {0.20f, 0.22f, 0.26f}, 20);
    addColorBox(brakeG, W * 0.16f, 0.10f, -0.14f, 0.095f, 0.14f, 0.11f, {0.96f, 0.56f, 0.06f}); // 6-piston Brembo caliper
    addColorBox(brakeG, W * 0.16f, 0.17f, -0.07f, 0.090f, 0.07f, 0.09f, {0.96f, 0.56f, 0.06f});

    cm.wheelOffsets = {
        {-0.95f, R_OUT,  1.36f, true,  -1.0f},
        { 0.95f, R_OUT,  1.36f, true,   1.0f},
        {-0.97f, R_OUT, -1.34f, false, -1.0f},
        { 0.97f, R_OUT, -1.34f, false,  1.0f},
    };

    // Sculpted lofted AI traffic sedan + canopy
    GeomBuilder tfBodyG, tfGlassG;
    const std::vector<BodyStation> tfStations = {
        {-2.15f, 0.84f, 0.90f, 0.78f, 0.28f, 0.82f, 0.92f, 0.02f},
        {-1.55f, 0.88f, 0.94f, 0.82f, 0.22f, 0.88f, 0.96f, 0.02f},
        { 0.90f, 0.88f, 0.94f, 0.82f, 0.22f, 0.86f, 0.94f, 0.02f},
        { 1.78f, 0.84f, 0.88f, 0.74f, 0.22f, 0.72f, 0.76f, 0.02f},
        { 2.15f, 0.72f, 0.76f, 0.62f, 0.26f, 0.56f, 0.60f, 0.01f},
    };
    addLoft(tfBodyG, tfStations, sampleRing);
    for (float s : {-1.0f, 1.0f}) {
        addColorBox(tfBodyG, s * 0.80f, 0.34f,  1.30f, 0.24f, 0.62f, 0.62f, {0.14f, 0.14f, 0.16f});
        addColorBox(tfBodyG, s * 0.80f, 0.34f, -1.30f, 0.24f, 0.62f, 0.62f, {0.14f, 0.14f, 0.16f});
    }
    const std::vector<CanopyStation> tfCanopy = {
        {-1.30f, 0.74f, 0.60f, 0.92f, 1.38f},
        { 0.18f, 0.75f, 0.61f, 0.92f, 1.42f},
        { 0.95f, 0.72f, 0.60f, 0.90f, 0.93f},
    };
    addLoft(tfGlassG, tfCanopy, [](const CanopyStation& S) -> std::vector<RingPt> {
        return {
            { 0.0f,   S.yBot,         0.60f},
            { S.wBot, S.yBot,         0.86f},
            { S.wTop, S.yTop,         1.00f},
            { 0.0f,   S.yTop + 0.02f, 1.00f},
            {-S.wTop, S.yTop,         1.00f},
            {-S.wBot, S.yBot,         0.86f},
        };
    });

    // Multi-layered tapered HDR exhaust plasma flame cones
    GeomBuilder foG, fiG, coneG;
    addFlameCone(foG, 0.056f, 0.008f, 1.35f, 10);
    addFlameCone(fiG, 0.032f, 0.004f, 0.92f, 8);

    // Headlight volumetric beam cone quad
    coneG.addVert({-0.3f,  0.0f,  0.0f}, {0,1,0}, {0.5f, 0.0f}, {1,1,1});
    coneG.addVert({ 0.3f,  0.0f,  0.0f}, {0,1,0}, {0.5f, 0.0f}, {1,1,1});
    coneG.addVert({ 3.8f, -0.35f, 19.0f}, {0,1,0}, {1.0f, 1.0f}, {1,1,1});
    coneG.addVert({-3.8f, -0.35f, 19.0f}, {0,1,0}, {0.0f, 1.0f}, {1,1,1});
    coneG.addQuad(0, 1, 2, 3);
    coneG.addQuad(0, 3, 2, 1);

    // Smoke / water spray billboard quad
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

    const bool kc = vk.rtSupported;
    cm.body = vk.uploadMesh(bodyG.data, kc);
    cm.glass = vk.uploadMesh(glassG.data, kc);
    cm.trim = vk.uploadMesh(trimG.data, kc);
    cm.chrome = vk.uploadMesh(chromeG.data, false);
    cm.head = vk.uploadMesh(headG.data, false);
    cm.tail = vk.uploadMesh(tailG.data, false);
    cm.tire = vk.uploadMesh(tireG.data, false);
    cm.rim = vk.uploadMesh(rimG.data, false);
    cm.brake = vk.uploadMesh(brakeG.data, false);
    cm.tfBody = vk.uploadMesh(tfBodyG.data, kc);
    cm.tfGlass = vk.uploadMesh(tfGlassG.data, false);
    cm.flameOuter = vk.uploadMesh(foG.data, false);
    cm.flameInner = vk.uploadMesh(fiG.data, false);
    cm.cone = vk.uploadMesh(coneG.data, false);
    cm.smokeQuad = vk.uploadMesh(smG.data, false);
    cm.fwdArrow = vk.uploadMesh(arrG.data, false);
    return cm;
}

} // namespace apex
