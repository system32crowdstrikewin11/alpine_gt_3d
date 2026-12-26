#include "Etc2Encoder.h"
#include "../core/ThreadPool.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace apex {

static inline int clampI(int v, int lo, int hi) { return std::clamp(v, lo, hi); }
static inline uint8_t clampU8f(float v) { return (uint8_t)std::clamp((int)std::lround(v), 0, 255); }
static inline uint8_t expand4to8(int v) { return (uint8_t)((v << 4) | v); }
static inline uint8_t expand5to8(int v) { return (uint8_t)((v << 3) | (v >> 2)); }

// Khronos ETC2/ETC1 modifier tables (table_index 0..7, pixel_index 0..3 -> signed delta)
static const int kEtcModTable[8][4] = {
    {  2,   8,  -2,   -8},
    {  5,  17,  -5,  -17},
    {  9,  29,  -9,  -29},
    { 13,  42, -13,  -42},
    { 18,  60, -18,  -60},
    { 24,  80, -24,  -80},
    { 33, 106, -33, -106},
    { 47, 183, -47, -183},
};

// Khronos EAC R11/RG11 modifier tables (table_index 0..15, pixel_index 0..7)
static const int kEacModTable[16][8] = {
    { -3,  -6,  -9, -15,  2,  5,  8, 14},
    { -3,  -7, -10, -13,  2,  6,  9, 12},
    { -2,  -5,  -8, -13,  1,  4,  7, 12},
    { -2,  -4,  -6, -13,  1,  3,  5, 12},
    { -3,  -6,  -8, -12,  2,  5,  7, 11},
    { -3,  -7,  -9, -11,  2,  6,  8, 10},
    { -4,  -7,  -8, -11,  3,  6,  7, 10},
    { -3,  -5,  -8, -11,  2,  4,  7, 10},
    { -2,  -6,  -8, -10,  1,  5,  7,  9},
    { -2,  -5,  -8, -10,  1,  4,  7,  9},
    { -2,  -4,  -8, -10,  1,  3,  7,  9},
    { -2,  -5,  -7, -10,  1,  4,  6,  9},
    { -3,  -4,  -7, -10,  2,  3,  6,  9},
    { -1,  -2,  -3, -10,  0,  1,  2,  9},
    { -4,  -6,  -8,  -9,  3,  5,  7,  8},
    { -3,  -5,  -7,  -9,  2,  4,  6,  8},
};

// Map signed index delta into ETC2 2-bit selector coding:
//  msb=0, lsb=0 -> +small (idx 0), msb=0, lsb=1 -> +large (idx 1)
//  msb=1, lsb=0 -> -small (idx 2), msb=1, lsb=1 -> -large (idx 3)
static std::vector<uint8_t> downsampleRgbaEtc2(const uint8_t* src, uint32_t sw, uint32_t sh,
                                               uint32_t dw, uint32_t dh, bool isSrgb, bool isNormal) {
    std::vector<uint8_t> dst((size_t)dw * dh * 4);
    for (uint32_t y = 0; y < dh; ++y) {
        for (uint32_t x = 0; x < dw; ++x) {
            float acc[4] = {0, 0, 0, 0};
            uint32_t sx0 = std::min(x * 2, sw - 1), sx1 = std::min(sx0 + 1, sw - 1);
            uint32_t sy0 = std::min(y * 2, sh - 1), sy1 = std::min(sy0 + 1, sh - 1);
            const uint32_t xs[2] = {sx0, sx1}, ys[2] = {sy0, sy1};
            for (int j = 0; j < 2; ++j) {
                for (int i = 0; i < 2; ++i) {
                    const uint8_t* p = src + ((size_t)ys[j] * sw + xs[i]) * 4;
                    if (isNormal) {
                        acc[0] += (p[0] / 255.0f) * 2.0f - 1.0f;
                        acc[1] += (p[1] / 255.0f) * 2.0f - 1.0f;
                        acc[2] += (p[2] / 255.0f) * 2.0f - 1.0f;
                        acc[3] += p[3];
                    } else if (isSrgb) {
                        for (int c = 0; c < 3; ++c) acc[c] += std::pow(p[c] / 255.0f, 2.2f);
                        acc[3] += p[3];
                    } else {
                        for (int c = 0; c < 4; ++c) acc[c] += p[c];
                    }
                }
            }
            uint8_t* o = dst.data() + ((size_t)y * dw + x) * 4;
            if (isNormal) {
                float nx = acc[0], ny = acc[1], nz = acc[2];
                float len = std::sqrt(nx * nx + ny * ny + nz * nz);
                if (len < 1e-5f) { nx = 0; ny = 0; nz = 1; } else { nx /= len; ny /= len; nz /= len; }
                o[0] = clampU8f((nx * 0.5f + 0.5f) * 255.0f);
                o[1] = clampU8f((ny * 0.5f + 0.5f) * 255.0f);
                o[2] = clampU8f((nz * 0.5f + 0.5f) * 255.0f);
                o[3] = 255;
            } else if (isSrgb) {
                for (int c = 0; c < 3; ++c) o[c] = clampU8f(std::pow(std::max(acc[c] * 0.25f, 0.0f), 1.0f / 2.2f) * 255.0f);
                o[3] = clampU8f(acc[3] * 0.25f);
            } else {
                for (int c = 0; c < 4; ++c) o[c] = clampU8f(acc[c] * 0.25f);
            }
        }
    }
    return dst;
}

