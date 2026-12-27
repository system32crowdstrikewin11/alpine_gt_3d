#include "AstcEncoder.h"
#include "../core/ThreadPool.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace apex {

namespace {

// Exact Khronos ASTC 1.0 3-bit weight unquantization table (Range 0..7 -> [0..64])
constexpr int kW3[8] = { 0, 9, 18, 27, 37, 46, 55, 64 };
constexpr float kW3F[8] = { 0.0f/64.0f, 9.0f/64.0f, 18.0f/64.0f, 27.0f/64.0f,
                            37.0f/64.0f, 46.0f/64.0f, 55.0f/64.0f, 64.0f/64.0f };

// Block mode 0x053 from Khronos DataFormat/astc.txt 2D layout row 1:
//   b10=0 (D_P=0), b9=0 (P=0), b8..7=00 (W=4), b6..5=10 (H=4), b4=1 (rho0=1),
//   b3..2=00, b1..0=11 (rho2=1, rho1=1) => rho=111 (range 0..7, 3-bit weights).
// Valid for ALL block footprints >= 4x4 (4x4, 6x6, 8x8, etc.) via Khronos bilinear weight infill!
constexpr uint32_t kBlockMode4x4_3bit = 0x053u;

inline float srgbToLin(float c) {
    return (c <= 0.04045f) ? (c / 12.92f) : std::pow((c + 0.055f) / 1.055f, 2.4f);
}
inline float linToSrgb(float c) {
    c = std::clamp(c, 0.0f, 1.0f);
    return (c <= 0.0031308f) ? (c * 12.92f) : (1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f);
}
inline uint8_t clampU8(float v) {
    return (uint8_t)std::clamp((int)std::lround(v), 0, 255);
}

inline void writeBitsLE(uint8_t blk[16], uint32_t startBit, uint32_t numBits, uint32_t value) {
    for (uint32_t b = 0; b < numBits; ++b) {
        if ((value >> b) & 1u) {
            uint32_t p = startBit + b;
            blk[p >> 3] |= (uint8_t)(1u << (p & 7u));
        }
    }
}

inline uint32_t readBitsLE(const uint8_t blk[16], uint32_t startBit, uint32_t numBits) {
    uint32_t v = 0;
    for (uint32_t b = 0; b < numBits; ++b) {
        uint32_t p = startBit + b;
        if ((blk[p >> 3] >> (p & 7u)) & 1u) v |= (1u << b);
    }
    return v;
}

// Precomputed Khronos ASTC C.2.19 bilinear weight-grid infill table for a (bx x by) block
// mapped to a 4x4 weight grid (16 weights).
struct InfillTable {
    uint32_t bx = 4, by = 4;
    uint32_t nPx = 16;
    uint8_t gIdx[64][4]{}; // indices in [0..15] for p00, p01, p10, p11
    uint8_t gW[64][4]{};   // integer bilinear weights summing to 16
    float gWF[64][4]{};    // float bilinear weights summing to 1.0
    float fullB[64][16]{}; // expanded basis weights for fast least-squares refinement

    void build(uint32_t w, uint32_t h) {
        bx = w; by = h; nPx = w * h;
        const int ds = (1024 + (int)(w / 2)) / (int)(w - 1);
        const int dt = (1024 + (int)(h / 2)) / (int)(h - 1);
        for (uint32_t y = 0; y < h; ++y) {
            for (uint32_t x = 0; x < w; ++x) {
                uint32_t pi = y * w + x;
                int cs = ds * (int)x;
                int ct = dt * (int)y;
                int gs = (cs * 3 + 32) >> 6; // N-1 = 3
                int gt = (ct * 3 + 32) >> 6; // M-1 = 3
                int js = gs >> 4, fs = gs & 15;
                int jt = gt >> 4, ft = gt & 15;
                int v = fs * ft;
                int w11 = (v + 8) >> 4;
                int w10 = ft - w11;
                int w01 = fs - w11;
                int w00 = 16 - fs - ft + w11;
                int j0 = std::clamp(js, 0, 3), j1 = std::clamp(js + 1, 0, 3);
                int t0 = std::clamp(jt, 0, 3), t1 = std::clamp(jt + 1, 0, 3);
                gIdx[pi][0] = (uint8_t)(t0 * 4 + j0);
                gIdx[pi][1] = (uint8_t)(t0 * 4 + j1);
                gIdx[pi][2] = (uint8_t)(t1 * 4 + j0);
                gIdx[pi][3] = (uint8_t)(t1 * 4 + j1);
                gW[pi][0] = (uint8_t)w00;
                gW[pi][1] = (uint8_t)w01;
                gW[pi][2] = (uint8_t)w10;
                gW[pi][3] = (uint8_t)w11;
                std::memset(fullB[pi], 0, sizeof(fullB[pi]));
                for (int k = 0; k < 4; ++k) {
                    float wf = gW[pi][k] * (1.0f / 16.0f);
                    gWF[pi][k] = wf;
                    fullB[pi][gIdx[pi][k]] += wf;
                }
            }
        }
    }

