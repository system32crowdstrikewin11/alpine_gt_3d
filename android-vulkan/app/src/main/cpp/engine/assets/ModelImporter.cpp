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

// ---- Minimal zero-dependency JSON parser for glTF 2.0 (.glb / .gltf) ----
namespace gltf_mini {
struct Val {
    enum Type { Null, Bool, Num, Str, Arr, Obj } t = Null;
    bool b = false; double n = 0; std::string s;
    std::vector<Val> a; std::map<std::string, Val> o;
    const Val* get(const char* k) const {
        if (t != Obj) return nullptr;
        auto it = o.find(k); return it == o.end() ? nullptr : &it->second;
    }
    double num(double d = 0.0) const { return t == Num ? n : d; }
    int integer(int d = 0) const { return t == Num ? (int)std::llround(n) : d; }
    const std::string& str() const { static const std::string e; return t == Str ? s : e; }
};
struct P {
    const char* p; const char* e;
    void ws() { while (p < e && (*p==' '||*p=='\n'||*p=='\r'||*p=='\t')) ++p; }
    bool parseStr(std::string& out) {
        if (p >= e || *p != '"') return false;
        ++p; out.clear();
        while (p < e && *p != '"') {
            if (*p == '\\' && p + 1 < e) { ++p; out.push_back(*p == 'n' ? '\n' : (*p == 't' ? '\t' : *p)); }
            else out.push_back(*p);
            ++p;
        }
        if (p >= e || *p != '"') return false;
        ++p; return true;
    }
    bool parse(Val& v, int depth = 0) {
        if (depth > 32) return false;
        ws(); if (p >= e) return false;
        if (*p == '{') {
            ++p; v.t = Val::Obj; ws();
            if (p < e && *p == '}') { ++p; return true; }
            while (p < e) {
                ws(); std::string k; if (!parseStr(k)) return false;
                ws(); if (p >= e || *p != ':') return false; ++p;
                Val child; if (!parse(child, depth + 1)) return false;
                v.o[std::move(k)] = std::move(child);
                ws(); if (p < e && *p == ',') { ++p; continue; }
                if (p < e && *p == '}') { ++p; return true; }
                return false;
            }
            return false;
        }
        if (*p == '[') {
            ++p; v.t = Val::Arr; ws();
            if (p < e && *p == ']') { ++p; return true; }
            while (p < e) {
                Val child; if (!parse(child, depth + 1)) return false;
                v.a.push_back(std::move(child));
                ws(); if (p < e && *p == ',') { ++p; continue; }
                if (p < e && *p == ']') { ++p; return true; }
                return false;
            }
            return false;
        }
        if (*p == '"') { v.t = Val::Str; return parseStr(v.s); }
        if (e - p >= 4 && std::memcmp(p, "true", 4) == 0) { v.t = Val::Bool; v.b = true; p += 4; return true; }
        if (e - p >= 5 && std::memcmp(p, "false", 5) == 0) { v.t = Val::Bool; v.b = false; p += 5; return true; }
        if (e - p >= 4 && std::memcmp(p, "null", 4) == 0) { v.t = Val::Null; p += 4; return true; }
        char* endNum = nullptr;
        double d = std::strtod(p, &endNum);
        if (endNum == p) return false;
        v.t = Val::Num; v.n = d; p = endNum; return true;
    }
};
} // namespace gltf_mini

static bool decodeBase64(const std::string& in, std::vector<uint8_t>& out) {
    static int8_t T[256]; static bool init = false;
    if (!init) {
        std::memset(T, -1, 256);
        const char* chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (int i = 0; i < 64; ++i) T[(uint8_t)chars[i]] = (int8_t)i;
        init = true;
    }
    int val = 0, valb = -8;
    out.clear(); out.reserve(in.size() * 3 / 4);
    for (unsigned char c : in) {
        if (c == '=') break;
        if (T[c] < 0) continue;
        val = (val << 6) + T[c]; valb += 6;
        if (valb >= 0) { out.push_back((uint8_t)((val >> valb) & 0xFF)); valb -= 8; }
    }
    return !out.empty();
}

