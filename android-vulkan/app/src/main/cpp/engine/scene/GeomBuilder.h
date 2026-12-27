#pragma once
#include "../math/Math.h"
#include <vector>

namespace apex {

struct GeomBuilder {
    MeshData data;

    uint32_t addVert(const Vec3& p, const Vec3& n, const Vec2& t, const Vec3& c = {1,1,1}) {
        uint32_t idx = (uint32_t)data.verts.size();
        data.verts.push_back({p.x, p.y, p.z, n.x, n.y, n.z, t.x, t.y, c.x, c.y, c.z});
        return idx;
    }
    void addTri(uint32_t a, uint32_t b, uint32_t c) {
        data.indices.push_back(a); data.indices.push_back(b); data.indices.push_back(c);
    }
    void addQuad(uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
        addTri(a, b, c); addTri(a, c, d);
    }
    void addBox(float cx, float cy, float cz, float sx, float sy, float sz,
                const Vec3& c = {1,1,1}, float uvScale = 1.0f, float aoBot = 1.0f) {
        float hx = sx*0.5f, hy = sy*0.5f, hz = sz*0.5f;
        struct Face { Vec3 n; Vec3 v[4]; float ao[4]; };
        const Face faces[6] = {
            {{ 1,0,0}, {{hx,-hy,hz},{hx,-hy,-hz},{hx,hy,-hz},{hx,hy,hz}}, {aoBot,aoBot,1,1}},
            {{-1,0,0}, {{-hx,-hy,-hz},{-hx,-hy,hz},{-hx,hy,hz},{-hx,hy,-hz}}, {aoBot,aoBot,1,1}},
            {{ 0,1,0}, {{-hx,hy,hz},{hx,hy,hz},{hx,hy,-hz},{-hx,hy,-hz}}, {1,1,1,1}},
            {{0,-1,0}, {{-hx,-hy,-hz},{hx,-hy,-hz},{hx,-hy,hz},{-hx,-hy,hz}}, {aoBot,aoBot,aoBot,aoBot}},
            {{ 0,0,1}, {{-hx,-hy,hz},{hx,-hy,hz},{hx,hy,hz},{-hx,hy,hz}}, {aoBot,aoBot,1,1}},
            {{0,0,-1}, {{hx,-hy,-hz},{-hx,-hy,-hz},{-hx,hy,-hz},{hx,hy,-hz}}, {aoBot,aoBot,1,1}},
        };
        for (const auto& f : faces) {
            uint32_t i0 = (uint32_t)data.verts.size();
            for (int k = 0; k < 4; ++k) {
                const auto& v = f.v[k];
                float a = f.ao[k];
                addVert({cx+v.x, cy+v.y, cz+v.z}, f.n, {(k==1||k==2)?uvScale:0.0f, (k>=2)?uvScale:0.0f}, c*a);
            }
            addQuad(i0, i0+1, i0+2, i0+3);
        }
    }
    void addCyl(float cx, float y0, float cz, float r0, float r1, float h, int seg,
                const Vec3& c0 = {1,1,1}, const Vec3& c1 = {1,1,1}, bool capTop = false, bool capBot = false) {
        uint32_t base = (uint32_t)data.verts.size();
        float ny = (r0 - r1) / (std::fabs(h) > 1e-4f ? h : 1.0f);
        for (int i = 0; i <= seg; ++i) {
            float u = (float)i / seg;
            float ang = u * kTwoPi, ca = std::cos(ang), sa = std::sin(ang);
            Vec3 n = Vec3{ca, ny, sa}.normalized();
            addVert({cx + ca*r0, y0, cz + sa*r0}, n, {u, 0.0f}, c0);
            addVert({cx + ca*r1, y0 + h, cz + sa*r1}, n, {u, 1.0f}, c1);
        }
        for (int i = 0; i < seg; ++i) {
            uint32_t i0 = base + i*2;
            addQuad(i0, i0+1, i0+3, i0+2);
        }
        if (capTop) {
            uint32_t cc = addVert({cx, y0+h, cz}, {0,1,0}, {0.5f,0.5f}, c1);
            for (int i = 0; i < seg; ++i) {
                float a0 = (float)i/seg*kTwoPi, a1 = (float)(i+1)/seg*kTwoPi;
                uint32_t p1 = addVert({cx+std::cos(a0)*r1, y0+h, cz+std::sin(a0)*r1}, {0,1,0}, {0.5f,0.5f}, c1);
                uint32_t p2 = addVert({cx+std::cos(a1)*r1, y0+h, cz+std::sin(a1)*r1}, {0,1,0}, {0.5f,0.5f}, c1);
                addTri(cc, p2, p1);
            }
        }
        if (capBot) {
            uint32_t cc = addVert({cx, y0, cz}, {0,-1,0}, {0.5f,0.5f}, c0);
            for (int i = 0; i < seg; ++i) {
                float a0 = (float)i/seg*kTwoPi, a1 = (float)(i+1)/seg*kTwoPi;
                uint32_t p1 = addVert({cx+std::cos(a0)*r0, y0, cz+std::sin(a0)*r0}, {0,-1,0}, {0.5f,0.5f}, c0);
                uint32_t p2 = addVert({cx+std::cos(a1)*r0, y0, cz+std::sin(a1)*r0}, {0,-1,0}, {0.5f,0.5f}, c0);
                addTri(cc, p1, p2);
            }
        }
    }
    void addSphere(float cx, float cy, float cz, float rad, int stacks, int slices,
                   const Vec3& col = {1,1,1}) {
        uint32_t sb = (uint32_t)data.verts.size();
        for (int r = 0; r <= stacks; ++r) {
            float phi = ((float)r / stacks) * kPi;
            float sp = std::sin(phi), cp = std::cos(phi);
            for (int c = 0; c <= slices; ++c) {
                float th = ((float)c / slices) * kTwoPi;
                Vec3 n{sp * std::cos(th), cp, sp * std::sin(th)};
                addVert({cx + n.x * rad, cy + n.y * rad, cz + n.z * rad}, n,
                        {(float)c / slices, (float)r / stacks}, col);
            }
        }
        for (int r = 0; r < stacks; ++r) {
            for (int c = 0; c < slices; ++c) {
                uint32_t a = sb + r * (slices + 1) + c;
                addQuad(a, a + slices + 1, a + slices + 2, a + 1);
            }
        }
    }
    void computeSmoothNormals() {
        for (auto& v : data.verts) { v.nx = v.ny = v.nz = 0.0f; }
        for (size_t i = 0; i + 2 < data.indices.size(); i += 3) {
            auto& a = data.verts[data.indices[i]];
            auto& b = data.verts[data.indices[i+1]];
            auto& c = data.verts[data.indices[i+2]];
            Vec3 e1{b.px-a.px, b.py-a.py, b.pz-a.pz};
            Vec3 e2{c.px-a.px, c.py-a.py, c.pz-a.pz};
            Vec3 fn = Vec3::cross(e1, e2);
            a.nx+=fn.x; a.ny+=fn.y; a.nz+=fn.z;
            b.nx+=fn.x; b.ny+=fn.y; b.nz+=fn.z;
            c.nx+=fn.x; c.ny+=fn.y; c.nz+=fn.z;
        }
        for (auto& v : data.verts) {
            Vec3 n = Vec3{v.nx, v.ny, v.nz}.normalized();
            v.nx = n.x; v.ny = n.y; v.nz = n.z;
        }
    }
};

} // namespace apex