struct SubFit {
    int base[3]{};
    int table = 0;
    int sel[8]{};
    uint32_t err = 0xFFFFFFFFu;
};

static SubFit fitSubblock(const uint8_t sub[8][3], const int base[3]) {
    SubFit best{};
    best.base[0] = base[0]; best.base[1] = base[1]; best.base[2] = base[2];
    for (int t = 0; t < 8; ++t) {
        uint32_t err = 0;
        int curSel[8]{};
        for (int p = 0; p < 8; ++p) {
            uint32_t bestP = 0xFFFFFFFFu;
            int bestS = 0;
            for (int s = 0; s < 4; ++s) {
                int m = kEtcModTable[t][s];
                int dr = clampI(base[0] + m, 0, 255) - (int)sub[p][0];
                int dg = clampI(base[1] + m, 0, 255) - (int)sub[p][1];
                int db = clampI(base[2] + m, 0, 255) - (int)sub[p][2];
                uint32_t e = (uint32_t)(dr * dr + dg * dg + db * db);
                if (e < bestP) { bestP = e; bestS = s; }
            }
            curSel[p] = bestS;
            err += bestP;
            if (err >= best.err) break;
        }
        if (err < best.err) {
            best.err = err;
            best.table = t;
            std::memcpy(best.sel, curSel, sizeof(curSel));
        }
    }
    return best;
}

