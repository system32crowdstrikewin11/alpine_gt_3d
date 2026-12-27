#pragma once
#include <cmath>
#include <cstdint>
#include <algorithm>
#include <cstring>
#include <vector>

namespace apex {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr float kDeg2Rad = kPi / 180.0f;

inline float clampf(float x, float a, float b) { return std::max(a, std::min(b, x)); }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
inline float smoothstep(float e0, float e1, float x) {
    float t = clampf((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
inline float expLerp(float a, float b, float k, float dt) {
    return a + (b - a) * (1.0f - std::exp(-k * dt));
}
inline float wrapAngle(float a) {
    while (a > kPi) a -= kTwoPi;
    while (a < -kPi) a += kTwoPi;
    return a;
}
inline float fractf(float x) { return x - std::floor(x); }
inline float hash2(float x, float y) {
    // Precision-stable hash avoiding large sin() artifacts across desktop and Mali
    float px = fractf(x * 0.1031f);
    float py = fractf(y * 0.1030f);
    float pz = fractf(x * 0.0973f);
    float d = px * (py + 33.33f) + py * (pz + 33.33f) + pz * (px + 33.33f);
    px += d; py += d; pz += d;
    return fractf((px + py) * pz);
}
inline float hash1(float x) {
    float p = fractf(x * 0.1031f);
    p *= p + 33.33f;
    p *= p + p;
    return fractf(p);
}

inline float valueNoise2D(float x, float y) {
    float ix = std::floor(x), iy = std::floor(y);
    float fx = x - ix, fy = y - iy;
    float ux = fx * fx * (3.0f - 2.0f * fx);
    float uy = fy * fy * (3.0f - 2.0f * fy);
    float a = hash2(ix, iy), b = hash2(ix + 1.0f, iy);
    float c = hash2(ix, iy + 1.0f), d = hash2(ix + 1.0f, iy + 1.0f);
    return lerpf(lerpf(a, b, ux), lerpf(c, d, ux), uy);
}

inline float fbm2D(float x, float y, int oct = 5) {
    float v = 0.0f, a = 0.5f, f = 1.0f;
    for (int i = 0; i < oct; ++i) {
        v += a * valueNoise2D(x * f, y * f);
        f *= 2.03f;
        a *= 0.5f;
    }
    return v;
}

inline float ridgeNoise2D(float x, float y, int oct = 4) {
    float v = 0.0f, a = 0.5f, f = 1.0f, w = 1.0f;
    for (int i = 0; i < oct; ++i) {
        float n = 1.0f - std::fabs(valueNoise2D(x * f, y * f) * 2.0f - 1.0f);
        n = n * n * w;
        w = clampf(n * 1.4f, 0.2f, 1.0f);
        v += n * a;
        f *= 2.1f;
        a *= 0.5f;
    }
    return v;
}

struct Vec2 {
    float x = 0, y = 0;
    Vec2() = default;
    Vec2(float x_, float y_) : x(x_), y(y_) {}
};

struct Vec3 {
    float x = 0, y = 0, z = 0;
    Vec3() = default;
    Vec3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}
    Vec3 operator+(const Vec3& b) const { return {x + b.x, y + b.y, z + b.z}; }
    Vec3 operator-(const Vec3& b) const { return {x - b.x, y - b.y, z - b.z}; }
    Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
    Vec3& operator+=(const Vec3& b) { x += b.x; y += b.y; z += b.z; return *this; }
    static float dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
    static Vec3 cross(const Vec3& a, const Vec3& b) {
        return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    }
    float len() const { return std::sqrt(x * x + y * y + z * z); }
    Vec3 normalized() const {
        float l = len();
        return l > 1e-6f ? Vec3{x / l, y / l, z / l} : Vec3{0, 1, 0};
    }
    static Vec3 lerp(const Vec3& a, const Vec3& b, float t) {
        return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
    }
};

struct alignas(16) Vec4 {
    float x = 0, y = 0, z = 0, w = 0;
    Vec4() = default;
    Vec4(float x_, float y_, float z_, float w_) : x(x_), y(y_), z(z_), w(w_) {}
    Vec4(const Vec3& v, float w_) : x(v.x), y(v.y), z(v.z), w(w_) {}
};

// Column-major 4x4 matrix tailored for Vulkan NDC (depth [0, 1], Y-flipped projection)
struct alignas(16) Mat4 {
    float m[16];

    static Mat4 identity() {
        Mat4 o{};
        o.m[0] = o.m[5] = o.m[10] = o.m[15] = 1.0f;
        return o;
    }

    static Mat4 mul(const Mat4& a, const Mat4& b) {
        Mat4 out{};
        for (int i = 0; i < 4; ++i) {
            float b0 = b.m[i * 4 + 0], b1 = b.m[i * 4 + 1], b2 = b.m[i * 4 + 2], b3 = b.m[i * 4 + 3];
            out.m[i * 4 + 0] = b0 * a.m[0] + b1 * a.m[4] + b2 * a.m[8]  + b3 * a.m[12];
            out.m[i * 4 + 1] = b0 * a.m[1] + b1 * a.m[5] + b2 * a.m[9]  + b3 * a.m[13];
            out.m[i * 4 + 2] = b0 * a.m[2] + b1 * a.m[6] + b2 * a.m[10] + b3 * a.m[14];
            out.m[i * 4 + 3] = b0 * a.m[3] + b1 * a.m[7] + b2 * a.m[11] + b3 * a.m[15];
        }
        return out;
    }

    // Vulkan RH perspective: Y flipped (-f) so +Y world maps to screen up, depth mapped [0, 1].
    // With Y negated, CCW world-space front faces become CW in framebuffer space (VK_FRONT_FACE_CLOCKWISE).
    static Mat4 perspectiveVK(float fovy, float aspect, float nearZ, float farZ) {
        Mat4 out{};
        float f = 1.0f / std::tan(fovy * 0.5f);
        out.m[0]  = f / std::max(aspect, 0.01f);
        out.m[5]  = -f;
        out.m[10] = farZ / (nearZ - farZ);
        out.m[11] = -1.0f;
        out.m[14] = (farZ * nearZ) / (nearZ - farZ);
        return out;
    }

    static Mat4 orthoVK(float l, float r, float b, float t, float n, float f) {
        Mat4 out{};
        out.m[0]  =  2.0f / (r - l);
        out.m[5]  = -2.0f / (t - b); // Y flip matching Vulkan image coordinates
        out.m[10] =  1.0f / (n - f);
        out.m[12] = -(r + l) / (r - l);
        out.m[13] =  (t + b) / (t - b);
        out.m[14] =  n / (n - f);
        out.m[15] =  1.0f;
        return out;
    }

    static Mat4 lookAt(const Vec3& eye, const Vec3& center, const Vec3& up) {
        Vec3 z = (eye - center).normalized();
        Vec3 x = Vec3::cross(up, z).normalized();
        Vec3 y = Vec3::cross(z, x);
        Mat4 out{};
        out.m[0] = x.x; out.m[1] = y.x; out.m[2]  = z.x; out.m[3]  = 0;
        out.m[4] = x.y; out.m[5] = y.y; out.m[6]  = z.y; out.m[7]  = 0;
        out.m[8] = x.z; out.m[9] = y.z; out.m[10] = z.z; out.m[11] = 0;
        out.m[12] = -Vec3::dot(x, eye);
        out.m[13] = -Vec3::dot(y, eye);
        out.m[14] = -Vec3::dot(z, eye);
        out.m[15] = 1.0f;
        return out;
    }

    static Mat4 fromPosYawPitchRoll(float x, float y, float z, float yaw, float pitch, float roll,
                                    float sx = 1.0f, float sy = 1.0f, float sz = 1.0f) {
        float cy = std::cos(yaw), syw = std::sin(yaw);
        float cp = std::cos(pitch), sp = std::sin(pitch);
        float cr = std::cos(roll), sr = std::sin(roll);
        float m00 = cy * cr + syw * sp * sr,  m01 = -cy * sr + syw * sp * cr, m02 = syw * cp;
        float m10 = cp * sr,                  m11 = cp * cr,                  m12 = -sp;
        float m20 = -syw * cr + cy * sp * sr, m21 = syw * sr + cy * sp * cr,  m22 = cy * cp;
        Mat4 out{};
        out.m[0] = m00 * sx; out.m[1] = m10 * sx; out.m[2]  = m20 * sx; out.m[3]  = 0;
        out.m[4] = m01 * sy; out.m[5] = m11 * sy; out.m[6]  = m21 * sy; out.m[7]  = 0;
        out.m[8] = m02 * sz; out.m[9] = m12 * sz; out.m[10] = m22 * sz; out.m[11] = 0;
        out.m[12] = x; out.m[13] = y; out.m[14] = z; out.m[15] = 1.0f;
        return out;
    }

    static bool invert(const Mat4& in, Mat4& out) {
        const float* a = in.m;
        float a00=a[0],a01=a[1],a02=a[2],a03=a[3],a10=a[4],a11=a[5],a12=a[6],a13=a[7],
              a20=a[8],a21=a[9],a22=a[10],a23=a[11],a30=a[12],a31=a[13],a32=a[14],a33=a[15];
        float b00=a00*a11-a01*a10, b01=a00*a12-a02*a10, b02=a00*a13-a03*a10,
              b03=a01*a12-a02*a11, b04=a01*a13-a03*a11, b05=a02*a13-a03*a12,
              b06=a20*a31-a21*a30, b07=a20*a32-a22*a30, b08=a20*a33-a23*a30,
              b09=a21*a32-a22*a31, b10=a21*a33-a23*a31, b11=a22*a33-a23*a32;
        float det = b00*b11 - b01*b10 + b02*b09 + b03*b08 - b04*b07 + b05*b06;
        if (std::fabs(det) < 1e-12f) return false;
        det = 1.0f / det;
        float* o = out.m;
        o[0]=(a11*b11-a12*b10+a13*b09)*det;  o[1]=(a02*b10-a01*b11-a03*b09)*det;
        o[2]=(a31*b05-a32*b04+a33*b03)*det;  o[3]=(a22*b04-a21*b05-a23*b03)*det;
        o[4]=(a12*b08-a10*b11-a13*b07)*det;  o[5]=(a00*b11-a02*b08+a03*b07)*det;
        o[6]=(a32*b02-a30*b05-a33*b01)*det;  o[7]=(a20*b05-a22*b02+a23*b01)*det;
        o[8]=(a10*b10-a11*b08+a13*b06)*det;  o[9]=(a01*b08-a00*b10-a03*b06)*det;
        o[10]=(a30*b04-a31*b02+a33*b00)*det; o[11]=(a21*b02-a20*b04-a23*b00)*det;
        o[12]=(a11*b07-a10*b09-a12*b06)*det; o[13]=(a00*b09-a01*b07+a02*b06)*det;
        o[14]=(a31*b01-a30*b03-a32*b00)*det; o[15]=(a20*b03-a21*b01+a22*b00)*det;
        return true;
    }
};

struct Vertex {
    float px, py, pz;
    float nx, ny, nz;
    float u, v;
    float r, g, b;
};

// Portable IEEE 754 binary32 -> binary16 (round-to-nearest-even) for quantized mesh UVs.
inline uint16_t floatToHalf(float val) {
    uint32_t x = 0;
    std::memcpy(&x, &val, sizeof(x));
    uint32_t sign = (x >> 16) & 0x8000u;
    int32_t exp = (int32_t)((x >> 23) & 0xFFu) - 127 + 15;
    uint32_t mant = x & 0x007FFFFFu;
    if (exp <= 0) {
        if (exp < -10) return (uint16_t)sign;
        mant |= 0x00800000u;
        uint32_t shift = (uint32_t)(14 - exp);
        uint32_t halfM = mant >> shift;
        if ((mant >> (shift - 1)) & 1u) halfM += 1u;
        return (uint16_t)(sign | halfM);
    }
    if (exp >= 31) {
        return (uint16_t)(sign | 0x7C00u); // Clamp huge values to +/-inf safely
    }
    uint32_t halfM = mant >> 13;
    if ((mant & 0x00001000u) != 0u) {
        halfM += 1u;
        if (halfM == 0x400u) {
            halfM = 0;
            exp += 1;
            if (exp >= 31) return (uint16_t)(sign | 0x7C00u);
        }
    }
    return (uint16_t)(sign | ((uint32_t)exp << 10) | halfM);
}

inline float halfToFloat(uint16_t h) {
    uint32_t sign = ((uint32_t)h & 0x8000u) << 16;
    uint32_t exp = (h >> 10) & 0x1Fu;
    uint32_t mant = h & 0x03FFu;
    uint32_t out = 0;
    if (exp == 0) {
        if (mant == 0) {
            out = sign;
        } else {
            exp = 127 - 15 + 1;
            while ((mant & 0x0400u) == 0u) { mant <<= 1; exp--; }
            mant &= 0x03FFu;
            out = sign | (exp << 23) | (mant << 13);
        }
    } else if (exp == 31) {
        out = sign | 0x7F800000u | (mant << 13);
    } else {
        out = sign | ((exp + 127 - 15) << 23) | (mant << 13);
    }
    float f = 0.0f;
    std::memcpy(&f, &out, sizeof(f));
    return f;
}

// Hardware-native 24-byte quantized GPU vertex (45.5% smaller than 44-byte float Vertex).
// Keeps fp32 position at offset 0 for exact 2.36km terrain precision and zero-cost RT BLAS input!
struct QuantVertex {
    float px, py, pz;        // 12B: VK_FORMAT_R32G32B32_SFLOAT
    int8_t nx, ny, nz, npad; //  4B: VK_FORMAT_R8G8B8A8_SNORM
    uint16_t u_h, v_h;       //  4B: VK_FORMAT_R16G16_SFLOAT
    uint8_t r, g, b, a;      //  4B: VK_FORMAT_R8G8B8A8_UNORM
};
static_assert(sizeof(QuantVertex) == 24, "QuantVertex must be exactly 24 bytes");

inline QuantVertex quantizeVertex(const Vertex& v) {
    float nLen = std::sqrt(v.nx * v.nx + v.ny * v.ny + v.nz * v.nz);
    float invL = nLen > 1e-6f ? (1.0f / nLen) : 0.0f;
    float nx = nLen > 1e-6f ? (v.nx * invL) : 0.0f;
    float ny = nLen > 1e-6f ? (v.ny * invL) : 1.0f;
    float nz = nLen > 1e-6f ? (v.nz * invL) : 0.0f;
    auto toSnorm8 = [](float f) -> int8_t {
        return (int8_t)std::clamp((int)std::lround(clampf(f, -1.0f, 1.0f) * 127.0f), -127, 127);
    };
    auto toUnorm8 = [](float f) -> uint8_t {
        return (uint8_t)std::clamp((int)std::lround(clampf(f, 0.0f, 1.0f) * 255.0f), 0, 255);
    };
    QuantVertex q{};
    q.px = v.px; q.py = v.py; q.pz = v.pz;
    q.nx = toSnorm8(nx); q.ny = toSnorm8(ny); q.nz = toSnorm8(nz); q.npad = 0;
    q.u_h = floatToHalf(v.u);
    q.v_h = floatToHalf(v.v);
    q.r = toUnorm8(v.r); q.g = toUnorm8(v.g); q.b = toUnorm8(v.b); q.a = 255;
    return q;
}

struct InstanceData {
    float x, y, z, scale;
    float yaw, hue, tiltX, tiltZ;
};

struct MeshData {
    std::vector<Vertex> verts;
    std::vector<uint32_t> indices;
};

struct Frustum {
    Vec4 planes[6]; // normalized (nx, ny, nz, d) where dot(n, p) + d >= 0 is inside

    static Frustum fromVP(const Mat4& vp) {
        Frustum f{};
        auto row = [&](int r) -> Vec4 {
            return {vp.m[r], vp.m[4 + r], vp.m[8 + r], vp.m[12 + r]};
        };
        Vec4 r0 = row(0), r1 = row(1), r2 = row(2), r3 = row(3);
        auto make = [](const Vec4& a, const Vec4& b, float s) -> Vec4 {
            Vec4 p{a.x + b.x * s, a.y + b.y * s, a.z + b.z * s, a.w + b.w * s};
            float l = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
            if (l > 1e-6f) { p.x /= l; p.y /= l; p.z /= l; p.w /= l; }
            return p;
        };
        f.planes[0] = make(r3, r0,  1.0f); // Left
        f.planes[1] = make(r3, r0, -1.0f); // Right
        f.planes[2] = make(r3, r1,  1.0f); // Bottom/Top
        f.planes[3] = make(r3, r1, -1.0f); // Top/Bottom
        f.planes[4] = make(r2, {0,0,0,0}, 0.0f); // Near (z >= 0)
        f.planes[5] = make(r3, r2, -1.0f); // Far (z <= w)
        return f;
    }

    bool intersectsAABB(const Vec3& bmin, const Vec3& bmax, float pad = 0.0f) const {
        for (int i = 0; i < 6; ++i) {
            const Vec4& p = planes[i];
            float px = (p.x >= 0.0f) ? (bmax.x + pad) : (bmin.x - pad);
            float py = (p.y >= 0.0f) ? (bmax.y + pad) : (bmin.y - pad);
            float pz = (p.z >= 0.0f) ? (bmax.z + pad) : (bmin.z - pad);
            if (p.x * px + p.y * py + p.z * pz + p.w < 0.0f) return false;
        }
        return true;
    }
};

} // namespace apex