    inline int evalTexelWeightInt(uint32_t pi, const uint8_t gridIdx[16]) const {
        int acc = kW3[gridIdx[gIdx[pi][0]]] * gW[pi][0]
                + kW3[gridIdx[gIdx[pi][1]]] * gW[pi][1]
                + kW3[gridIdx[gIdx[pi][2]]] * gW[pi][2]
                + kW3[gridIdx[gIdx[pi][3]]] * gW[pi][3];
        return (acc + 8) >> 4;
    }
};

const InfillTable& getInfillTable(uint32_t bx, uint32_t by) {
    static const InfillTable kT4 = []() { InfillTable t; t.build(4, 4); return t; }();
    static const InfillTable kT6 = []() { InfillTable t; t.build(6, 6); return t; }();
    static const InfillTable kT8 = []() { InfillTable t; t.build(8, 8); return t; }();
    if (bx == 6 && by == 6) return kT6;
    if (bx == 8 && by == 8) return kT8;
    return kT4;
}

inline void encodeBlockRGB(const uint8_t px[64][3], const InfillTable& tab, uint8_t out[16]) {
    std::memset(out, 0, 16);
    const uint32_t nPx = tab.nPx;

    // Compute per-channel min/max & mean
    int minC[3] = {255, 255, 255}, maxC[3] = {0, 0, 0};
    float mean[3] = {0.0f, 0.0f, 0.0f};
    for (uint32_t i = 0; i < nPx; ++i) {
        for (int c = 0; c < 3; ++c) {
            int v = px[i][c];
            if (v < minC[c]) minC[c] = v;
            if (v > maxC[c]) maxC[c] = v;
            mean[c] += (float)v;
        }
    }
    const float invN = 1.0f / (float)nPx;
    for (int c = 0; c < 3; ++c) mean[c] *= invN;

    uint8_t e0[3], e1[3];
    uint8_t wIdx[16]{};

    if (minC[0] == maxC[0] && minC[1] == maxC[1] && minC[2] == maxC[2]) {
        // Exact lossless flat block
        e0[0] = e1[0] = (uint8_t)minC[0];
        e0[1] = e1[1] = (uint8_t)minC[1];
        e0[2] = e1[2] = (uint8_t)minC[2];
    } else {
        // 3x3 covariance + 6-step power iteration for dominant color axis
        float cov[3][3]{};
        for (uint32_t i = 0; i < nPx; ++i) {
            float d0 = (float)px[i][0] - mean[0];
            float d1 = (float)px[i][1] - mean[1];
            float d2 = (float)px[i][2] - mean[2];
            cov[0][0] += d0 * d0; cov[0][1] += d0 * d1; cov[0][2] += d0 * d2;
            cov[1][1] += d1 * d1; cov[1][2] += d1 * d2; cov[2][2] += d2 * d2;
        }
        cov[1][0] = cov[0][1]; cov[2][0] = cov[0][2]; cov[2][1] = cov[1][2];

        float sp0 = (float)(maxC[0] - minC[0]);
        float sp1 = (float)(maxC[1] - minC[1]);
        float sp2 = (float)(maxC[2] - minC[2]);
        float ax[3] = { sp0 + 0.01f, sp1 + 0.01f, sp2 + 0.01f };
        for (int it = 0; it < 6; ++it) {
            float nx[3] = {
                cov[0][0]*ax[0] + cov[0][1]*ax[1] + cov[0][2]*ax[2],
                cov[1][0]*ax[0] + cov[1][1]*ax[1] + cov[1][2]*ax[2],
                cov[2][0]*ax[0] + cov[2][1]*ax[1] + cov[2][2]*ax[2]
            };
            float len = std::sqrt(nx[0]*nx[0] + nx[1]*nx[1] + nx[2]*nx[2]);
            if (len < 1e-6f) break;
            ax[0] = nx[0] / len; ax[1] = nx[1] / len; ax[2] = nx[2] / len;
        }

        // Initial endpoints at min/max projection along principal axis
        float pMin = 1e30f, pMax = -1e30f;
        uint32_t iMin = 0, iMax = 0;
        for (uint32_t i = 0; i < nPx; ++i) {
            float p = ((float)px[i][0] - mean[0])*ax[0]
                    + ((float)px[i][1] - mean[1])*ax[1]
                    + ((float)px[i][2] - mean[2])*ax[2];
            if (p < pMin) { pMin = p; iMin = i; }
            if (p > pMax) { pMax = p; iMax = i; }
        }
        float f0[3] = { (float)px[iMin][0], (float)px[iMin][1], (float)px[iMin][2] };
        float f1[3] = { (float)px[iMax][0], (float)px[iMax][1], (float)px[iMax][2] };

        auto pickGridWeights = [&]() {
            float dr = f1[0] - f0[0], dg = f1[1] - f0[1], db = f1[2] - f0[2];
            float denom = dr*dr + dg*dg + db*db;
            if (denom < 1e-5f) {
                std::memset(wIdx, 0, 16);
                return;
            }
            if (nPx == 16) {
                for (int i = 0; i < 16; ++i) {
                    float t = std::clamp(((px[i][0] - f0[0])*dr + (px[i][1] - f0[1])*dg + (px[i][2] - f0[2])*db) / denom, 0.0f, 1.0f);
                    int bestW = 0; float bestD = 1e30f;
                    for (int w = 0; w < 8; ++w) {
                        float d = std::fabs(t - kW3F[w]);
                        if (d < bestD) { bestD = d; bestW = w; }
                    }
                    wIdx[i] = (uint8_t)bestW;
                }
            } else {
                // Target continuous weight per pixel, transpose-accumulate to 4x4 grid, then refine!
                float targetT[64];
                float accNum[16]{}, accDen[16]{};
                for (uint32_t i = 0; i < nPx; ++i) {
                    float t = std::clamp(((px[i][0] - f0[0])*dr + (px[i][1] - f0[1])*dg + (px[i][2] - f0[2])*db) / denom, 0.0f, 1.0f);
                    targetT[i] = t;
                    for (int k = 0; k < 4; ++k) {
                        float bw = tab.gWF[i][k];
                        if (bw > 0.0f) {
                            uint8_t gi = tab.gIdx[i][k];
                            accNum[gi] += bw * t;
                            accDen[gi] += bw;
                        }
                    }
                }
                float gridF[16];
                for (int g = 0; g < 16; ++g) {
                    gridF[g] = accDen[g] > 1e-5f ? std::clamp(accNum[g] / accDen[g], 0.0f, 1.0f) : 0.0f;
                    int bestW = 0; float bestD = 1e30f;
                    for (int w = 0; w < 8; ++w) {
                        float d = std::fabs(gridF[g] - kW3F[w]);
                        if (d < bestD) { bestD = d; bestW = w; }
                    }
                    wIdx[g] = (uint8_t)bestW;
                }
                // One fast coordinate-descent sweep against exact bilinear infill!
                for (int g = 0; g < 16; ++g) {
                    int curW = wIdx[g];
                    int bestW = curW;
                    float bestErr = 1e30f;
                    for (int cand = std::max(0, curW - 1); cand <= std::min(7, curW + 1); ++cand) {
                        wIdx[g] = (uint8_t)cand;
                        float err = 0.0f;
                        for (uint32_t i = 0; i < nPx; ++i) {
                            if (tab.fullB[i][g] <= 0.0f) continue;
                            float wt = tab.evalTexelWeightInt(i, wIdx) * (1.0f / 64.0f);
                            float d = wt - targetT[i];
                            err += d * d;
                        }
                        if (err < bestErr) { bestErr = err; bestW = cand; }
                    }
                    wIdx[g] = (uint8_t)bestW;
                }
            }
        };

        // 2 passes of least-squares optimal endpoint refinement using actual bilinearly-infilled weights
        for (int pass = 0; pass < 3; ++pass) {
            pickGridWeights();
            if (pass == 2) break;
            double aa = 0, ab = 0, bb = 0;
            double br[2] = {0,0}, bg[2] = {0,0}, bbv[2] = {0,0};
            for (uint32_t i = 0; i < nPx; ++i) {
                double w = (nPx == 16) ? (double)kW3F[wIdx[i]] : ((double)tab.evalTexelWeightInt(i, wIdx) * (1.0 / 64.0));
                double a = 1.0 - w;
                aa += a * a; ab += a * w; bb += w * w;
                br[0] += a * px[i][0]; br[1] += w * px[i][0];
                bg[0] += a * px[i][1]; bg[1] += w * px[i][1];
                bbv[0] += a * px[i][2]; bbv[1] += w * px[i][2];
            }
            double det = aa * bb - ab * ab;
            if (det > 1e-5) {
                double inv = 1.0 / det;
                f0[0] = std::clamp((float)((bb * br[0] - ab * br[1]) * inv), 0.0f, 255.0f);
                f1[0] = std::clamp((float)((aa * br[1] - ab * br[0]) * inv), 0.0f, 255.0f);
                f0[1] = std::clamp((float)((bb * bg[0] - ab * bg[1]) * inv), 0.0f, 255.0f);
                f1[1] = std::clamp((float)((aa * bg[1] - ab * bg[0]) * inv), 0.0f, 255.0f);
                f0[2] = std::clamp((float)((bb * bbv[0] - ab * bbv[1]) * inv), 0.0f, 255.0f);
                f1[2] = std::clamp((float)((aa * bbv[1] - ab * bbv[0]) * inv), 0.0f, 255.0f);
            }
        }

        e0[0] = clampU8(f0[0]); e0[1] = clampU8(f0[1]); e0[2] = clampU8(f0[2]);
        e1[0] = clampU8(f1[0]); e1[1] = clampU8(f1[1]); e1[2] = clampU8(f1[2]);
    }

    // CRITICAL: CEM 8 Blue-Contraction Guard (Khronos spec):
    // Require s1 >= s0 so hardware decodes direct (v0,v2,v4) and (v1,v3,v5) without blue contraction!
    int s0 = (int)e0[0] + (int)e0[1] + (int)e0[2];
    int s1 = (int)e1[0] + (int)e1[1] + (int)e1[2];
    if (s1 < s0) {
        std::swap(e0[0], e1[0]); std::swap(e0[1], e1[1]); std::swap(e0[2], e1[2]);
        for (int i = 0; i < 16; ++i) wIdx[i] = (uint8_t)(7u - wIdx[i]);
    }

    // Pack 128-bit ASTC block (LSB-up config/endpoints, MSB-down bit-reversed weights)
    writeBitsLE(out, 0,  11, kBlockMode4x4_3bit);
    writeBitsLE(out, 11,  2, 0u);  // 1 partition
    writeBitsLE(out, 13,  4, 8u);  // CEM 8: LDR RGB Direct (6 x 8-bit values)
    writeBitsLE(out, 17,  8, e0[0]);
    writeBitsLE(out, 25,  8, e1[0]);
    writeBitsLE(out, 33,  8, e0[1]);
    writeBitsLE(out, 41,  8, e1[1]);
    writeBitsLE(out, 49,  8, e0[2]);
    writeBitsLE(out, 57,  8, e1[2]);
    // 16 x 3-bit weights stored in reverse bit order starting from bit 127 downwards:
    for (int i = 0; i < 16; ++i) {
        uint32_t w = wIdx[i] & 7u;
        for (uint32_t b = 0; b < 3; ++b) {
            if ((w >> b) & 1u) {
                uint32_t bitPos = 127u - (uint32_t)(i * 3 + (int)b);
                out[bitPos >> 3] |= (uint8_t)(1u << (bitPos & 7u));
            }
        }
    }
}

std::vector<uint8_t> downsample2x(const std::vector<uint8_t>& src, uint32_t sw, uint32_t sh,
                                  uint32_t dw, uint32_t dh, bool isSrgb, bool isNormalMap) {
    std::vector<uint8_t> dst((size_t)dw * dh * 4, 255);
    for (uint32_t y = 0; y < dh; ++y) {
        for (uint32_t x = 0; x < dw; ++x) {
            uint32_t sx0 = std::min(sw - 1, x * 2);
            uint32_t sx1 = std::min(sw - 1, x * 2 + 1);
            uint32_t sy0 = std::min(sh - 1, y * 2);
            uint32_t sy1 = std::min(sh - 1, y * 2 + 1);
            const uint8_t* p[4] = {
                &src[((size_t)sy0 * sw + sx0) * 4],
                &src[((size_t)sy0 * sw + sx1) * 4],
                &src[((size_t)sy1 * sw + sx0) * 4],
                &src[((size_t)sy1 * sw + sx1) * 4],
            };
            uint8_t* o = &dst[((size_t)y * dw + x) * 4];
            if (isNormalMap) {
                float nx = 0, ny = 0, nz = 0;
                for (int k = 0; k < 4; ++k) {
                    nx += (p[k][0] / 255.0f) * 2.0f - 1.0f;
                    ny += (p[k][1] / 255.0f) * 2.0f - 1.0f;
                    nz += (p[k][2] / 255.0f) * 2.0f - 1.0f;
                }
                float len = std::sqrt(nx*nx + ny*ny + nz*nz);
                if (len < 1e-5f) { nx = 0; ny = 0; nz = 1; }
                else { nx /= len; ny /= len; nz /= len; }
                o[0] = clampU8((nx * 0.5f + 0.5f) * 255.0f);
                o[1] = clampU8((ny * 0.5f + 0.5f) * 255.0f);
                o[2] = clampU8((nz * 0.5f + 0.5f) * 255.0f);
                o[3] = 255;
            } else if (isSrgb) {
                float r = 0, g = 0, b = 0;
                for (int k = 0; k < 4; ++k) {
                    r += srgbToLin(p[k][0] / 255.0f);
                    g += srgbToLin(p[k][1] / 255.0f);
                    b += srgbToLin(p[k][2] / 255.0f);
                }
                o[0] = clampU8(linToSrgb(r * 0.25f) * 255.0f);
                o[1] = clampU8(linToSrgb(g * 0.25f) * 255.0f);
                o[2] = clampU8(linToSrgb(b * 0.25f) * 255.0f);
                o[3] = 255;
            } else {
                for (int c = 0; c < 3; ++c) {
                    o[c] = (uint8_t)((p[0][c] + p[1][c] + p[2][c] + p[3][c] + 2) >> 2);
                }
                o[3] = 255;
            }
        }
    }
    return dst;
}

} // namespace