static void encodeEtc2RgbBlock(const uint8_t px[16][4], uint8_t out[8]) {
    // Khronos ETC2/ETC1 column-major pixel ordering: idx = x*4 + y
    // flip=0: sub0 = x in [0,1], sub1 = x in [2,3]
    // flip=1: sub0 = y in [0,1], sub1 = y in [2,3]
    uint32_t bestTotalErr = 0xFFFFFFFFu;
    int bestDiff = 0, bestFlip = 0;
    int bestQ0[3]{}, bestQ1[3]{};
    SubFit bestF0{}, bestF1{};

    for (int flip = 0; flip < 2; ++flip) {
        uint8_t s0[8][3], s1[8][3];
        int pIdx0[8], pIdx1[8];
        int n0 = 0, n1 = 0;
        float m0[3] = {0,0,0}, m1[3] = {0,0,0};
        for (int x = 0; x < 4; ++x) {
            for (int y = 0; y < 4; ++y) {
                int pi = x * 4 + y; // Khronos block bit order
                const uint8_t* p = px[y * 4 + x];
                bool in0 = (flip == 0) ? (x < 2) : (y < 2);
                if (in0) {
                    s0[n0][0] = p[0]; s0[n0][1] = p[1]; s0[n0][2] = p[2];
                    pIdx0[n0++] = pi;
                    m0[0] += p[0]; m0[1] += p[1]; m0[2] += p[2];
                } else {
                    s1[n1][0] = p[0]; s1[n1][1] = p[1]; s1[n1][2] = p[2];
                    pIdx1[n1++] = pi;
                    m1[0] += p[0]; m1[1] += p[1]; m1[2] += p[2];
                }
            }
        }
        (void)pIdx0; (void)pIdx1;
        m0[0] *= 0.125f; m0[1] *= 0.125f; m0[2] *= 0.125f;
        m1[0] *= 0.125f; m1[1] *= 0.125f; m1[2] *= 0.125f;

        // Candidate 1: Individual mode (4:4:4 per subblock, diff = 0)
        {
            int q0[3], q1[3], b0[3], b1[3];
            for (int c = 0; c < 3; ++c) {
                q0[c] = clampI((int)std::lround(m0[c] / 17.0f), 0, 15);
                q1[c] = clampI((int)std::lround(m1[c] / 17.0f), 0, 15);
                b0[c] = expand4to8(q0[c]);
                b1[c] = expand4to8(q1[c]);
            }
            SubFit f0 = fitSubblock(s0, b0);
            SubFit f1 = fitSubblock(s1, b1);
            if (f0.err + f1.err < bestTotalErr) {
                bestTotalErr = f0.err + f1.err;
                bestDiff = 0; bestFlip = flip;
                std::memcpy(bestQ0, q0, sizeof(q0));
                std::memcpy(bestQ1, q1, sizeof(q1));
                bestF0 = f0; bestF1 = f1;
            }
        }

        // Candidate 2: Differential mode (5:5:5 + signed 3-bit delta [-4..+3], diff = 1)
        // Guarantees result in [0..31] so decoder NEVER accidentally triggers ETC2 T/H/Planar overflow!
        {
            int q0[3], dq[3], b0[3], b1[3];
            for (int c = 0; c < 3; ++c) {
                q0[c] = clampI((int)std::lround(m0[c] * (31.0f / 255.0f)), 0, 31);
                int q1raw = clampI((int)std::lround(m1[c] * (31.0f / 255.0f)), 0, 31);
                dq[c] = clampI(q1raw - q0[c], -4, 3);
                int q1 = clampI(q0[c] + dq[c], 0, 31);
                dq[c] = q1 - q0[c];
                b0[c] = expand5to8(q0[c]);
                b1[c] = expand5to8(q1);
            }
            SubFit f0 = fitSubblock(s0, b0);
            SubFit f1 = fitSubblock(s1, b1);
            if (f0.err + f1.err < bestTotalErr) {
                bestTotalErr = f0.err + f1.err;
                bestDiff = 1; bestFlip = flip;
                std::memcpy(bestQ0, q0, sizeof(q0));
                std::memcpy(bestQ1, dq, sizeof(dq));
                bestF0 = f0; bestF1 = f1;
            }
        }
    }

    // Pack big-endian 64-bit Khronos ETC2 RGB8 block
    if (bestDiff == 0) {
        out[0] = (uint8_t)((bestQ0[0] << 4) | bestQ1[0]);
        out[1] = (uint8_t)((bestQ0[1] << 4) | bestQ1[1]);
        out[2] = (uint8_t)((bestQ0[2] << 4) | bestQ1[2]);
    } else {
        out[0] = (uint8_t)((bestQ0[0] << 3) | (bestQ1[0] & 0x7));
        out[1] = (uint8_t)((bestQ0[1] << 3) | (bestQ1[1] & 0x7));
        out[2] = (uint8_t)((bestQ0[2] << 3) | (bestQ1[2] & 0x7));
    }
    out[3] = (uint8_t)((bestF0.table << 5) | (bestF1.table << 2) | (bestDiff << 1) | bestFlip);

    uint16_t msbBits = 0, lsbBits = 0;
    int n0 = 0, n1 = 0;
    for (int x = 0; x < 4; ++x) {
        for (int y = 0; y < 4; ++y) {
            int pi = x * 4 + y;
            bool in0 = (bestFlip == 0) ? (x < 2) : (y < 2);
            int sel = in0 ? bestF0.sel[n0++] : bestF1.sel[n1++];
            // sel: 0=(0,0), 1=(0,1), 2=(1,0), 3=(1,1)
            if (sel & 1) lsbBits |= (uint16_t)(1u << pi);
            if (sel & 2) msbBits |= (uint16_t)(1u << pi);
        }
    }
    out[4] = (uint8_t)((msbBits >> 8) & 0xFF);
    out[5] = (uint8_t)(msbBits & 0xFF);
    out[6] = (uint8_t)((lsbBits >> 8) & 0xFF);
    out[7] = (uint8_t)(lsbBits & 0xFF);
}