static bool parseGltf2(const std::string& fileName, const std::string& jsonStr,
                       const uint8_t* binPtr, size_t binSize, RawModel& out, std::string& outErr) {
    if (jsonStr.find("KHR_draco_mesh_compression") != std::string::npos) {
        outErr = "Draco-compressed GLB is unsupported; export uncompressed GLB/glTF/OBJ/STL";
        return false;
    }
    gltf_mini::Val root;
    gltf_mini::P parser{jsonStr.data(), jsonStr.data() + jsonStr.size()};
    if (!parser.parse(root) || root.t != gltf_mini::Val::Obj) {
        outErr = "Failed to parse glTF JSON";
        return false;
    }
    std::vector<std::vector<uint8_t>> decodedBufs;
    const auto* bufsV = root.get("buffers");
    if (bufsV && bufsV->t == gltf_mini::Val::Arr) {
        decodedBufs.resize(bufsV->a.size());
        for (size_t i = 0; i < bufsV->a.size(); ++i) {
            const auto* uriV = bufsV->a[i].get("uri");
            if (uriV && uriV->t == gltf_mini::Val::Str) {
                size_t comma = uriV->s.find("base64,");
                if (comma != std::string::npos) decodeBase64(uriV->s.substr(comma + 7), decodedBufs[i]);
            }
        }
    }
    auto getBufData = [&](int bufIdx, const uint8_t*& ptr, size_t& sz) -> bool {
        if (bufIdx == 0 && binPtr && binSize > 0) { ptr = binPtr; sz = binSize; return true; }
        if (bufIdx >= 0 && bufIdx < (int)decodedBufs.size() && !decodedBufs[bufIdx].empty()) {
            ptr = decodedBufs[bufIdx].data(); sz = decodedBufs[bufIdx].size(); return true;
        }
        return false;
    };
    const auto* bvs = root.get("bufferViews");
    const auto* accs = root.get("accessors");
    const auto* meshes = root.get("meshes");
    const auto* mats = root.get("materials");
    if (!bvs || !accs || !meshes || meshes->t != gltf_mini::Val::Arr) {
        outErr = "glTF missing meshes/accessors";
        return false;
    }
    auto readAccFloats = [&](int ai, int expectComps, std::vector<float>& dst) -> bool {
        if (ai < 0 || ai >= (int)accs->a.size()) return false;
        const auto& a = accs->a[ai];
        int bvi = a.get("bufferView") ? a.get("bufferView")->integer(-1) : -1;
        int cnt = a.get("count") ? a.get("count")->integer(0) : 0;
        int compType = a.get("componentType") ? a.get("componentType")->integer(0) : 0;
        size_t aOff = a.get("byteOffset") ? (size_t)a.get("byteOffset")->integer(0) : 0;
        if (bvi < 0 || bvi >= (int)bvs->a.size() || cnt <= 0 || compType != 5126) return false;
        const auto& bv = bvs->a[bvi];
        const uint8_t* bp = nullptr; size_t bs = 0;
        if (!getBufData(bv.get("buffer") ? bv.get("buffer")->integer(0) : 0, bp, bs)) return false;
        size_t bvOff = bv.get("byteOffset") ? (size_t)bv.get("byteOffset")->integer(0) : 0;
        size_t stride = bv.get("byteStride") ? (size_t)bv.get("byteStride")->integer(0) : (size_t)expectComps * 4;
        if (stride == 0) stride = (size_t)expectComps * 4;
        dst.resize((size_t)cnt * expectComps);
        for (int i = 0; i < cnt; ++i) {
            size_t o = bvOff + aOff + (size_t)i * stride;
            if (o + expectComps * 4 > bs) return false;
            std::memcpy(&dst[(size_t)i * expectComps], bp + o, expectComps * 4);
        }
        return true;
    };
    auto readAccIndices = [&](int ai, std::vector<uint32_t>& dst) -> bool {
        if (ai < 0 || ai >= (int)accs->a.size()) return false;
        const auto& a = accs->a[ai];
        int bvi = a.get("bufferView") ? a.get("bufferView")->integer(-1) : -1;
        int cnt = a.get("count") ? a.get("count")->integer(0) : 0;
        int compType = a.get("componentType") ? a.get("componentType")->integer(0) : 0;
        size_t aOff = a.get("byteOffset") ? (size_t)a.get("byteOffset")->integer(0) : 0;
        if (bvi < 0 || bvi >= (int)bvs->a.size() || cnt <= 0) return false;
        const auto& bv = bvs->a[bvi];
        const uint8_t* bp = nullptr; size_t bs = 0;
        if (!getBufData(bv.get("buffer") ? bv.get("buffer")->integer(0) : 0, bp, bs)) return false;
        size_t bvOff = bv.get("byteOffset") ? (size_t)bv.get("byteOffset")->integer(0) : 0;
        size_t szC = (compType == 5125) ? 4 : ((compType == 5123) ? 2 : 1);
        dst.resize((size_t)cnt);
        for (int i = 0; i < cnt; ++i) {
            size_t o = bvOff + aOff + (size_t)i * szC;
            if (o + szC > bs) return false;
            if (compType == 5125) { uint32_t v; std::memcpy(&v, bp + o, 4); dst[i] = v; }
            else if (compType == 5123) { uint16_t v; std::memcpy(&v, bp + o, 2); dst[i] = v; }
            else { dst[i] = bp[o]; }
        }
        return true;
    };

    out.name = fileName;
    out.parts.clear();
    for (size_t mi = 0; mi < meshes->a.size(); ++mi) {
        const auto& m = meshes->a[mi];
        std::string mName = m.get("name") ? m.get("name")->str() : ("Mesh_" + std::to_string(mi));
        const auto* prims = m.get("primitives");
        if (!prims || prims->t != gltf_mini::Val::Arr) continue;
        for (size_t pi = 0; pi < prims->a.size(); ++pi) {
            const auto& pr = prims->a[pi];
            const auto* attrs = pr.get("attributes");
            if (!attrs || !attrs->get("POSITION")) continue;
            std::vector<float> pos, nrm, uv;
            if (!readAccFloats(attrs->get("POSITION")->integer(-1), 3, pos)) continue;
            bool hasNrm = attrs->get("NORMAL") && readAccFloats(attrs->get("NORMAL")->integer(-1), 3, nrm);
            bool hasUv  = attrs->get("TEXCOORD_0") && readAccFloats(attrs->get("TEXCOORD_0")->integer(-1), 2, uv);
            size_t vc = pos.size() / 3;
            RawPart rp;
            rp.name = mName + (prims->a.size() > 1 ? ("_" + std::to_string(pi)) : "");
            if (mats && pr.get("material")) {
                int matIdx = pr.get("material")->integer(-1);
                if (matIdx >= 0 && matIdx < (int)mats->a.size()) {
                    const auto& mt = mats->a[matIdx];
                    if (mt.get("name")) rp.name += "_" + mt.get("name")->str();
                    const auto* pbr = mt.get("pbrMetallicRoughness");
                    if (pbr) {
                        const auto* bc = pbr->get("baseColorFactor");
                        if (bc && bc->t == gltf_mini::Val::Arr && bc->a.size() >= 3) {
                            rp.baseColor = {(float)bc->a[0].num(0.9), (float)bc->a[1].num(0.9), (float)bc->a[2].num(0.9)};
                            if (bc->a.size() >= 4 && bc->a[3].num(1.0) < 0.85) rp.isGlass = true;
                        }
                        if (pbr->get("metallicFactor")) rp.metallic = (float)pbr->get("metallicFactor")->num(0.5);
                        if (pbr->get("roughnessFactor")) rp.roughness = (float)pbr->get("roughnessFactor")->num(0.35);
                    }
                    if (mt.get("alphaMode") && mt.get("alphaMode")->str() == "BLEND") rp.isGlass = true;
                }
            }
            rp.mesh.verts.resize(vc);
            for (size_t i = 0; i < vc; ++i) {
                Vertex v{};
                v.px = pos[i*3+0]; v.py = pos[i*3+1]; v.pz = pos[i*3+2];
                if (hasNrm && i*3+2 < nrm.size()) { v.nx = nrm[i*3+0]; v.ny = nrm[i*3+1]; v.nz = nrm[i*3+2]; }
                else { v.nx = 0; v.ny = 1; v.nz = 0; }
                if (hasUv && i*2+1 < uv.size()) { v.u = uv[i*2+0]; v.v = uv[i*2+1]; }
                v.r = 1; v.g = 1; v.b = 1;
                rp.mesh.verts[i] = v;
            }
            if (pr.get("indices")) {
                readAccIndices(pr.get("indices")->integer(-1), rp.mesh.indices);
            } else {
                rp.mesh.indices.resize(vc);
                for (size_t i = 0; i < vc; ++i) rp.mesh.indices[i] = (uint32_t)i;
            }
            if (!hasNrm && rp.mesh.indices.size() >= 3) {
                for (auto& v : rp.mesh.verts) { v.nx = 0; v.ny = 0; v.nz = 0; }
                for (size_t k = 0; k + 2 < rp.mesh.indices.size(); k += 3) {
                    uint32_t i0 = rp.mesh.indices[k], i1 = rp.mesh.indices[k+1], i2 = rp.mesh.indices[k+2];
                    if (i0 >= vc || i1 >= vc || i2 >= vc) continue;
                    Vec3 p0{rp.mesh.verts[i0].px, rp.mesh.verts[i0].py, rp.mesh.verts[i0].pz};
                    Vec3 p1{rp.mesh.verts[i1].px, rp.mesh.verts[i1].py, rp.mesh.verts[i1].pz};
                    Vec3 p2{rp.mesh.verts[i2].px, rp.mesh.verts[i2].py, rp.mesh.verts[i2].pz};
                    Vec3 fn = Vec3::cross(p1 - p0, p2 - p0);
                    for (uint32_t idx : {i0, i1, i2}) {
                        rp.mesh.verts[idx].nx += fn.x; rp.mesh.verts[idx].ny += fn.y; rp.mesh.verts[idx].nz += fn.z;
                    }
                }
                for (auto& v : rp.mesh.verts) {
                    Vec3 n = Vec3{v.nx, v.ny, v.nz}.normalized();
                    v.nx = n.x; v.ny = n.y; v.nz = n.z;
                }
            }
            if (!rp.mesh.indices.empty()) out.parts.push_back(std::move(rp));
        }
    }
    if (out.parts.empty()) { outErr = "glTF/GLB contained no valid triangles"; return false; }
    return true;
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
        if (jType != 0x4E4F534Au || 20 + (size_t)jLen > size) { outErr = "GLB JSON chunk missing"; return false; }
        std::string json(reinterpret_cast<const char*>(data + 20), jLen);
        const uint8_t* binPtr = nullptr; size_t binSz = 0;
        size_t off = 20 + (size_t)jLen;
        if (off + 8 <= size) {
            uint32_t bLen = 0, bType = 0;
            std::memcpy(&bLen, data + off, 4);
            std::memcpy(&bType, data + off + 4, 4);
            if (bType == 0x004E4942u && off + 8 + (size_t)bLen <= size) {
                binPtr = data + off + 8; binSz = bLen;
            }
        }
        return parseGltf2(fileName, json, binPtr, binSz, out, outErr);
    }
    if (ext.size() >= 5 && ext.substr(ext.size() - 5) == ".gltf") {
        std::string json(reinterpret_cast<const char*>(data), size);
        return parseGltf2(fileName, json, nullptr, 0, out, outErr);
    }
    outErr = "Unsupported format (supports .OBJ, .STL, .GLB, .glTF)";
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