std::vector<AstcMipLevel> encodeAstcMipChain(const uint8_t* rgba8, uint32_t width, uint32_t height,
                                             uint32_t blockX, uint32_t blockY,
                                             bool isSrgb, bool isNormalMap, bool generateMips) {
    std::vector<AstcMipLevel> chain;
    if (!rgba8 || width == 0 || height == 0) return chain;
    if (!((blockX == 4 && blockY == 4) || (blockX == 6 && blockY == 6) || (blockX == 8 && blockY == 8))) {
        blockX = 4; blockY = 4;
    }
    const InfillTable& tab = getInfillTable(blockX, blockY);

    std::vector<uint8_t> cur(rgba8, rgba8 + (size_t)width * height * 4);
    uint32_t cw = width, ch = height;

    for (;;) {
        AstcMipLevel lvl;
        lvl.width = cw;
        lvl.height = ch;
        lvl.blockX = blockX;
        lvl.blockY = blockY;
        lvl.blocksX = (cw + blockX - 1u) / blockX;
        lvl.blocksY = (ch + blockY - 1u) / blockY;
        lvl.data.resize((size_t)lvl.blocksX * lvl.blocksY * 16u);

        auto encodeRow = [&](size_t by0, size_t by1) {
            uint8_t px[64][3];
            for (size_t by = by0; by < by1; ++by) {
                for (uint32_t bx = 0; bx < lvl.blocksX; ++bx) {
                    for (uint32_t ty = 0; ty < blockY; ++ty) {
                        uint32_t sy = std::min(ch - 1, (uint32_t)by * blockY + ty);
                        for (uint32_t tx = 0; tx < blockX; ++tx) {
                            uint32_t sx = std::min(cw - 1, bx * blockX + tx);
                            const uint8_t* p = &cur[((size_t)sy * cw + sx) * 4];
                            uint32_t idx = ty * blockX + tx;
                            px[idx][0] = p[0]; px[idx][1] = p[1]; px[idx][2] = p[2];
                        }
                    }
                    encodeBlockRGB(px, tab, &lvl.data[(by * lvl.blocksX + bx) * 16u]);
                }
            }
        };

        if (lvl.blocksY >= 8 && lvl.blocksX * lvl.blocksY >= 256) {
            ThreadPool::global().parallelFor(lvl.blocksY, 4, encodeRow);
        } else {
            encodeRow(0, lvl.blocksY);
        }

        chain.push_back(std::move(lvl));
        if (!generateMips || (cw == 1 && ch == 1)) break;
        uint32_t nw = std::max(1u, cw >> 1);
        uint32_t nh = std::max(1u, ch >> 1);
        cur = downsample2x(cur, cw, ch, nw, nh, isSrgb, isNormalMap);
        cw = nw; ch = nh;
    }
    return chain;
}