void decodeEtc2RgbBlock(const uint8_t block[8], uint8_t outRgba[16 * 4]) {
    int diff = (block[3] >> 1) & 1;
    int flip = block[3] & 1;
    int t0 = (block[3] >> 5) & 7;
    int t1 = (block[3] >> 2) & 7;
    int b0[3], b1[3];
    if (diff == 0) {
        for (int c = 0; c < 3; ++c) {
            b0[c] = expand4to8((block[c] >> 4) & 0xF);
            b1[c] = expand4to8(block[c] & 0xF);
        }
    } else {
        for (int c = 0; c < 3; ++c) {
            int q0 = (block[c] >> 3) & 0x1F;
            int dq = block[c] & 0x7;
            if (dq >= 4) dq -= 8;
            int q1 = clampI(q0 + dq, 0, 31);
            b0[c] = expand5to8(q0);
            b1[c] = expand5to8(q1);
        }
    }
    uint16_t msbBits = (uint16_t)((block[4] << 8) | block[5]);
    uint16_t lsbBits = (uint16_t)((block[6] << 8) | block[7]);
    for (int x = 0; x < 4; ++x) {
        for (int y = 0; y < 4; ++y) {
            int pi = x * 4 + y;
            bool in0 = (flip == 0) ? (x < 2) : (y < 2);
            int sel = (((msbBits >> pi) & 1) << 1) | ((lsbBits >> pi) & 1);
            int mod = kEtcModTable[in0 ? t0 : t1][sel];
            const int* base = in0 ? b0 : b1;
            uint8_t* o = outRgba + (y * 4 + x) * 4;
            o[0] = (uint8_t)clampI(base[0] + mod, 0, 255);
            o[1] = (uint8_t)clampI(base[1] + mod, 0, 255);
            o[2] = (uint8_t)clampI(base[2] + mod, 0, 255);
            o[3] = 255;
        }
    }
}

static void encodeEacR11Block(const uint8_t vals[16], uint8_t out[8]) {
    // Column-major index ordering matching Khronos EAC spec: pi = x * 4 + y
    int minV = 255, maxV = 0, sum = 0;
    for (int i = 0; i < 16; ++i) {
        minV = std::min(minV, (int)vals[i]);
        maxV = std::max(maxV, (int)vals[i]);
        sum += vals[i];
    }
    int range = maxV - minV;
    int base = clampI((int)std::lround((float)sum / 16.0f), 0, 255);

    if (range == 0) {
        std::memset(out, 0, 8);
        out[0] = (uint8_t)base;
        out[1] = 0x00; // mult=0 (treated as 1/8)
        return;
    }

    int bestErr = std::numeric_limits<int>::max();
    int bestMult = 1, bestTab = 0, bestBase = base;
    int bestIdx[16]{};

    // Fast search across multiplier (1..15) and representative EAC tables
    int estMult = clampI((int)std::lround((float)range / 22.0f), 1, 15);
    int mLo = std::max(1, estMult - 2), mHi = std::min(15, estMult + 3);
    int baseCands[3] = {
        base,
        clampI(base - std::max(1, estMult), 0, 255),
        clampI(base + std::max(1, estMult), 0, 255)
    };
    for (int bc = 0; bc < 3; ++bc) {
        int b11 = baseCands[bc] * 8 + 4;
        for (int mult = mLo; mult <= mHi; ++mult) {
            for (int tab = 0; tab < 16; ++tab) {
                int err = 0;
                int idx[16]{};
                for (int pi = 0; pi < 16; ++pi) {
                    int x = pi / 4, y = pi % 4;
                    int target = vals[y * 4 + x] * 8 + 4;
                    int bestP = std::numeric_limits<int>::max();
                    int bestS = 0;
                    for (int s = 0; s < 8; ++s) {
                        int dec = clampI(b11 + kEacModTable[tab][s] * mult * 8, 0, 2047);
                        int d = dec - target;
                        int e = d * d;
                        if (e < bestP) { bestP = e; bestS = s; }
                    }
                    idx[pi] = bestS;
                    err += bestP;
                    if (err >= bestErr) break;
                }
                if (err < bestErr) {
                    bestErr = err;
                    bestMult = mult;
                    bestTab = tab;
                    bestBase = baseCands[bc];
                    std::memcpy(bestIdx, idx, sizeof(idx));
                }
            }
        }
    }

    out[0] = (uint8_t)bestBase;
    out[1] = (uint8_t)(((bestMult & 0xF) << 4) | (bestTab & 0xF));
    uint64_t bits = 0;
    for (int pi = 0; pi < 16; ++pi) {
        int shift = 45 - pi * 3;
        bits |= (uint64_t)(bestIdx[pi] & 7) << shift;
    }
    for (int b = 0; b < 6; ++b) {
        out[2 + b] = (uint8_t)((bits >> (40 - b * 8)) & 0xFF);
    }
}

