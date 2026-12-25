#include "ModelImporter.h"
#include "../scene/GeomBuilder.h"
#include <sstream>
#include <cstring>
#include <cctype>
#include <algorithm>
#include <map>

namespace apex {

static std::string lowerStr(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

static bool containsAny(const std::string& haystack, const std::vector<const char*>& keys) {
    std::string h = lowerStr(haystack);
    for (const char* k : keys) if (h.find(k) != std::string::npos) return true;
    return false;
}

static bool parseOBJ(const std::string& fileName, const std::string& text, RawModel& out) {
    out.name = fileName;
    out.parts.clear();
    std::vector<Vec3> V;
    std::vector<Vec3> VN;
    std::vector<Vec2> VT;
    std::istringstream iss(text);
    std::string line;
    RawPart cur;
    cur.name = "Body";
    auto flush = [&]() {
        if (!cur.mesh.indices.empty()) {
            out.parts.push_back(std::move(cur));
            cur = RawPart{};
            cur.name = "Part";
        }
    };
    while (std::getline(iss, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream ls(line);
        std::string cmd; ls >> cmd;
        if (cmd == "o" || cmd == "g") {
            std::string nm; ls >> nm;
            if (!nm.empty()) { flush(); cur.name = nm; }
        } else if (cmd == "v") {
            float x=0,y=0,z=0; ls >> x >> y >> z; V.push_back({x,y,z});
        } else if (cmd == "vn") {
            float x=0,y=0,z=0; ls >> x >> y >> z; VN.push_back({x,y,z});
        } else if (cmd == "vt") {
            float u=0,v=0; ls >> u >> v; VT.push_back({u,v});
        } else if (cmd == "f") {
            std::vector<uint32_t> fidx;
            std::string tok;
            while (ls >> tok) {
                int vi = 0, ti = 0, ni = 0;
                std::sscanf(tok.c_str(), "%d/%d/%d", &vi, &ti, &ni);
                if (vi == 0) std::sscanf(tok.c_str(), "%d//%d", &vi, &ni);
                if (vi < 0) vi = (int)V.size() + 1 + vi;
                if (ti < 0) ti = (int)VT.size() + 1 + ti;
                if (ni < 0) ni = (int)VN.size() + 1 + ni;
                if (vi <= 0 || vi > (int)V.size()) continue;
                Vec3 p = V[vi - 1];
                Vec3 n = (ni > 0 && ni <= (int)VN.size()) ? VN[ni - 1] : Vec3{0,1,0};
                Vec2 t = (ti > 0 && ti <= (int)VT.size()) ? VT[ti - 1] : Vec2{0,0};
                fidx.push_back((uint32_t)cur.mesh.verts.size());
                cur.mesh.verts.push_back({p.x,p.y,p.z, n.x,n.y,n.z, t.x,t.y, 1,1,1});
            }
            for (size_t k = 1; k + 1 < fidx.size(); ++k) {
                cur.mesh.indices.push_back(fidx[0]);
                cur.mesh.indices.push_back(fidx[k]);
                cur.mesh.indices.push_back(fidx[k+1]);
            }
        }
    }
    flush();
    return !out.parts.empty();
}

static bool parseSTL(const std::string& fileName, const uint8_t* data, size_t size, RawModel& out) {
    out.name = fileName;
    out.parts.clear();
    RawPart p; p.name = "Body";
    if (size >= 84) {
        uint32_t triCount = 0;
        std::memcpy(&triCount, data + 80, 4);
        if ((size_t)84 + (size_t)triCount * 50 == size && triCount > 0) {
            const uint8_t* ptr = data + 84;
            for (uint32_t i = 0; i < triCount; ++i, ptr += 50) {
                float f[12]; std::memcpy(f, ptr, 48);
                Vec3 n{f[0],f[1],f[2]};
                uint32_t b = (uint32_t)p.mesh.verts.size();
                for (int k = 0; k < 3; ++k) {
                    p.mesh.verts.push_back({f[3+k*3],f[4+k*3],f[5+k*3], n.x,n.y,n.z, 0,0, 1,1,1});
                }
                p.mesh.indices.push_back(b); p.mesh.indices.push_back(b+1); p.mesh.indices.push_back(b+2);
            }
            out.parts.push_back(std::move(p));
            return true;
        }
    }
    // ASCII STL fallback
    std::string txt(reinterpret_cast<const char*>(data), size);
    std::istringstream iss(txt);
    std::string word;
    Vec3 n{0,1,0};
    std::vector<Vec3> tri;
    while (iss >> word) {
        if (word == "normal") { iss >> n.x >> n.y >> n.z; }
        else if (word == "vertex") {
            Vec3 v; iss >> v.x >> v.y >> v.z; tri.push_back(v);
            if (tri.size() == 3) {
                uint32_t b = (uint32_t)p.mesh.verts.size();
                for (auto& vv : tri) p.mesh.verts.push_back({vv.x,vv.y,vv.z, n.x,n.y,n.z, 0,0, 1,1,1});
                p.mesh.indices.push_back(b); p.mesh.indices.push_back(b+1); p.mesh.indices.push_back(b+2);
                tri.clear();
            }
        }
    }
    if (!p.mesh.indices.empty()) { out.parts.push_back(std::move(p)); return true; }
    return false;
}

bool parseModelBytes(const std::string& fileName, const uint8_t* data, size_t size, RawModel& out, std::string& outErr) {
    std::string ext = lowerStr(fileName);
    if (ext.size() >= 4 && ext.substr(ext.size() - 4) == ".obj") {
        std::string txt(reinterpret_cast<const char*>(data), size);
        if (!parseOBJ(fileName, txt, out)) { outErr = "OBJ contained no triangles"; return false; }
        return true;
    }
    if (ext.size() >= 4 && ext.substr(ext.size() - 4) == ".stl") {
        if (!parseSTL(fileName, data, size, out)) { outErr = "STL parse failed"; return false; }
        return true;
    }
    if (ext.size() >= 4 && ext.substr(ext.size() - 4) == ".glb") {
        if (size < 20 || std::memcmp(data, "glTF", 4) != 0) { outErr = "Invalid GLB magic header"; return false; }
        uint32_t jLen = 0, jType = 0;
        std::memcpy(&jLen, data + 12, 4);
        std::memcpy(&jType, data + 16, 4);
        if (jType != 0x4E4F534Au || 20 + jLen > size) { outErr = "GLB JSON chunk missing"; return false; }
        std::string json(reinterpret_cast<const char*>(data + 20), jLen);
        if (json.find("KHR_draco_mesh_compression") != std::string::npos) {
            outErr = "Draco-compressed GLB is unsupported; export uncompressed GLB/OBJ/STL";
            return false;
        }
        outErr = "Use .OBJ or .STL on native build (full GLB/FBX supported in web build)";
        return false;
    }
    outErr = "Unsupported format (native supports .OBJ and .STL)";
    return false;
}

void AdaptedCar::destroy(VkContext& vk) {
    for (auto& it : staticParts) vk.destroyMesh(it.mesh);
    for (auto& w : riggedWheels) for (auto& wp : w.parts) vk.destroyMesh(wp.mesh);
    staticParts.clear();
    riggedWheels.clear();
}

AdaptedCar adaptImportedCar(VkContext& vk, const RawModel& raw, const FitOptions& opts) {
    AdaptedCar ac;
    ac.name = raw.name;
    // Measure raw AABB for auto longest-axis alignment
    Vec3 rmin{1e9f,1e9f,1e9f}, rmax{-1e9f,-1e9f,-1e9f};
    for (const auto& p : raw.parts) {
        for (const auto& v : p.mesh.verts) {
            rmin.x = std::min(rmin.x, v.px); rmax.x = std::max(rmax.x, v.px);
            rmin.y = std::min(rmin.y, v.py); rmax.y = std::max(rmax.y, v.py);
            rmin.z = std::min(rmin.z, v.pz); rmax.z = std::max(rmax.z, v.pz);
        }
    }
    int autoRot90 = (rmax.x - rmin.x) > (rmax.z - rmin.z) * 1.05f ? 1 : 0;
    Mat4 mAuto = Mat4::fromPosYawPitchRoll(0,0,0, autoRot90 * kPi * 0.5f, 0, 0);
    Mat4 mUser = Mat4::fromPosYawPitchRoll(
        0,0,0,
        (opts.yaw90Steps * 90.0f + opts.yawTrim) * kDeg2Rad,
        (opts.pitch90Steps * 90.0f + opts.pitchTrim) * kDeg2Rad,
        (opts.roll90Steps * 90.0f + opts.rollTrim) * kDeg2Rad
    );
    Mat4 mR = Mat4::mul(mUser, mAuto);

    struct RotPart { RawPart src; Vec3 bmin, bmax, center; };
    std::vector<RotPart> rps;
    Vec3 amin{1e9f,1e9f,1e9f}, amax{-1e9f,-1e9f,-1e9f};
    for (const auto& p : raw.parts) {
        RotPart rp; rp.src = p;
        for (auto& v : rp.src.mesh.verts) {
            float x=v.px, y=v.py, z=v.pz;
            v.px = mR.m[0]*x + mR.m[4]*y + mR.m[8]*z;
            v.py = mR.m[1]*x + mR.m[5]*y + mR.m[9]*z;
            v.pz = mR.m[2]*x + mR.m[6]*y + mR.m[10]*z;
            float nx=v.nx, ny=v.ny, nz=v.nz;
            Vec3 rn = Vec3{mR.m[0]*nx + mR.m[4]*ny + mR.m[8]*nz,
                           mR.m[1]*nx + mR.m[5]*ny + mR.m[9]*nz,
                           mR.m[2]*nx + mR.m[6]*ny + mR.m[10]*nz}.normalized();
            v.nx=rn.x; v.ny=rn.y; v.nz=rn.z;
            amin.x=std::min(amin.x,v.px); amax.x=std::max(amax.x,v.px);
            amin.y=std::min(amin.y,v.py); amax.y=std::max(amax.y,v.py);
            amin.z=std::min(amin.z,v.pz); amax.z=std::max(amax.z,v.pz);
        }
        rps.push_back(std::move(rp));
    }

    float refLen = std::max({amax.x-amin.x, amax.y-amin.y, amax.z-amin.z, 1e-4f});
    float scale = (4.55f / refLen) * clampf(opts.scaleMul, 0.40f, 2.20f);
    float cx = (amin.x + amax.x) * 0.5f, cz = (amin.z + amax.z) * 0.5f, baseMinY = amin.y;

    Vec3 fmin{1e9f,1e9f,1e9f}, fmax{-1e9f,-1e9f,-1e9f};
    std::map<std::string, std::vector<RotPart*>> wheelBuckets;
    std::vector<RotPart*> bodyList;

    for (auto& rp : rps) {
        rp.bmin = {1e9f,1e9f,1e9f}; rp.bmax = {-1e9f,-1e9f,-1e9f};
        for (auto& v : rp.src.mesh.verts) {
            v.px = (v.px - cx) * scale;
            v.py = (v.py - baseMinY) * scale;
            v.pz = (v.pz - cz) * scale;
            rp.bmin.x=std::min(rp.bmin.x,v.px); rp.bmax.x=std::max(rp.bmax.x,v.px);
            rp.bmin.y=std::min(rp.bmin.y,v.py); rp.bmax.y=std::max(rp.bmax.y,v.py);
            rp.bmin.z=std::min(rp.bmin.z,v.pz); rp.bmax.z=std::max(rp.bmax.z,v.pz);
            fmin.x=std::min(fmin.x,v.px); fmax.x=std::max(fmax.x,v.px);
            fmin.y=std::min(fmin.y,v.py); fmax.y=std::max(fmax.y,v.py);
            fmin.z=std::min(fmin.z,v.pz); fmax.z=std::max(fmax.z,v.pz);
        }
        rp.center = (rp.bmin + rp.bmax) * 0.5f;
        ac.triCount += (uint32_t)(rp.src.mesh.indices.size() / 3);
        bool isWheel = containsAny(rp.src.name, {"wheel","tire","tyre","rim","hub","alloy","brake"});
        if (isWheel && opts.wheelMode == 0) {
            std::string slot = (rp.center.z >= 0 ? "F" : "R");
            slot += (rp.center.x < 0 ? "L" : "R");
            wheelBuckets[slot].push_back(&rp);
        } else if (!(isWheel && opts.wheelMode == 1)) {
            bodyList.push_back(&rp);
        }
    }

    auto roleFor = [&](const RotPart& rp) {
        if (containsAny(rp.src.name, {"headlight","headlamp","drl"})) return 5;
        if (containsAny(rp.src.name, {"taillight","taillamp","brake_light"})) return 6;
        if (rp.src.isGlass || containsAny(rp.src.name, {"glass","window","windshield"})) return 1;
        if (containsAny(rp.src.name, {"chrome","exhaust","pipe","mirror"})) return 3;
        if (containsAny(rp.src.name, {"tire","trim","grille","diffuser","spoiler","wing","interior"})) return 2;
        return 0;
    };

    for (auto* rp : bodyList) {
        CustomDrawItem item;
        item.mesh = vk.uploadMesh(rp->src.mesh);
        item.role = roleFor(*rp);
        item.baseColor = rp->src.baseColor;
        item.metallic = rp->src.metallic;
        item.roughness = rp->src.roughness;
        ac.staticParts.push_back(item);
    }

    float sumR = 0.0f; int cntR = 0;
    for (auto& kv : wheelBuckets) {
        if (kv.second.empty()) continue;
        Vec3 wmin{1e9f,1e9f,1e9f}, wmax{-1e9f,-1e9f,-1e9f};
        for (auto* rp : kv.second) {
            wmin.x=std::min(wmin.x,rp->bmin.x); wmax.x=std::max(wmax.x,rp->bmax.x);
            wmin.y=std::min(wmin.y,rp->bmin.y); wmax.y=std::max(wmax.y,rp->bmax.y);
            wmin.z=std::min(wmin.z,rp->bmin.z); wmax.z=std::max(wmax.z,rp->bmax.z);
        }
        Vec3 pv = (wmin + wmax) * 0.5f;
        float rad = std::max(0.18f, (wmax.y - wmin.y) * 0.5f);
        sumR += rad; cntR++;
        RiggedWheel rw;
        rw.front = (pv.z >= 0.0f);
        rw.pivot = pv;
        rw.radius = rad;
        for (auto* rp : kv.second) {
            MeshData lm = rp->src.mesh;
            for (auto& v : lm.verts) { v.px -= pv.x; v.py -= pv.y; v.pz -= pv.z; }
            CustomDrawItem it;
            it.mesh = vk.uploadMesh(lm);
            it.role = containsAny(rp->src.name, {"rim","alloy","chrome"}) ? 3 : 2;
            it.baseColor = it.role == 3 ? Vec3{0.82f,0.84f,0.88f} : Vec3{0.16f,0.16f,0.17f};
            it.metallic = it.role == 3 ? 0.95f : 0.08f;
            it.roughness = it.role == 3 ? 0.16f : 0.82f;
            rw.parts.push_back(it);
        }
        ac.riggedWheels.push_back(std::move(rw));
    }

    float carW = std::max(0.8f, fmax.x - fmin.x);
    float carH = std::max(0.5f, fmax.y - fmin.y);
    float carL = std::max(1.2f, fmax.z - fmin.z);
    ac.dims = {carW, carH, carL};
    ac.minY = fmin.y;
    ac.halfW = clampf(carW * 0.48f, 0.6f, 2.5f);
    ac.halfL = clampf(carL * 0.48f, 1.0f, 4.5f);
    ac.wheelRadius = cntR > 0 ? (sumR / cntR) : 0.355f;
    ac.usesStockWheels = (opts.wheelMode == 1) || (opts.wheelMode == 0 && ac.riggedWheels.empty());

    float exZ = fmin.z - 0.04f;
    float exY = clampf(0.25f * (carH / 1.2f), 0.16f, 0.55f);
    float hlY = clampf(0.55f * carH, 0.35f, 1.05f);
    float hlZ = fmax.z - 0.12f;
    float hlX = carW * 0.34f;
    ac.headlightLocal[0] = {-hlX, hlY, hlZ};
    ac.headlightLocal[1] = { hlX, hlY, hlZ};
    ac.exhaustLocal[0] = {-carW * 0.28f, exY, exZ};
    ac.exhaustLocal[1] = {-carW * 0.19f, exY, exZ};
    ac.exhaustLocal[2] = { carW * 0.19f, exY, exZ};
    ac.exhaustLocal[3] = { carW * 0.28f, exY, exZ};
    return ac;
}

} // namespace apex