std::vector<AstcMipLevel> encodeAstc4x4MipChain(const uint8_t* rgba8, uint32_t width, uint32_t height,
                                                bool isSrgb, bool isNormalMap, bool generateMips) {
    return encodeAstcMipChain(rgba8, width, height, 4, 4, isSrgb, isNormalMap, generateMips);
}

bool decodeAstcBlock(const uint8_t blk[16], uint32_t blockX, uint32_t blockY, uint8_t* outRgba) {
    uint32_t mode = readBitsLE(blk, 0, 11);
    uint32_t part = readBitsLE(blk, 11, 2);
    uint32_t cem  = readBitsLE(blk, 13, 4);
    if (mode != kBlockMode4x4_3bit || part != 0u || cem != 8u) return false;
    int v0 = (int)readBitsLE(blk, 17, 8);
    int v1 = (int)readBitsLE(blk, 25, 8);
    int v2 = (int)readBitsLE(blk, 33, 8);
    int v3 = (int)readBitsLE(blk, 41, 8);
    int v4 = (int)readBitsLE(blk, 49, 8);
    int v5 = (int)readBitsLE(blk, 57, 8);
    if ((v1 + v3 + v5) < (v0 + v2 + v4)) return false; // verifies blue-contraction guard!
    int e0[3] = {v0, v2, v4};
    int e1[3] = {v1, v3, v5};
    uint8_t gridW[16];
    for (int i = 0; i < 16; ++i) {
        uint32_t wIdx = 0;
        for (uint32_t b = 0; b < 3; ++b) {
            uint32_t bitPos = 127u - (uint32_t)(i * 3 + (int)b);
            if ((blk[bitPos >> 3] >> (bitPos & 7u)) & 1u) wIdx |= (1u << b);
        }
        gridW[i] = (uint8_t)wIdx;
    }
    const InfillTable& tab = getInfillTable(blockX, blockY);
    for (uint32_t i = 0; i < tab.nPx; ++i) {
        int w = (tab.nPx == 16) ? kW3[gridW[i]] : tab.evalTexelWeightInt(i, gridW);
        for (int c = 0; c < 3; ++c) {
            int p0 = (e0[c] << 8) | e0[c];
            int p1 = (e1[c] << 8) | e1[c];
            int val = (p0 * (64 - w) + p1 * w + 32) >> 6;
            outRgba[i * 4 + c] = (uint8_t)std::clamp(val >> 8, 0, 255);
        }
        outRgba[i * 4 + 3] = 255;
    }
    return true;
}