void decodeEacR11Block(const uint8_t block[8], uint8_t out16[16]) {
    int base = block[0] * 8 + 4;
    int mult = (block[1] >> 4) & 0xF;
    int tab = block[1] & 0xF;
    uint64_t bits = 0;
    for (int b = 0; b < 6; ++b) bits = (bits << 8) | block[2 + b];
    for (int pi = 0; pi < 16; ++pi) {
        int shift = 45 - pi * 3;
        int sel = (int)((bits >> shift) & 7);
        int mod = kEacModTable[tab][sel];
        int val11 = (mult == 0) ? clampI(base + mod, 0, 2047) : clampI(base + mod * mult * 8, 0, 2047);
        int x = pi / 4, y = pi % 4;
        out16[y * 4 + x] = (uint8_t)clampI(val11 >> 3, 0, 255);
    }
}

void decodeEacRg11Block(const uint8_t block[16], uint8_t outRgba[16 * 4]) {
    uint8_t r[16], g[16];
    decodeEacR11Block(block, r);
    decodeEacR11Block(block + 8, g);
    for (int i = 0; i < 16; ++i) {
        outRgba[i * 4 + 0] = r[i];
        outRgba[i * 4 + 1] = g[i];
        outRgba[i * 4 + 2] = 0;
        outRgba[i * 4 + 3] = 255;
    }
}

std::vector<Etc2MipLevel> encodeEtc2RgbMipChain(const uint8_t* rgba8, uint32_t width, uint32_t height,
                                                bool isSrgb, bool generateMips) {
    std::vector<Etc2MipLevel> chain;
    if (!rgba8 || width == 0 || height == 0) return chain;
    std::vector<uint8_t> cur(rgba8, rgba8 + (size_t)width * height * 4);
    uint32_t cw = width, ch = height;
    for (;;) {
        Etc2MipLevel lv{};
        lv.width = cw;
        lv.height = ch;
        lv.blocksX = (cw + 3u) / 4u;
        lv.blocksY = (ch + 3u) / 4u;
        lv.data.resize((size_t)lv.blocksX * lv.blocksY * 8);

        ThreadPool::global().parallelFor(lv.blocksY, 16, [&](size_t by0, size_t by1) {
            for (size_t by = by0; by < by1; ++by) {
                for (uint32_t bx = 0; bx < lv.blocksX; ++bx) {
                    uint8_t blockPx[16][4];
                    for (uint32_t py = 0; py < 4; ++py) {
                        uint32_t sy = std::min((uint32_t)by * 4 + py, ch - 1);
                        for (uint32_t px = 0; px < 4; ++px) {
                            uint32_t sx = std::min(bx * 4 + px, cw - 1);
                            const uint8_t* s = cur.data() + ((size_t)sy * cw + sx) * 4;
                            std::memcpy(blockPx[py * 4 + px], s, 4);
                        }
                    }
                    encodeEtc2RgbBlock(blockPx, lv.data.data() + ((size_t)by * lv.blocksX + bx) * 8);
                }
            }
        });
        chain.push_back(std::move(lv));
        if (!generateMips || (cw == 1 && ch == 1)) break;
        uint32_t nw = std::max(1u, cw / 2), nh = std::max(1u, ch / 2);
        cur = downsampleRgbaEtc2(cur.data(), cw, ch, nw, nh, isSrgb, false);
        cw = nw; ch = nh;
    }
    return chain;
}

