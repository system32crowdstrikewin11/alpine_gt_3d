#include "VehicleMeshes.h"
#include "GeomBuilder.h"
#include "../platform/Platform.h"
#include <cmath>
#include <cstring>
#include <algorithm>
#include <vector>

namespace apex {

static bool loadBuiltinApxCar(VkContext& vk, const PlatformIO* io, CarMeshes& cm) {
    if (!io) return false;
    std::vector<uint8_t> bytes;
    if (!io->readBinaryAsset("models/su7_ultra.apxcar", bytes) &&
        !io->readBinaryAsset("src/main/assets/models/su7_ultra.apxcar", bytes)) {
        return false;
    }
    if (bytes.size() < 128 || std::memcmp(bytes.data(), "APXC", 4) != 0) return false;
    uint32_t ver = 0, numB = 0;
    std::memcpy(&ver, bytes.data() + 4, 4);
    std::memcpy(&numB, bytes.data() + 8, 4);
    if (ver != 1 || numB != 9) return false;

    float dims4[4]{}, wOff[20]{}, exXs[4]{};
    std::memcpy(dims4, bytes.data() + 16, 16);
    std::memcpy(wOff,  bytes.data() + 32, 80);
    std::memcpy(exXs,  bytes.data() + 112, 16);

    const bool kc = vk.rtSupported;
    GpuMesh* dsts[9] = {&cm.body, &cm.glass, &cm.trim, &cm.chrome, &cm.head, &cm.tail, &cm.tire, &cm.rim, &cm.brake};
    bool keepCpu[9]  = {kc, kc, kc, false, false, false, false, false, false};

    size_t off = 128;
    uint32_t totTris = 0;
    for (uint32_t bi = 0; bi < 9; ++bi) {
        if (off + 8 > bytes.size()) return false;
        uint32_t vc = 0, ic = 0;
        std::memcpy(&vc, bytes.data() + off, 4);
        std::memcpy(&ic, bytes.data() + off + 4, 4);
        off += 8;
        size_t vBytes = (size_t)vc * 28;
        size_t iBytes = (size_t)ic * 4;
        if (off + vBytes + iBytes > bytes.size()) return false;
        if (vc > 0 && ic >= 3) {
            MeshData md;
            md.verts.resize(vc);
            for (uint32_t i = 0; i < vc; ++i) {
                const uint8_t* p = bytes.data() + off + (size_t)i * 28;
                float f[6];
                std::memcpy(f, p, 24);
                md.verts[i] = {f[0], f[1], f[2], f[3], f[4], f[5], 0.0f, 0.0f,
                               p[24] / 255.0f, p[25] / 255.0f, p[26] / 255.0f};
            }
            md.indices.resize(ic);
            std::memcpy(md.indices.data(), bytes.data() + off + vBytes, iBytes);
            *dsts[bi] = vk.uploadMesh(md, keepCpu[bi]);
            totTris += ic / 3;
        }
        off += vBytes + iBytes;
    }
    if (cm.body.indexCount < 3) return false;
    cm.wheelOffsets.clear();
    for (int i = 0; i < 4; ++i) {
        cm.wheelOffsets.push_back({wOff[i*5+0], wOff[i*5+1], wOff[i*5+2], wOff[i*5+3] > 0.5f, wOff[i*5+4]});
    }
    cm.exhaustXs.assign(exXs, exXs + 4);
    cm.wheelRadius = clampf(dims4[0], 0.25f, 0.50f);
    cm.isBuiltInApxCar = true;
    APEX_LOGI("Loaded built-in Xiaomi SU7 Ultra (%u tris, wheelR=%.3fm)", totTris, cm.wheelRadius);
    return true;
}

// Slot 0 defaults to SU7 Ultra Lightning Yellow
const char* kCharIds[kCharCount] = {
    "citlali", "furina", "columbina", "ellen", "anastasya", "linnea", "mitya", "vesna", "vodyanitsa", "odette"
};
const char* kCharLabels[kCharCount] = {
    "CITLALI", "FURINA", "COLUMBINA", "ELLEN", "ANASTASYA", "LINNEA", "MITYA", "VESNA", "VODYANITSA", "ODETTE"
};

bool loadToonCharacterMesh(VkContext& vk, const PlatformIO* io, const char* charId, CarMeshes& cm, bool keepCpuForRt) {
    if (!io) return false;
    std::string id = charId ? charId : "citlali";
    std::vector<uint8_t> cb;
    std::string p1 = "models/chars/" + id + ".apxchar";
    std::string p2 = "src/main/assets/models/chars/" + id + ".apxchar";
    std::string p3 = "models/citlali.apxchar";
    if (!io->readBinaryAsset(p1, cb) && !io->readBinaryAsset(p2, cb) && !io->readBinaryAsset(p3, cb)) return false;
    if (cb.size() < 16 || std::memcmp(cb.data(), "APXH", 4) != 0) return false;
    uint32_t ver = 0, numP = 0;
    std::memcpy(&ver, cb.data() + 4, 4); std::memcpy(&numP, cb.data() + 8, 4);
    if ((ver != 1 && ver != 2) || (numP != 3 && numP != 4)) return false;

    vk.destroyMesh(cm.citlaliBody); vk.destroyMesh(cm.citlaliHair); vk.destroyMesh(cm.citlaliFace); vk.destroyMesh(cm.citlaliFur);
    cm.hasCitlali = false;
    GpuMesh* dst[4] = {&cm.citlaliBody, &cm.citlaliHair, &cm.citlaliFace, &cm.citlaliFur};
    const size_t stride = (ver == 2) ? 40 : 36;
    size_t off = 16; uint32_t tot = 0;
    for (uint32_t pi = 0; pi < numP; ++pi) {
        if (off + 8 > cb.size()) return false;
        uint32_t vc = 0, ic = 0;
        std::memcpy(&vc, cb.data() + off, 4); std::memcpy(&ic, cb.data() + off + 4, 4);
        off += 8;
        size_t vb = (size_t)vc * stride, ib = (size_t)ic * 4;
        if (off + vb + ib > cb.size()) return false;
        if (vc > 0 && ic >= 3) {
            MeshData md; md.verts.resize(vc);
            std::vector<Vec3> rtCols;
            if (ver == 2 && keepCpuForRt) rtCols.resize(vc);
            for (uint32_t i = 0; i < vc; ++i) {
                const uint8_t* p = cb.data() + off + (size_t)i * stride;
                float f[8]; std::memcpy(f, p, 32);
                if (ver == 2) {
                    // GPU vertex color carries exact FBX Bip001 bone IDs & weight (hoyotoon.vert LBS)
                    float rB = std::min((float)p[36] * 16.0f / 255.0f, 1.0f);
                    float gB = std::min((float)p[37] * 16.0f / 255.0f, 1.0f);
                    float bW = (float)p[38] / 255.0f;
                    md.verts[i] = {f[0],f[1],f[2],f[3],f[4],f[5],f[6],f[7], rB, gB, bW};
                    if (keepCpuForRt) rtCols[i] = {p[32]/255.0f, p[33]/255.0f, p[34]/255.0f};
                } else {
                    md.verts[i] = {f[0],f[1],f[2],f[3],f[4],f[5],f[6],f[7], p[32]/255.0f,p[33]/255.0f,p[34]/255.0f};
                }
            }
            md.indices.resize(ic);
            std::memcpy(md.indices.data(), cb.data() + off + vb, ib);
            *dst[pi] = vk.uploadMesh(md, keepCpuForRt);
            if (ver == 2 && keepCpuForRt && dst[pi]->cpuData.verts.size() == vc) {
                // Restore real diffuse RGB on cpuData for accurate HW-RT / Path Tracing reflections!
                for (uint32_t i = 0; i < vc; ++i) {
                    dst[pi]->cpuData.verts[i].r = rtCols[i].x;
                    dst[pi]->cpuData.verts[i].g = rtCols[i].y;
                    dst[pi]->cpuData.verts[i].b = rtCols[i].z;
                }
            }
            tot += ic / 3;
        }
        off += vb + ib;
    }
    if (cm.citlaliBody.indexCount >= 3) {
        cm.hasCitlali = true;
        APEX_LOGI("Loaded HoyoToon character '%s' (%u tris)", id.c_str(), tot);
        return true;
    }
    return false;
}

const CarPaint kCarPaints[6] = {
    {"SU7 YELLOW",    {0.890f, 0.610f, 0.038f}, {1.000f, 0.860f, 0.240f}, 0.44f, 0.18f},
    {"ALPINE SILVER", {0.560f, 0.600f, 0.660f}, {0.900f, 0.940f, 0.980f}, 0.82f, 0.20f},
    {"MONACO BLUE",   {0.025f, 0.140f, 0.560f}, {0.160f, 0.520f, 0.940f}, 0.52f, 0.22f},
    {"EMERALD",       {0.015f, 0.260f, 0.120f}, {0.080f, 0.580f, 0.320f}, 0.48f, 0.23f},
    {"BURNT COPPER",  {0.580f, 0.160f, 0.020f}, {0.950f, 0.460f, 0.120f}, 0.62f, 0.22f},
    {"OBSIDIAN",      {0.030f, 0.035f, 0.050f}, {0.180f, 0.250f, 0.380f}, 0.72f, 0.18f},
};

void CarMeshes::destroy(VkContext& vk) {
    vk.destroyMesh(body); vk.destroyMesh(glass); vk.destroyMesh(cabin); vk.destroyMesh(steerWheel); vk.destroyMesh(trim);
    vk.destroyMesh(chrome); vk.destroyMesh(head); vk.destroyMesh(tail);
    vk.destroyMesh(tire); vk.destroyMesh(rim); vk.destroyMesh(brake);
    vk.destroyMesh(tfBody); vk.destroyMesh(tfGlass);
    for (int i = 0; i < 6; ++i) vk.destroyMesh(trafficVariants[i]);
    vk.destroyMesh(flameOuter); vk.destroyMesh(flameInner); vk.destroyMesh(cone);
    vk.destroyMesh(smokeQuad); vk.destroyMesh(fwdArrow);
    vk.destroyMesh(driverBody); vk.destroyMesh(driverHelmet); vk.destroyMesh(driverVisor); vk.destroyMesh(driverLimb);
    vk.destroyMesh(citlaliBody); vk.destroyMesh(citlaliHair); vk.destroyMesh(citlaliFace); vk.destroyMesh(citlaliFur);
    vk.destroyMesh(railDebris);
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

static GpuMesh buildRacingCabinMesh(VkContext& vk) {
    GeomBuilder g;
    const Vec3 darkAlc{0.045f, 0.048f, 0.055f};
    const Vec3 seatCol{0.055f, 0.058f, 0.068f};
    const Vec3 dashCol{0.038f, 0.042f, 0.048f};
    const Vec3 accentY{0.78f,  0.62f,  0.08f};
    const Vec3 wheelCol{0.07f, 0.075f, 0.085f};
    const float yF = 0.347f;
    const float wC = 0.725f;
    const float zF = 0.938f;
    const float zR = -1.684f;
    const float zS = -0.473f;
    const float zMid = 0.5f * (zF + zR);
    const float lenC = std::max(0.8f, zF - zR);

    // Cabin floor tub + center console tunnel + rear parcel bulkhead (blocks see-through to asphalt)
    g.addBox(0.0f, yF, zMid, wC * 2.0f, 0.08f, lenC, darkAlc);
    g.addBox(0.0f, yF + 0.22f, zMid + 0.08f, 0.24f, 0.36f, lenC * 0.85f, dashCol);
    g.addBox(0.0f, yF + 0.34f, zR + 0.05f, wC * 1.92f, 0.56f, 0.24f, darkAlc);

    // Sculpted dashboard & digital gauge hood under windshield
    g.addBox(0.0f, yF + 0.44f, zF - 0.14f, wC * 1.88f, 0.26f, 0.44f, dashCol);
    g.addBox(-0.370f, yF + 0.58f, zF - 0.22f, 0.38f, 0.11f, 0.24f, {0.06f, 0.07f, 0.09f});

    // Steering column + racing wheel ring on driver side
    const float wx = -0.370f, wy = yF + 0.54f, wz = zF - 0.42f;
    g.addBox(wx, wy, wz + 0.12f, 0.07f, 0.07f, 0.24f, wheelCol);
    for (int i = 0; i < 12; ++i) {
        float a = (float)i * (6.2831853f / 12.0f);
        float rx = wx + std::cos(a) * 0.155f;
        float ry = wy + std::sin(a) * 0.155f;
        g.addBox(rx, ry, wz, 0.042f, 0.042f, 0.036f, (i == 3) ? accentY : wheelCol);
    }
    g.addBox(wx, wy, wz, 0.28f, 0.036f, 0.032f, wheelCol);

    // Twin racing bucket seats (driver + passenger) with high bolsters & headrests
    for (float sx : {-0.370f, 0.370f}) {
        g.addBox(sx, yF + 0.14f, zS + 0.04f, 0.46f, 0.13f, 0.46f, seatCol);
        g.addBox(sx, yF + 0.46f, zS - 0.20f, 0.44f, 0.56f, 0.12f, seatCol);
        g.addBox(sx - 0.21f, yF + 0.42f, zS - 0.12f, 0.08f, 0.46f, 0.16f, darkAlc);
        g.addBox(sx + 0.21f, yF + 0.42f, zS - 0.12f, 0.08f, 0.46f, 0.16f, darkAlc);
        g.addBox(sx, yF + 0.80f, zS - 0.21f, 0.24f, 0.18f, 0.10f, seatCol);
        g.addBox(sx, yF + 0.70f, zS - 0.14f, 0.26f, 0.04f, 0.03f, accentY);
    }
    return vk.uploadMesh(g.data, false);
}


static GpuMesh buildSteeringWheelMesh(VkContext& vk) {
    // Local-origin GT flat-bottom carbon steering wheel (rotates around local +Z steering shaft!)
    GeomBuilder g;
    const Vec3 carb{0.055f, 0.058f, 0.066f};
    const Vec3 grip{0.032f, 0.034f, 0.040f};
    const Vec3 hubC{0.085f, 0.090f, 0.100f};
    const Vec3 yelC{0.92f,  0.74f,  0.08f};
    const float R = 0.165f;
    // Flat-bottom GT rim (18 segments) with SU7 Ultra yellow 12-o'clock center stripe
    for (int i = 0; i < 18; ++i) {
        float a = (float)i * (6.2831853f / 18.0f);
        float rx = std::cos(a) * R;
        float ry = std::sin(a) * R;
        if (ry < -R * 0.78f) ry = -R * 0.78f; // flat GT bottom
        bool topStripe = (i == 4 || i == 5) && (std::fabs(rx) < 0.045f);
        bool sideGrip  = (std::fabs(ry) < 0.095f);
        g.addBox(rx, ry, 0.0f, 0.034f, 0.034f, 0.032f, topStripe ? yelC : (sideGrip ? grip : carb));
    }
    // Center carbon hub + twin horizontal spokes + bottom vertical spoke + quick-release collar
    g.addBox(0.0f,  0.0f,   0.004f, 0.105f, 0.085f, 0.038f, hubC);
    g.addBox(0.0f,  0.005f, 0.000f, R * 1.85f, 0.032f, 0.026f, carb);
    g.addBox(0.0f, -0.068f, 0.000f, 0.038f, 0.125f, 0.026f, carb);
    g.addBox(0.0f,  0.0f,   0.042f, 0.056f, 0.056f, 0.058f, hubC);
    // Yellow GT drive-mode dial + shift paddles
    g.addBox(0.038f, -0.022f, -0.016f, 0.022f, 0.022f, 0.012f, yelC);
    g.addBox(-0.105f, 0.018f,  0.028f, 0.032f, 0.085f, 0.010f, hubC);
    g.addBox( 0.105f, 0.018f,  0.028f, 0.032f, 0.085f, 0.010f, hubC);
    return vk.uploadMesh(g.data, false);
}

CarMeshes buildVehicleMeshes(VkContext& vk, const PlatformIO* io) {
    CarMeshes cm;
    const bool loadedApx = loadBuiltinApxCar(vk, io, cm);
    if (!loadedApx) cm.cabin = buildRacingCabinMesh(vk);
    cm.steerWheel = buildSteeringWheelMesh(vk); // Real SU7 Ultra already has its own 3D interior!
    GeomBuilder bodyG, glassG, trimG, chromeG, headG, tailG;

    auto catmull = [](float p0, float p1, float p2, float p3, float t) {
        float t2 = t * t, t3 = t2 * t;
        return 0.5f * ((2.0f * p1) + (-p0 + p2) * t +
                       (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t2 +
                       (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t3);
    };
    auto subdivideBody = [&](const std::vector<BodyStation>& ctrl, int targetCount) {
        std::vector<BodyStation> out;
        out.reserve(targetCount);
        int n = (int)ctrl.size();
        for (int i = 0; i < targetCount; ++i) {
            float u = (float)i / (float)(targetCount - 1) * (float)(n - 1);
            int idx = std::min((int)std::floor(u), n - 2);
            float t = u - (float)idx;
            const auto& s0 = ctrl[std::max(idx - 1, 0)];
            const auto& s1 = ctrl[idx];
            const auto& s2 = ctrl[idx + 1];
            const auto& s3 = ctrl[std::min(idx + 2, n - 1)];
            out.push_back({
                catmull(s0.z,     s1.z,     s2.z,     s3.z,     t),
                std::max(0.42f, catmull(s0.wBot,  s1.wBot,  s2.wBot,  s3.wBot,  t)),
                std::max(0.46f, catmull(s0.wHip,  s1.wHip,  s2.wHip,  s3.wHip,  t)),
                std::max(0.32f, catmull(s0.wTop,  s1.wTop,  s2.wTop,  s3.wTop,  t)),
                catmull(s0.yBot,  s1.yBot,  s2.yBot,  s3.yBot,  t),
                catmull(s0.yHip,  s1.yHip,  s2.yHip,  s3.yHip,  t),
                catmull(s0.yTop,  s1.yTop,  s2.yTop,  s3.yTop,  t),
                std::max(0.0f,  catmull(s0.crown, s1.crown, s2.crown, s3.crown, t)),
            });
        }
        return out;
    };
    auto subdivideCanopy = [&](const std::vector<CanopyStation>& ctrl, int targetCount) {
        std::vector<CanopyStation> out;
        out.reserve(targetCount);
        int n = (int)ctrl.size();
        for (int i = 0; i < targetCount; ++i) {
            float u = (float)i / (float)(targetCount - 1) * (float)(n - 1);
            int idx = std::min((int)std::floor(u), n - 2);
            float t = u - (float)idx;
            const auto& s0 = ctrl[std::max(idx - 1, 0)];
            const auto& s1 = ctrl[idx];
            const auto& s2 = ctrl[idx + 1];
            const auto& s3 = ctrl[std::min(idx + 2, n - 1)];
            out.push_back({
                catmull(s0.z,    s1.z,    s2.z,    s3.z,    t),
                std::max(0.35f, catmull(s0.wBot, s1.wBot, s2.wBot, s3.wBot, t)),
                std::max(0.28f, catmull(s0.wTop, s1.wTop, s2.wTop, s3.wTop, t)),
                catmull(s0.yBot, s1.yBot, s2.yBot, s3.yBot, t),
                catmull(s0.yTop, s1.yTop, s2.yTop, s3.yTop, t),
            });
        }
        return out;
    };

    // High-poly 20-point sculpted cross-section ring (curved rockers, flared fenders, aero side cove, hood spine!)
    auto sampleRingHP = [](const BodyStation& S) -> std::vector<RingPt> {
        bool nearF = (std::fabs(S.z - 1.36f) < 0.42f);
        bool nearR = (std::fabs(S.z + 1.34f) < 0.44f);
        bool nearW = nearF || nearR;
        float aw = nearW ? 0.30f : 0.48f;
        float am = nearW ? 0.38f : 0.72f;
        float yArch = nearW ? (S.yBot + 0.56f) : (S.yBot + 0.14f);
        float cove = (S.z > -1.05f && S.z < 0.32f) ? -0.048f : 0.0f;
        float fenderBump = (nearF || nearR) ? 0.032f : 0.0f;
        float hoodDip = (S.z > 0.75f && S.z < 2.05f) ? -0.018f : 0.0f;
        float yMidLo = lerpf(S.yBot, S.yHip, 0.40f);
        float yMidHi = lerpf(S.yBot, S.yHip, 0.76f);
        float yShld  = lerpf(S.yHip, S.yTop, 0.56f);
        float xMidLo = S.wBot * 0.99f + cove * 0.6f;
        float xMidHi = S.wHip + cove;
        float xHip   = S.wHip * 1.01f + fenderBump;
        float xShld  = lerpf(S.wHip, S.wTop, 0.48f) + fenderBump * 0.85f;
        float xDeck  = S.wTop * 0.55f;
        return {
            { 0.0f,           S.yBot - 0.025f,         0.34f},
            { S.wBot * 0.55f, S.yBot - 0.015f,         0.40f},
            { S.wBot * 0.88f, S.yBot + 0.01f,          aw},
            { S.wBot,         yArch,                   am},
            { xMidLo,         yMidLo,                  0.82f},
            { xMidHi,         yMidHi,                  0.94f},
            { xHip,           S.yHip,                  1.00f},
            { xShld,          yShld,                   1.02f},
            { S.wTop,         S.yTop,                  1.00f},
            { xDeck,          S.yTop + S.crown * 0.72f + hoodDip, 1.02f},
            { 0.0f,           S.yTop + S.crown,        1.03f},
            {-xDeck,          S.yTop + S.crown * 0.72f + hoodDip, 1.02f},
            {-S.wTop,         S.yTop,                  1.00f},
            {-xShld,          yShld,                   1.02f},
            {-xHip,           S.yHip,                  1.00f},
            {-xMidHi,         yMidHi,                  0.94f},
            {-xMidLo,         yMidLo,                  0.82f},
            {-S.wBot,         yArch,                   am},
            {-S.wBot * 0.88f, S.yBot + 0.01f,          aw},
            {-S.wBot * 0.55f, S.yBot - 0.015f,         0.40f},
        };
    };

    const std::vector<BodyStation> stationsCtrl = {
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
    const std::vector<BodyStation> stations = subdivideBody(stationsCtrl, 32);
    addLoft(bodyG, stations, sampleRingHP);

    // High-poly 12x10 teardrop fastback glass canopy / greenhouse
    const std::vector<CanopyStation> canopyCtrl = {
        {-1.62f, 0.64f, 0.48f, 0.96f, 0.99f},
        {-1.15f, 0.74f, 0.58f, 0.96f, 1.13f},
        {-0.48f, 0.77f, 0.60f, 0.92f, 1.225f},
        { 0.08f, 0.76f, 0.59f, 0.90f, 1.215f},
        { 0.56f, 0.73f, 0.56f, 0.88f, 1.10f},
        { 0.96f, 0.70f, 0.56f, 0.84f, 0.86f},
    };
    addLoft(glassG, subdivideCanopy(canopyCtrl, 12), [](const CanopyStation& S) -> std::vector<RingPt> {
        float wM = lerpf(S.wBot, S.wTop, 0.55f) + 0.018f;
        float yM = lerpf(S.yBot, S.yTop, 0.55f);
        float wT = S.wTop * 0.52f;
        return {
            { 0.0f,   S.yBot - 0.04f,  0.28f},
            { S.wBot, S.yBot,          0.86f},
            { wM,     yM,              0.96f},
            { S.wTop, S.yTop,          1.00f},
            { wT,     S.yTop + 0.018f, 1.02f},
            { 0.0f,   S.yTop + 0.024f, 1.03f},
            {-wT,     S.yTop + 0.018f, 1.02f},
            {-S.wTop, S.yTop,          1.00f},
            {-wM,     yM,              0.96f},
            {-S.wBot, S.yBot,          0.86f},
        };
    });

    // Cockpit interior (dashboard, center console, Alcantara bucket seats, headrests, flat-bottom GT wheel!)
    addColorBox(trimG, 0.0f, 0.85f,  0.34f, 1.24f, 0.22f, 0.32f, {0.06f, 0.06f, 0.08f}); // dashboard
    addColorBox(trimG, 0.0f, 0.74f, -0.05f, 0.22f, 0.22f, 0.84f, {0.07f, 0.07f, 0.09f}); // center console
    addColorBox(headG, 0.0f, 0.94f,  0.26f, 0.20f, 0.08f, 0.03f, {0.22f, 0.68f, 0.98f}); // infotainment screen glow
    for (float s : {-1.0f, 1.0f}) {
        addColorBox(trimG, s * 0.36f, 0.74f, -0.18f, 0.42f, 0.14f, 0.46f, {0.09f, 0.09f, 0.11f}); // seat cushion
        addColorBox(trimG, s * 0.36f, 0.93f, -0.44f, 0.40f, 0.38f, 0.11f, {0.10f, 0.10f, 0.12f}); // seatback
        addColorBox(tailG, s * 0.36f, 1.04f, -0.41f, 0.26f, 0.04f, 0.08f, {0.72f, 0.10f, 0.08f}); // racing harness accents
        addColorBox(trimG, s * 0.36f, 1.13f, -0.45f, 0.22f, 0.12f, 0.10f, {0.08f, 0.08f, 0.10f}); // headrest
    }
    // Steering wheel (left-hand drive)
    {
        uint32_t wb = (uint32_t)trimG.data.verts.size();
        const int seg = 16;
        for (int i = 0; i <= seg; ++i) {
            float a = ((float)i / seg) * kTwoPi;
            float ca = std::cos(a), sa = std::sin(a);
            trimG.addVert({-0.36f + ca * 0.14f, 0.93f + sa * 0.14f, 0.14f}, {ca, sa, -0.3f}, {(float)i/seg, 0}, {0.12f,0.12f,0.14f});
            trimG.addVert({-0.36f + ca * 0.165f, 0.93f + sa * 0.165f, 0.16f}, {ca, sa, -0.3f}, {(float)i/seg, 1}, {0.16f,0.16f,0.18f});
        }
        for (int i = 0; i < seg; ++i) {
            uint32_t i0 = wb + i * 2;
            trimG.addQuad(i0, i0+2, i0+3, i0+1);
            trimG.addQuad(i0, i0+1, i0+3, i0+2);
        }
    }

    // Sculpted V12 engine bay visible through rear glass + intake plenum & red cam covers!
    addColorBox(trimG,   0.0f, 0.94f, -1.26f, 0.82f, 0.14f, 0.62f, {0.10f, 0.10f, 0.12f});
    addColorBox(chromeG, 0.0f, 1.01f, -1.24f, 0.46f, 0.05f, 0.50f, {0.82f, 0.84f, 0.88f});
    for (float s : {-1.0f, 1.0f}) {
        addColorBox(tailG, s * 0.25f, 1.01f, -1.24f, 0.08f, 0.04f, 0.46f, {0.82f, 0.08f, 0.06f});
        addColorBox(chromeG, s * 0.28f, 1.05f, -1.16f, 0.025f, 0.025f, 0.44f, {0.72f, 0.75f, 0.80f});
    }
    for (float lz : {-1.48f, -1.36f, -1.24f, -1.12f}) {
        addColorBox(trimG, 0.0f, 1.06f + (lz + 1.48f) * 0.25f, lz, 0.92f, 0.018f, 0.045f, {0.12f, 0.12f, 0.14f});
    }

    // Smooth curved 7-station body-colored roof crown cleanly wrapping ABOVE glass canopy (zero clipping!)
    const std::vector<CanopyStation> roofCtrl = {
        {-0.76f, 0.60f, 0.49f, 1.215f, 1.262f},
        {-0.28f, 0.62f, 0.51f, 1.248f, 1.298f},
        { 0.18f, 0.60f, 0.49f, 1.236f, 1.284f},
    };
    addLoft(bodyG, subdivideCanopy(roofCtrl, 7), [](const CanopyStation& S) -> std::vector<RingPt> {
        return {
            { 0.0f,          S.yBot,          0.90f},
            { S.wBot,        S.yBot,          0.96f},
            { S.wTop,        S.yTop,          1.00f},
            { S.wTop * 0.5f, S.yTop + 0.020f, 1.01f},
            { 0.0f,          S.yTop + 0.030f, 1.02f},
            {-S.wTop * 0.5f, S.yTop + 0.020f, 1.01f},
            {-S.wTop,        S.yTop,          1.00f},
            {-S.wBot,        S.yBot,          0.96f},
        };
    });
    addColorBox(trimG, 0.0f, 1.312f, -0.34f, 0.24f, 0.068f, 0.48f, {0.10f, 0.10f, 0.12f});
    addColorBox(bodyG, 0.0f, 1.335f, -0.38f, 0.20f, 0.052f, 0.42f, {1.0f, 1.0f, 1.0f}, 0.85f, 1.0f);

    // Side aero mirror stalks + sculpted mirror caps + amber LED turn strips
    for (float s : {-1.0f, 1.0f}) {
        addColorBox(trimG, s * 0.84f, 0.87f, 0.56f, 0.26f, 0.040f, 0.068f, {0.14f, 0.14f, 0.16f});
        addColorBox(bodyG, s * 0.99f, 0.91f, 0.54f, 0.22f, 0.088f, 0.135f, {1.0f, 1.0f, 1.0f}, 0.86f, 1.0f);
        addColorBox(headG, s * 1.05f, 0.91f, 0.60f, 0.10f, 0.020f, 0.032f, {1.0f, 0.72f, 0.24f});
    }

    // Swan-neck GT rear wing spoiler (twin sculpted stanchions + curved airfoil + Gurney flap + endplates)
    for (float s : {-1.0f, 1.0f}) {
        addColorBox(trimG, s * 0.42f, 1.08f, -1.96f, 0.045f, 0.36f, 0.24f, {0.12f, 0.12f, 0.14f});
        addColorBox(trimG, s * 0.93f, 1.24f, -2.07f, 0.032f, 0.26f, 0.42f, {0.14f, 0.14f, 0.16f});
        addColorBox(tailG, s * 0.95f, 1.24f, -2.28f, 0.015f, 0.18f, 0.035f, {0.95f, 0.14f, 0.10f});
    }
    const std::vector<CanopyStation> wingAirfoil = {
        {-2.27f, 0.92f, 0.90f, 1.265f, 1.295f},
        {-2.14f, 0.93f, 0.91f, 1.240f, 1.290f},
        {-2.00f, 0.93f, 0.91f, 1.230f, 1.280f},
        {-1.91f, 0.92f, 0.90f, 1.242f, 1.262f},
    };
    addLoft(bodyG, wingAirfoil, [](const CanopyStation& S) -> std::vector<RingPt> {
        return {
            { 0.0f,   S.yBot, 0.85f}, { S.wBot, S.yBot, 0.92f}, { S.wTop, S.yTop, 1.00f},
            { 0.0f,   S.yTop, 1.02f}, {-S.wTop, S.yTop, 1.00f}, {-S.wBot, S.yBot, 0.92f},
        };
    });
    addColorBox(trimG, 0.0f, 1.30f, -2.26f, 1.84f, 0.028f, 0.03f, {0.10f, 0.10f, 0.12f}); // Gurney flap

    // Carbon front splitter + corner dive-planes (canards) + hood extractor vent + side-skirt winglets + 7-fin diffuser!
    addColorBox(trimG, 0.0f, 0.145f, 2.21f, 1.86f, 0.05f, 0.40f, {0.12f, 0.12f, 0.14f});
    addColorBox(trimG, 0.0f, 0.72f,  1.44f, 0.68f, 0.03f, 0.30f, {0.06f, 0.06f, 0.07f}); // hood vent
    addColorBox(trimG, 0.0f, 0.17f, -2.18f, 1.84f, 0.18f, 0.38f, {0.10f, 0.10f, 0.12f});
    for (float fx : {-0.72f, -0.48f, -0.24f, 0.0f, 0.24f, 0.48f, 0.72f}) {
        addColorBox(trimG, fx, 0.185f, -2.31f, 0.026f, 0.16f, 0.24f, {0.08f, 0.08f, 0.10f});
    }
    // Central vertical F1 rain light inside diffuser!
    addColorBox(tailG, 0.0f, 0.22f, -2.40f, 0.06f, 0.13f, 0.04f, {1.45f, 0.14f, 0.10f});
    for (float s : {-1.0f, 1.0f}) {
        addColorBox(trimG, s * 0.90f, 0.26f, 2.08f, 0.16f, 0.032f, 0.24f, {0.12f, 0.12f, 0.14f});
        addColorBox(trimG, s * 0.94f, 0.17f, 0.00f, 0.13f, 0.055f, 1.86f, {0.13f, 0.13f, 0.15f});
        addColorBox(trimG, s * 0.98f, 0.22f, -0.82f, 0.05f, 0.18f, 0.26f, {0.13f, 0.13f, 0.15f});
        addColorBox(trimG, s * 0.935f, 0.52f, -0.66f, 0.055f, 0.24f, 0.34f, {0.04f, 0.04f, 0.05f});
        addColorBox(chromeG, s * 0.968f, 0.52f, -0.66f, 0.018f, 0.025f, 0.30f, {0.36f, 0.38f, 0.42f});
        addColorBox(trimG, s * 0.72f, 0.38f,  1.36f, 0.34f, 0.42f, 0.72f, {0.04f, 0.04f, 0.05f});
        addColorBox(trimG, s * 0.72f, 0.39f, -1.34f, 0.36f, 0.44f, 0.74f, {0.04f, 0.04f, 0.05f});
        addColorBox(trimG, s * 0.62f, 0.30f, 2.24f, 0.32f, 0.16f, 0.10f, {0.05f, 0.05f, 0.06f});
    }
    addColorBox(trimG, 0.0f, 0.31f, 2.28f, 1.06f, 0.17f, 0.08f, {0.05f, 0.05f, 0.06f});
    for (float gy : {0.26f, 0.31f, 0.36f}) {
        addColorBox(chromeG, 0.0f, gy, 2.315f, 1.00f, 0.012f, 0.025f, {0.42f, 0.44f, 0.48f});
    }

    // Quad cylindrical 16-sided rolled-edge titanium exhaust pipes with heat-blued outer rim!
    if (!loadedApx) cm.exhaustXs = {-0.60f, -0.44f, 0.44f, 0.60f};
    for (float ex : cm.exhaustXs) {
        const int seg = 16;
        uint32_t qb = (uint32_t)chromeG.data.verts.size();
        for (int i = 0; i <= seg; ++i) {
            float a = ((float)i / seg) * kTwoPi;
            float ca = std::cos(a), sa = std::sin(a);
            chromeG.addVert({ex + ca * 0.046f, 0.25f + sa * 0.046f, -2.24f}, {ca, sa, 0.0f}, {(float)i/seg, 0.0f}, {0.72f, 0.74f, 0.78f});
            chromeG.addVert({ex + ca * 0.049f, 0.25f + sa * 0.049f, -2.39f}, {ca, sa, -0.18f}, {(float)i/seg, 1.0f}, {0.40f, 0.68f, 0.98f});
        }
        for (int i = 0; i < seg; ++i) {
            uint32_t i0 = qb + i * 2;
            chromeG.addQuad(i0, i0 + 2, i0 + 3, i0 + 1);
            chromeG.addQuad(i0, i0 + 1, i0 + 3, i0 + 2);
        }
        addColorBox(trimG, ex, 0.25f, -2.37f, 0.056f, 0.056f, 0.03f, {0.02f, 0.02f, 0.025f});
    }

    // Twin-projector LED headlights sitting cleanly proud on the nose slope + signature DRL blades
    for (float s : {-1.0f, 1.0f}) {
        addColorBox(trimG, s * 0.60f, 0.545f, 2.08f, 0.36f, 0.095f, 0.14f, {0.05f, 0.05f, 0.07f});
        addColorBox(headG, s * 0.60f, 0.585f, 2.14f, 0.33f, 0.026f, 0.10f, {1.25f, 1.22f, 1.15f});
        addColorBox(headG, s * 0.51f, 0.540f, 2.15f, 0.080f, 0.052f, 0.05f, {1.5f, 1.46f, 1.38f});
        addColorBox(headG, s * 0.67f, 0.540f, 2.14f, 0.080f, 0.052f, 0.05f, {1.4f, 1.38f, 1.35f});
    }
    // Signature recessed black rear fascia + twin-blade LED tail-light bar + license plate recess (PROUD of z=-2.28!)
    addColorBox(trimG, 0.0f, 0.66f, -2.305f, 1.66f, 0.24f, 0.048f, {0.04f, 0.04f, 0.055f});
    addColorBox(trimG, 0.0f, 0.44f, -2.305f, 1.24f, 0.14f, 0.044f, {0.05f, 0.05f, 0.065f});
    addColorBox(chromeG, 0.0f, 0.44f, -2.330f, 0.38f, 0.10f, 0.016f, {0.72f, 0.74f, 0.78f});
    addColorBox(tailG, 0.0f, 0.73f, -2.332f, 1.56f, 0.038f, 0.038f, {1.38f, 0.10f, 0.08f});
    addColorBox(tailG, 0.0f, 0.67f, -2.332f, 1.50f, 0.028f, 0.038f, {1.22f, 0.08f, 0.06f});
    for (float s : {-1.0f, 1.0f}) {
        addColorBox(tailG, s * 0.87f, 0.70f, -2.21f, 0.12f, 0.085f, 0.24f, {1.32f, 0.10f, 0.08f});
        addColorBox(chromeG, s * 0.48f, 0.44f, -2.328f, 0.34f, 0.016f, 0.014f, {0.28f, 0.30f, 0.34f});
        addColorBox(chromeG, s * 0.48f, 0.48f, -2.328f, 0.34f, 0.016f, 0.014f, {0.28f, 0.30f, 0.34f});
    }

    // High-poly 36-seg 20" concave forged twin-spoke wheel + cross-drilled rotor + 6-piston Brembo caliper!
    GeomBuilder tireG, rimG, brakeG;
    const float R_OUT = 0.355f, R_RIM = 0.245f, W = 0.30f;
    addWheelRing(tireG, R_OUT, R_OUT, -W * 0.5f,  W * 0.5f,  {0.07f, 0.07f, 0.08f}, 36);
    addWheelRing(tireG, R_RIM, R_OUT,  W * 0.5f,  W * 0.42f, {0.09f, 0.09f, 0.10f}, 36);
    addWheelRing(tireG, R_OUT, R_RIM, -W * 0.42f, -W * 0.5f, {0.09f, 0.09f, 0.10f}, 36);
    addWheelRing(rimG,  R_RIM, R_RIM, -W * 0.36f,  W * 0.24f, {0.34f, 0.36f, 0.40f}, 36);
    addWheelRing(rimG,  R_RIM * 0.90f, R_RIM, W * 0.24f, W * 0.48f, {0.86f, 0.88f, 0.92f}, 36);
    auto addRadialSpoke = [&](GeomBuilder& G, float xFace, float xSign, float ang, float r0, float r1, float hw, const Vec3& col) {
        float ca = std::cos(ang), sa = std::sin(ang);
        float ty = -sa * hw, tz = ca * hw;
        Vec3 n{xSign, 0.0f, 0.0f};
        Vec3 p0{xFace, ca * r0 - ty, sa * r0 - tz};
        Vec3 p1{xFace, ca * r0 + ty, sa * r0 + tz};
        Vec3 p2{xFace + xSign * 0.032f, ca * r1 + ty * 0.72f, sa * r1 + tz * 0.72f};
        Vec3 p3{xFace + xSign * 0.032f, ca * r1 - ty * 0.72f, sa * r1 - tz * 0.72f};
        uint32_t q = (uint32_t)G.data.verts.size();
        G.addVert(p0, n, {0,0}, col); G.addVert(p1, n, {1,0}, col);
        G.addVert(p2, n, {1,1}, col); G.addVert(p3, n, {0,1}, col);
        G.addQuad(q, q+1, q+2, q+3);
        G.addQuad(q, q+3, q+2, q+1);
    };
    for (int sp = 0; sp < 5; ++sp) {
        float baseA = ((float)sp / 5.0f) * kTwoPi;
        for (float fork : {-0.17f, 0.17f}) {
            addRadialSpoke(rimG,  W * 0.36f,  1.0f, baseA + fork, 0.052f, R_RIM * 0.95f, 0.015f, {0.92f, 0.94f, 0.98f});
            addRadialSpoke(rimG, -W * 0.32f, -1.0f, baseA + fork, 0.052f, R_RIM * 0.95f, 0.015f, {0.68f, 0.70f, 0.74f});
        }
    }
    addColorBox(rimG, 0.0f, 0.0f, 0.0f, W * 0.88f, 0.11f, 0.11f, {0.22f, 0.24f, 0.28f});
    addColorBox(brakeG, W * 0.42f, 0.0f, 0.0f, 0.04f, 0.068f, 0.068f, {0.92f, 0.14f, 0.10f});
    addWheelRing(brakeG, 0.06f, 0.195f, W * 0.13f, W * 0.175f, {0.66f, 0.68f, 0.72f}, 28);
    addWheelRing(brakeG, 0.02f, 0.08f,  W * 0.15f, W * 0.20f,  {0.20f, 0.22f, 0.26f}, 22);
    addColorBox(brakeG, W * 0.16f, 0.10f, -0.14f, 0.095f, 0.14f, 0.11f, {0.96f, 0.56f, 0.06f});
    addColorBox(brakeG, W * 0.16f, 0.17f, -0.07f, 0.090f, 0.07f, 0.09f, {0.96f, 0.56f, 0.06f});

    if (!loadedApx) {
        cm.wheelOffsets = {
            {-0.95f, R_OUT,  1.36f, true,  -1.0f},
            { 0.95f, R_OUT,  1.36f, true,   1.0f},
            {-0.97f, R_OUT, -1.34f, false, -1.0f},
            { 0.97f, R_OUT, -1.34f, false,  1.0f},
        };
    }

    // High-poly sculpted AI traffic sedan + canopy
    GeomBuilder tfBodyG, tfGlassG;
    const std::vector<BodyStation> tfCtrl = {
        {-2.15f, 0.84f, 0.90f, 0.78f, 0.28f, 0.82f, 0.92f, 0.02f},
        {-1.55f, 0.88f, 0.94f, 0.82f, 0.22f, 0.88f, 0.96f, 0.02f},
        { 0.90f, 0.88f, 0.94f, 0.82f, 0.22f, 0.86f, 0.94f, 0.02f},
        { 1.78f, 0.84f, 0.88f, 0.74f, 0.22f, 0.72f, 0.76f, 0.02f},
        { 2.15f, 0.72f, 0.76f, 0.62f, 0.26f, 0.56f, 0.60f, 0.01f},
    };
    addLoft(tfBodyG, subdivideBody(tfCtrl, 14), sampleRingHP);
    for (float s : {-1.0f, 1.0f}) {
        addColorBox(tfBodyG, s * 0.80f, 0.34f,  1.30f, 0.24f, 0.62f, 0.62f, {0.14f, 0.14f, 0.16f});
        addColorBox(tfBodyG, s * 0.80f, 0.34f, -1.30f, 0.24f, 0.62f, 0.62f, {0.14f, 0.14f, 0.16f});
    }
    const std::vector<CanopyStation> tfCanopy = {
        {-1.30f, 0.74f, 0.60f, 0.92f, 1.38f},
        { 0.18f, 0.75f, 0.61f, 0.92f, 1.42f},
        { 0.95f, 0.72f, 0.60f, 0.90f, 0.93f},
    };
    addLoft(tfGlassG, subdivideCanopy(tfCanopy, 7), [](const CanopyStation& S) -> std::vector<RingPt> {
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
    addFlameCone(foG, 0.056f, 0.008f, 1.35f, 12);
    addFlameCone(fiG, 0.032f, 0.004f, 0.92f, 10);

    // Headlight volumetric beam cone quad
    coneG.addVert({-0.3f,  0.0f,  0.0f}, {0,1,0}, {0.5f, 0.0f}, {1,1,1});
    coneG.addVert({ 0.3f,  0.0f,  0.0f}, {0,1,0}, {0.5f, 0.0f}, {1,1,1});
    coneG.addVert({ 3.8f, -0.35f, 19.0f}, {0,1,0}, {1.0f, 1.0f}, {1,1,1});
    coneG.addVert({-3.8f, -0.35f, 19.0f}, {0,1,0}, {0.0f, 1.0f}, {1,1,1});
    coneG.addQuad(0, 1, 2, 3);
    coneG.addQuad(0, 3, 2, 1);

    // Smoke / water spray / spark billboard quad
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

    // Procedural Driver Avatar meshes (racing suit torso, smooth full-face helmet, dark iridium visor, tapered limb!)
    GeomBuilder dBodyG, dHelmG, dVisorG, dLimbG, debrisG;
    // Torso (tapered racing suit jacket + belt + shoulder pads + proud front/back red racing stripes!)
    addColorBox(dBodyG, 0.0f, 0.30f, 0.0f, 0.38f, 0.54f, 0.22f, {0.92f, 0.94f, 0.98f}, 0.80f, 1.0f);
    addColorBox(dBodyG, 0.0f, 0.44f, 0.0f, 0.44f, 0.22f, 0.24f, {0.90f, 0.92f, 0.96f}); // broad shoulders
    addColorBox(dBodyG, 0.0f, 0.06f, 0.0f, 0.40f, 0.08f, 0.24f, {0.14f, 0.16f, 0.20f}); // waist belt
    addColorBox(dBodyG, 0.0f, 0.31f,  0.128f, 0.11f, 0.48f, 0.02f, {0.86f, 0.16f, 0.14f}); // front racing stripe
    addColorBox(dBodyG, 0.0f, 0.33f, -0.128f, 0.14f, 0.44f, 0.022f, {0.86f, 0.16f, 0.14f}); // back racing stripe + spine protector
    addColorBox(dBodyG, 0.0f, 0.58f, 0.0f, 0.16f, 0.12f, 0.15f, {0.18f, 0.18f, 0.22f}); // collar/neck
    // Smooth UV-sphere helmet (radius ~0.145m, centered at local 0,0,0)
    {
        const int stacks = 10, slices = 16;
        uint32_t hb = (uint32_t)dHelmG.data.verts.size();
        for (int r = 0; r <= stacks; ++r) {
            float phi = ((float)r / stacks) * kPi;
            float sp = std::sin(phi), cp = std::cos(phi);
            for (int c = 0; c <= slices; ++c) {
                float th = ((float)c / slices) * kTwoPi;
                Vec3 n{sp * std::cos(th), cp, sp * std::sin(th)};
                Vec3 p{n.x * 0.135f, n.y * 0.152f, n.z * 0.158f};
                dHelmG.addVert(p, n, {(float)c/slices, (float)r/stacks}, {0.94f, 0.96f, 1.0f});
            }
        }
        for (int r = 0; r < stacks; ++r) {
            for (int c = 0; c < slices; ++c) {
                uint32_t a = hb + r * (slices + 1) + c;
                dHelmG.addQuad(a, a + slices + 1, a + slices + 2, a + 1);
            }
        }
    }
    // Curved dark iridium visor patch on +Z face of helmet
    {
        const int seg = 10;
        uint32_t vb = (uint32_t)dVisorG.data.verts.size();
        for (int i = 0; i <= seg; ++i) {
            float ang = -0.95f + ((float)i / seg) * 1.90f;
            float sa = std::sin(ang), ca = std::cos(ang);
            Vec3 n{sa, 0.08f, ca};
            dVisorG.addVert({sa * 0.142f, -0.025f, ca * 0.165f}, n.normalized(), {(float)i/seg, 0}, {0.06f, 0.10f, 0.18f});
            dVisorG.addVert({sa * 0.142f,  0.055f, ca * 0.165f}, n.normalized(), {(float)i/seg, 1}, {0.10f, 0.16f, 0.28f});
        }
        for (int i = 0; i < seg; ++i) {
            uint32_t a = vb + i * 2;
            dVisorG.addQuad(a, a + 2, a + 3, a + 1);
        }
    }
    // Rounded racing jacket shoulders + smooth cylindrical tapered limb segment (pivot at top y=0, extends to y=-0.78)
    auto addSph = [](GeomBuilder& gb, float cx, float cy, float cz, float rad, int stacks, int slices, Vec3 col) {
        uint32_t sb = (uint32_t)gb.data.verts.size();
        for (int r = 0; r <= stacks; ++r) {
            float phi = ((float)r / stacks) * kPi;
            float sp = std::sin(phi), cp = std::cos(phi);
            for (int c = 0; c <= slices; ++c) {
                float th = ((float)c / slices) * kTwoPi;
                Vec3 n{sp * std::cos(th), cp, sp * std::sin(th)};
                gb.addVert({cx + n.x * rad, cy + n.y * rad, cz + n.z * rad}, n, {(float)c / slices, (float)r / stacks}, col);
            }
        }
        for (int r = 0; r < stacks; ++r) {
            for (int c = 0; c < slices; ++c) {
                uint32_t a = sb + r * (slices + 1) + c;
                gb.addQuad(a, a + slices + 1, a + slices + 2, a + 1);
            }
        }
    };
    addSph(dBodyG, -0.22f, 0.49f, 0.0f, 0.085f, 6, 10, {0.90f, 0.20f, 0.18f});
    addSph(dBodyG,  0.22f, 0.49f, 0.0f, 0.085f, 6, 10, {0.90f, 0.20f, 0.18f});
    dLimbG.addCyl(0.0f, -0.71f, 0.0f, 0.058f, 0.078f, 0.71f, 10, {0.16f, 0.18f, 0.22f}, {0.22f, 0.24f, 0.28f}, false, false);
    addSph(dLimbG, 0.0f, -0.02f, 0.0f, 0.076f, 6, 10, {0.22f, 0.24f, 0.28f});
    addColorBox(dLimbG, 0.0f, -0.74f, 0.04f, 0.135f, 0.08f, 0.22f, {0.92f, 0.94f, 0.98f}); // racing boot

    // Breakable corrugated steel guardrail W-beam chunk
    addColorBox(debrisG, 0.0f, 0.0f, 0.0f, 0.10f, 0.34f, 2.2f, {0.72f, 0.75f, 0.79f}, 0.75f, 1.0f);
    addColorBox(debrisG, 0.06f, 0.10f, 0.0f, 0.05f, 0.08f, 2.2f, {0.82f, 0.85f, 0.88f});
    addColorBox(debrisG, 0.06f, -0.10f, 0.0f, 0.05f, 0.08f, 2.2f, {0.58f, 0.61f, 0.66f});
    addColorBox(debrisG, -0.02f, -0.25f, 0.0f, 0.08f, 0.45f, 0.08f, {0.42f, 0.44f, 0.48f});

    const bool kc = vk.rtSupported;
    if (!loadedApx) {
        cm.body = vk.uploadMesh(bodyG.data, kc);
        cm.glass = vk.uploadMesh(glassG.data, kc);
        cm.trim = vk.uploadMesh(trimG.data, kc);
        cm.chrome = vk.uploadMesh(chromeG.data, false);
        cm.head = vk.uploadMesh(headG.data, false);
        cm.tail = vk.uploadMesh(tailG.data, false);
        cm.tire = vk.uploadMesh(tireG.data, false);
        cm.rim = vk.uploadMesh(rimG.data, false);
        cm.brake = vk.uploadMesh(brakeG.data, false);
    }
    cm.tfBody = vk.uploadMesh(tfBodyG.data, kc);
    cm.tfGlass = vk.uploadMesh(tfGlassG.data, false);
    cm.flameOuter = vk.uploadMesh(foG.data, false);
    cm.flameInner = vk.uploadMesh(fiG.data, false);
    cm.cone = vk.uploadMesh(coneG.data, false);
    cm.smokeQuad = vk.uploadMesh(smG.data, false);
    cm.fwdArrow = vk.uploadMesh(arrG.data, false);
    cm.driverBody = vk.uploadMesh(dBodyG.data, kc);
    cm.driverHelmet = vk.uploadMesh(dHelmG.data, kc);
    cm.driverVisor = vk.uploadMesh(dVisorG.data, kc);
    cm.driverLimb = vk.uploadMesh(dLimbG.data, kc);
    cm.railDebris = vk.uploadMesh(debrisG.data, false);

    // Load 6 everyday CC0 NPC traffic cars (Coupe, Hatch, Taxi, Wagon, Pickup Truck, Camper Van!)
    if (io) {
        std::vector<uint8_t> trb;
        if ((io->readBinaryAsset("models/traffic_pack.apxtrf", trb) ||
             io->readBinaryAsset("src/main/assets/models/traffic_pack.apxtrf", trb)) &&
            trb.size() >= 16 && std::memcmp(trb.data(), "APXT", 4) == 0) {
            uint32_t ver = 0, cnt = 0;
            std::memcpy(&ver, trb.data() + 4, 4);
            std::memcpy(&cnt, trb.data() + 8, 4);
            size_t off = 16;
            uint32_t n = std::min(cnt, 6u);
            for (uint32_t vi = 0; vi < n; ++vi) {
                if (off + 8 > trb.size()) break;
                uint32_t vc = 0, ic = 0;
                std::memcpy(&vc, trb.data() + off, 4);
                std::memcpy(&ic, trb.data() + off + 4, 4);
                off += 8;
                size_t vb = (size_t)vc * 28, ib = (size_t)ic * 4;
                if (off + vb + ib > trb.size()) break;
                if (vc > 0 && ic >= 3) {
                    MeshData md; md.verts.resize(vc);
                    for (uint32_t i = 0; i < vc; ++i) {
                        const uint8_t* p = trb.data() + off + (size_t)i * 28;
                        float f[6]; std::memcpy(f, p, 24);
                        md.verts[i] = {f[0],f[1],f[2],f[3],f[4],f[5], 0.0f,0.0f, p[24]/255.0f,p[25]/255.0f,p[26]/255.0f};
                    }
                    md.indices.resize(ic);
                    std::memcpy(md.indices.data(), trb.data() + off + vb, ib);
                    cm.trafficVariants[cm.trafficVariantCount++] = vk.uploadMesh(md, false);
                }
                off += vb + ib;
            }
            if (cm.trafficVariantCount > 0) APEX_LOGI("Loaded %d everyday NPC traffic car models!", cm.trafficVariantCount);
        }
    }
    loadToonCharacterMesh(vk, io, "citlali", cm, vk.rtSupported);
    return cm;
}

} // namespace apex