bool decodeAstc4x4Block(const uint8_t blk[16], uint8_t outRgba[16 * 4]) {
    return decodeAstcBlock(blk, 4, 4, outRgba);
}

double computeAstcPsnr(const uint8_t* origRgba, uint32_t width, uint32_t height, const AstcMipLevel& encoded) {
    double mse = 0.0;
    uint64_t count = 0;
    uint8_t dec[64 * 4];
    for (uint32_t by = 0; by < encoded.blocksY; ++by) {
        for (uint32_t bx = 0; bx < encoded.blocksX; ++bx) {
            if (!decodeAstcBlock(&encoded.data[((size_t)by * encoded.blocksX + bx) * 16u],
                                 encoded.blockX, encoded.blockY, dec)) return -1.0;
            for (uint32_t ty = 0; ty < encoded.blockY; ++ty) {
                uint32_t y = by * encoded.blockY + ty;
                if (y >= height) continue;
                for (uint32_t tx = 0; tx < encoded.blockX; ++tx) {
                    uint32_t x = bx * encoded.blockX + tx;
                    if (x >= width) continue;
                    const uint8_t* o = &origRgba[((size_t)y * width + x) * 4];
                    const uint8_t* d = &dec[(ty * encoded.blockX + tx) * 4];
                    for (int c = 0; c < 3; ++c) {
                        double diff = (double)o[c] - (double)d[c];
                        mse += diff * diff;
                        count++;
                    }
                }
            }
        }
    }
    if (count == 0 || mse <= 1e-12) return 99.0;
    mse /= (double)count;
    return 10.0 * std::log10((255.0 * 255.0) / mse);
}

double computeAstc4x4Psnr(const uint8_t* origRgba, uint32_t width, uint32_t height, const AstcMipLevel& encoded) {
    return computeAstcPsnr(origRgba, width, height, encoded);
}

} // namespace apex