std::vector<Etc2MipLevel> encodeEacRg11MipChain(const uint8_t* rgba8, uint32_t width, uint32_t height,
                                                bool isNormalMap, bool generateMips) {
    std::vector<Etc2MipLevel> chain;
    if (!rgba8 || width == 0 || height == 0) return chain;
    std::vector<uint8_t> cur(rgba8, rgba8 + (size_t)width * height * 4);
    uint32_t cw = width, ch = height;
    for (;;) {
        Etc2MipLevel lv{};
        lv.width = cw;
        lv.height = ch;
        lv.blocksX = (cw + 3u) / 4u;
        lv.blocksY = (ch + 3u) / 4u;
        lv.data.resize((size_t)lv.blocksX * lv.blocksY * 16);

        ThreadPool::global().parallelFor(lv.blocksY, 16, [&](size_t by0, size_t by1) {
            for (size_t by = by0; by < by1; ++by) {
                for (uint32_t bx = 0; bx < lv.blocksX; ++bx) {
                    uint8_t rv[16], gv[16];
                    for (uint32_t py = 0; py < 4; ++py) {
                        uint32_t sy = std::min((uint32_t)by * 4 + py, ch - 1);
                        for (uint32_t px = 0; px < 4; ++px) {
                            uint32_t sx = std::min(bx * 4 + px, cw - 1);
                            const uint8_t* s = cur.data() + ((size_t)sy * cw + sx) * 4;
                            rv[py * 4 + px] = s[0];
                            gv[py * 4 + px] = s[1];
                        }
                    }
                    uint8_t* dst = lv.data.data() + ((size_t)by * lv.blocksX + bx) * 16;
                    encodeEacR11Block(rv, dst);
                    encodeEacR11Block(gv, dst + 8);
                }
            }
        });
        chain.push_back(std::move(lv));
        if (!generateMips || (cw == 1 && ch == 1)) break;
        uint32_t nw = std::max(1u, cw / 2), nh = std::max(1u, ch / 2);
        cur = downsampleRgbaEtc2(cur.data(), cw, ch, nw, nh, false, isNormalMap);
        cw = nw; ch = nh;
    }
    return chain;
}

double computeEtc2RgbPsnr(const uint8_t* origRgba, uint32_t width, uint32_t height, const Etc2MipLevel& encoded) {
    if (!origRgba || width == 0 || height == 0 || encoded.data.empty()) return 0.0;
    double mse = 0.0;
    uint32_t n = 0;
    for (uint32_t by = 0; by < encoded.blocksY; ++by) {
        for (uint32_t bx = 0; bx < encoded.blocksX; ++bx) {
            uint8_t dec[16 * 4];
            decodeEtc2RgbBlock(encoded.data.data() + ((size_t)by * encoded.blocksX + bx) * 8, dec);
            for (uint32_t py = 0; py < 4; ++py) {
                uint32_t y = by * 4 + py;
                if (y >= height) continue;
                for (uint32_t px = 0; px < 4; ++px) {
                    uint32_t x = bx * 4 + px;
                    if (x >= width) continue;
                    const uint8_t* o = origRgba + ((size_t)y * width + x) * 4;
                    const uint8_t* d = dec + (py * 4 + px) * 4;
                    for (int c = 0; c < 3; ++c) {
                        double df = (double)o[c] - (double)d[c];
                        mse += df * df;
                    }
                    n += 3;
                }
            }
        }
    }
    if (n == 0) return 0.0;
    mse /= (double)n;
    return (mse < 1e-9) ? 99.0 : (10.0 * std::log10((255.0 * 255.0) / mse));
}

double computeEacRg11NormalPsnr(const uint8_t* origRgba, uint32_t width, uint32_t height, const Etc2MipLevel& encoded) {
    if (!origRgba || width == 0 || height == 0 || encoded.data.empty()) return 0.0;
    double mse = 0.0;
    uint32_t n = 0;
    for (uint32_t by = 0; by < encoded.blocksY; ++by) {
        for (uint32_t bx = 0; bx < encoded.blocksX; ++bx) {
            uint8_t dec[16 * 4];
            decodeEacRg11Block(encoded.data.data() + ((size_t)by * encoded.blocksX + bx) * 16, dec);
            for (uint32_t py = 0; py < 4; ++py) {
                uint32_t y = by * 4 + py;
                if (y >= height) continue;
                for (uint32_t px = 0; px < 4; ++px) {
                    uint32_t x = bx * 4 + px;
                    if (x >= width) continue;
                    const uint8_t* o = origRgba + ((size_t)y * width + x) * 4;
                    const uint8_t* d = dec + (py * 4 + px) * 4;
                    for (int c = 0; c < 2; ++c) {
                        double df = (double)o[c] - (double)d[c];
                        mse += df * df;
                    }
                    n += 2;
                }
            }
        }
    }
    if (n == 0) return 0.0;
    mse /= (double)n;
    return (mse < 1e-9) ? 99.0 : (10.0 * std::log10((255.0 * 255.0) / mse));
}

} // namespace apex
