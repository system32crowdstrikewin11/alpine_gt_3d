#include "BcnEncoder.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace apex {

static inline uint8_t clampU8(float v) {
    return (uint8_t)std::clamp((int)std::lround(v), 0, 255);
}

static inline uint8_t expand5To8(uint16_t v) { return (uint8_t)((v << 3) | (v >> 2)); }
static inline uint8_t expand6To8(uint16_t v) { return (uint8_t)((v << 2) | (v >> 4)); }

static inline uint16_t packRgb565(float r, float g, float b) {
    uint16_t r5 = (uint16_t)std::clamp((int)std::lround(r * (31.0f / 255.0f)), 0, 31);
    uint16_t g6 = (uint16_t)std::clamp((int)std::lround(g * (63.0f / 255.0f)), 0, 63);
    uint16_t b5 = (uint16_t)std::clamp((int)std::lround(b * (31.0f / 255.0f)), 0, 31);
    return (uint16_t)((r5 << 11) | (g6 << 5) | b5);
}

static inline void unpackRgb565(uint16_t c, float out[3]) {
    out[0] = (float)expand5To8((c >> 11) & 31u);
    out[1] = (float)expand6To8((c >> 5) & 63u);
    out[2] = (float)expand5To8(c & 31u);
}

static std::vector<uint8_t> downsampleRgba(const uint8_t* src, uint32_t sw, uint32_t sh,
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
                o[0] = clampU8((nx * 0.5f + 0.5f) * 255.0f);
                o[1] = clampU8((ny * 0.5f + 0.5f) * 255.0f);
                o[2] = clampU8((nz * 0.5f + 0.5f) * 255.0f);
                o[3] = 255;
            } else if (isSrgb) {
                for (int c = 0; c < 3; ++c) o[c] = clampU8(std::pow(std::max(acc[c] * 0.25f, 0.0f), 1.0f / 2.2f) * 255.0f);
                o[3] = clampU8(acc[3] * 0.25f);
            } else {
                for (int c = 0; c < 4; ++c) o[c] = clampU8(acc[c] * 0.25f);
            }
        }
    }
    return dst;
}

static void encodeBc1Block(const uint8_t px[16][4], uint8_t out[8]) {
    // 1) Mean & covariance principal axis (power iteration)
    float mean[3] = {0, 0, 0};
    for (int i = 0; i < 16; ++i) {
        mean[0] += px[i][0]; mean[1] += px[i][1]; mean[2] += px[i][2];
    }
    mean[0] *= 1.0f / 16.0f; mean[1] *= 1.0f / 16.0f; mean[2] *= 1.0f / 16.0f;

    float cov[6] = {0, 0, 0, 0, 0, 0}; // xx, xy, xz, yy, yz, zz
    for (int i = 0; i < 16; ++i) {
        float dr = px[i][0] - mean[0], dg = px[i][1] - mean[1], db = px[i][2] - mean[2];
        cov[0] += dr * dr; cov[1] += dr * dg; cov[2] += dr * db;
        cov[3] += dg * dg; cov[4] += dg * db; cov[5] += db * db;
    }
    float axis[3] = {1.0f, 1.0f, 1.0f};
    for (int it = 0; it < 6; ++it) {
        float nr = cov[0] * axis[0] + cov[1] * axis[1] + cov[2] * axis[2];
        float ng = cov[1] * axis[0] + cov[3] * axis[1] + cov[4] * axis[2];
        float nb = cov[2] * axis[0] + cov[4] * axis[1] + cov[5] * axis[2];
        float len = std::sqrt(nr * nr + ng * ng + nb * nb);
        if (len < 1e-6f) break;
        axis[0] = nr / len; axis[1] = ng / len; axis[2] = nb / len;
    }

    float minP = 1e9f, maxP = -1e9f;
    float e0[3] = {mean[0], mean[1], mean[2]}, e1[3] = {mean[0], mean[1], mean[2]};
    for (int i = 0; i < 16; ++i) {
        float d = (px[i][0] - mean[0]) * axis[0] + (px[i][1] - mean[1]) * axis[1] + (px[i][2] - mean[2]) * axis[2];
        if (d < minP) { minP = d; e1[0] = px[i][0]; e1[1] = px[i][1]; e1[2] = px[i][2]; }
        if (d > maxP) { maxP = d; e0[0] = px[i][0]; e0[1] = px[i][1]; e0[2] = px[i][2]; }
    }

    // 2) 2-pass least-squares endpoint refinement using 4-color palette weights [1, 0, 2/3, 1/3]
    static const float kW[4] = {1.0f, 0.0f, 2.0f / 3.0f, 1.0f / 3.0f};
    uint16_t c0 = packRgb565(e0[0], e0[1], e0[2]);
    uint16_t c1 = packRgb565(e1[0], e1[1], e1[2]);
    uint32_t indices = 0;

    for (int pass = 0; pass < 3; ++pass) {
        if (c0 < c1) std::swap(c0, c1);
        float p0[3], p1[3], pal[4][3];
        unpackRgb565(c0, p0);
        unpackRgb565(c1, p1);
        for (int c = 0; c < 3; ++c) {
            pal[0][c] = p0[c];
            pal[1][c] = p1[c];
            pal[2][c] = (2.0f * p0[c] + p1[c]) / 3.0f;
            pal[3][c] = (p0[c] + 2.0f * p1[c]) / 3.0f;
        }
        indices = 0;
        if (c0 == c1) break; // constant block -> index 0 everywhere avoids 3-color mode black!

        float atA = 0, atB = 0, btB = 0;
        float atX[3] = {0, 0, 0}, btX[3] = {0, 0, 0};
        for (int i = 0; i < 16; ++i) {
            float bestD = 1e18f;
            uint32_t bestK = 0;
            for (uint32_t k = 0; k < 4; ++k) {
                float dr = px[i][0] - pal[k][0];
                float dg = px[i][1] - pal[k][1];
                float db = px[i][2] - pal[k][2];
                float d = dr * dr + dg * dg + db * db;
                if (d < bestD) { bestD = d; bestK = k; }
            }
            indices |= (bestK << (2 * i));
            float a = kW[bestK], b = 1.0f - a;
            atA += a * a; atB += a * b; btB += b * b;
            for (int c = 0; c < 3; ++c) {
                atX[c] += a * px[i][c];
                btX[c] += b * px[i][c];
            }
        }
        if (pass < 2) {
            float det = atA * btB - atB * atB;
            if (std::fabs(det) > 1e-4f) {
                float invDet = 1.0f / det;
                float n0[3], n1[3];
                for (int c = 0; c < 3; ++c) {
                    n0[c] = std::clamp((btB * atX[c] - atB * btX[c]) * invDet, 0.0f, 255.0f);
                    n1[c] = std::clamp((-atB * atX[c] + atA * btX[c]) * invDet, 0.0f, 255.0f);
                }
                c0 = packRgb565(n0[0], n0[1], n0[2]);
                c1 = packRgb565(n1[0], n1[1], n1[2]);
            }
        }
    }
    if (c0 < c1) {
        std::swap(c0, c1);
        // Flip 0<->1 and 2<->3 in packed 2-bit indices
        uint32_t flipped = 0;
        for (int i = 0; i < 16; ++i) {
            uint32_t k = (indices >> (2 * i)) & 3u;
            flipped |= ((k ^ 1u) << (2 * i));
        }
        indices = flipped;
    }
    if (c0 == c1) indices = 0;

    out[0] = (uint8_t)(c0 & 0xFF); out[1] = (uint8_t)(c0 >> 8);
    out[2] = (uint8_t)(c1 & 0xFF); out[3] = (uint8_t)(c1 >> 8);
    out[4] = (uint8_t)(indices & 0xFF);
    out[5] = (uint8_t)((indices >> 8) & 0xFF);
    out[6] = (uint8_t)((indices >> 16) & 0xFF);
    out[7] = (uint8_t)((indices >> 24) & 0xFF);
}

static void encodeBc4ChannelBlock(const uint8_t vals[16], uint8_t out[8]) {
    uint8_t mn = 255, mx = 0;
    for (int i = 0; i < 16; ++i) { mn = std::min(mn, vals[i]); mx = std::max(mx, vals[i]); }
    out[0] = mx;
    out[1] = mn;
    if (mx == mn) {
        std::memset(out + 2, 0, 6);
        return;
    }
    uint8_t pal[8];
    pal[0] = mx; pal[1] = mn;
    for (int k = 2; k < 8; ++k) {
        pal[k] = (uint8_t)(((8 - k) * (int)mx + (k - 1) * (int)mn + 3) / 7);
    }
    uint64_t bits = 0;
    for (int i = 0; i < 16; ++i) {
        int bestD = 9999;
        uint64_t bestK = 0;
        for (uint64_t k = 0; k < 8; ++k) {
            int d = std::abs((int)vals[i] - (int)pal[k]);
            if (d < bestD) { bestD = d; bestK = k; }
        }
        bits |= (bestK << (3 * i));
    }
    for (int b = 0; b < 6; ++b) out[2 + b] = (uint8_t)((bits >> (8 * b)) & 0xFF);
}

static void gatherBlock4x4(const uint8_t* rgba, uint32_t w, uint32_t h, uint32_t bx, uint32_t by, uint8_t out[16][4]) {
    for (uint32_t y = 0; y < 4; ++y) {
        uint32_t sy = std::min(by * 4 + y, h - 1);
        for (uint32_t x = 0; x < 4; ++x) {
            uint32_t sx = std::min(bx * 4 + x, w - 1);
            const uint8_t* p = rgba + ((size_t)sy * w + sx) * 4;
            uint32_t k = y * 4 + x;
            out[k][0] = p[0]; out[k][1] = p[1]; out[k][2] = p[2]; out[k][3] = p[3];
        }
    }
}

std::vector<BcnMipLevel> encodeBc1MipChain(const uint8_t* rgba8, uint32_t width, uint32_t height,
                                           bool isSrgb, bool generateMips) {
    std::vector<BcnMipLevel> chain;
    if (!rgba8 || width == 0 || height == 0) return chain;
    std::vector<uint8_t> cur(rgba8, rgba8 + (size_t)width * height * 4);
    uint32_t w = width, h = height;
    for (;;) {
        BcnMipLevel lv;
        lv.width = w; lv.height = h;
        lv.blocksX = (w + 3u) / 4u;
        lv.blocksY = (h + 3u) / 4u;
        lv.data.resize((size_t)lv.blocksX * lv.blocksY * 8);
        uint8_t px[16][4];
        for (uint32_t by = 0; by < lv.blocksY; ++by) {
            for (uint32_t bx = 0; bx < lv.blocksX; ++bx) {
                gatherBlock4x4(cur.data(), w, h, bx, by, px);
                encodeBc1Block(px, lv.data.data() + ((size_t)by * lv.blocksX + bx) * 8);
            }
        }
        chain.push_back(std::move(lv));
        if (!generateMips || (w == 1 && h == 1)) break;
        uint32_t nw = std::max(1u, w / 2u), nh = std::max(1u, h / 2u);
        cur = downsampleRgba(cur.data(), w, h, nw, nh, isSrgb, false);
        w = nw; h = nh;
    }
    return chain;
}

std::vector<BcnMipLevel> encodeBc3MipChain(const uint8_t* rgba8, uint32_t width, uint32_t height,
                                           bool isSrgb, bool generateMips) {
    std::vector<BcnMipLevel> chain;
    if (!rgba8 || width == 0 || height == 0) return chain;
    std::vector<uint8_t> cur(rgba8, rgba8 + (size_t)width * height * 4);
    uint32_t w = width, h = height;
    for (;;) {
        BcnMipLevel lv;
        lv.width = w; lv.height = h;
        lv.blocksX = (w + 3u) / 4u;
        lv.blocksY = (h + 3u) / 4u;
        lv.data.resize((size_t)lv.blocksX * lv.blocksY * 16);
        uint8_t px[16][4], aVals[16];
        for (uint32_t by = 0; by < lv.blocksY; ++by) {
            for (uint32_t bx = 0; bx < lv.blocksX; ++bx) {
                gatherBlock4x4(cur.data(), w, h, bx, by, px);
                for (int i = 0; i < 16; ++i) aVals[i] = px[i][3];
                uint8_t* dst = lv.data.data() + ((size_t)by * lv.blocksX + bx) * 16;
                encodeBc4ChannelBlock(aVals, dst);
                encodeBc1Block(px, dst + 8);
            }
        }
        chain.push_back(std::move(lv));
        if (!generateMips || (w == 1 && h == 1)) break;
        uint32_t nw = std::max(1u, w / 2u), nh = std::max(1u, h / 2u);
        cur = downsampleRgba(cur.data(), w, h, nw, nh, isSrgb, false);
        w = nw; h = nh;
    }
    return chain;
}

std::vector<BcnMipLevel> encodeBc5MipChain(const uint8_t* rgba8, uint32_t width, uint32_t height,
                                           bool isNormalMap, bool generateMips) {
    std::vector<BcnMipLevel> chain;
    if (!rgba8 || width == 0 || height == 0) return chain;
    std::vector<uint8_t> cur(rgba8, rgba8 + (size_t)width * height * 4);
    uint32_t w = width, h = height;
    for (;;) {
        BcnMipLevel lv;
        lv.width = w; lv.height = h;
        lv.blocksX = (w + 3u) / 4u;
        lv.blocksY = (h + 3u) / 4u;
        lv.data.resize((size_t)lv.blocksX * lv.blocksY * 16);
        uint8_t px[16][4], rx[16], gy[16];
        for (uint32_t by = 0; by < lv.blocksY; ++by) {
            for (uint32_t bx = 0; bx < lv.blocksX; ++bx) {
                gatherBlock4x4(cur.data(), w, h, bx, by, px);
                for (int i = 0; i < 16; ++i) { rx[i] = px[i][0]; gy[i] = px[i][1]; }
                uint8_t* dst = lv.data.data() + ((size_t)by * lv.blocksX + bx) * 16;
                encodeBc4ChannelBlock(rx, dst);
                encodeBc4ChannelBlock(gy, dst + 8);
            }
        }
        chain.push_back(std::move(lv));
        if (!generateMips || (w == 1 && h == 1)) break;
        uint32_t nw = std::max(1u, w / 2u), nh = std::max(1u, h / 2u);
        cur = downsampleRgba(cur.data(), w, h, nw, nh, false, isNormalMap);
        w = nw; h = nh;
    }
    return chain;
}

void decodeBc1Block(const uint8_t block[8], uint8_t outRgba[16 * 4]) {
    uint16_t c0 = (uint16_t)block[0] | ((uint16_t)block[1] << 8);
    uint16_t c1 = (uint16_t)block[2] | ((uint16_t)block[3] << 8);
    uint32_t bits = (uint32_t)block[4] | ((uint32_t)block[5] << 8) | ((uint32_t)block[6] << 16) | ((uint32_t)block[7] << 24);
    float p0[3], p1[3];
    unpackRgb565(c0, p0);
    unpackRgb565(c1, p1);
    uint8_t pal[4][4];
    for (int c = 0; c < 3; ++c) {
        pal[0][c] = clampU8(p0[c]);
        pal[1][c] = clampU8(p1[c]);
        if (c0 > c1) {
            pal[2][c] = (uint8_t)((2 * (int)pal[0][c] + (int)pal[1][c]) / 3);
            pal[3][c] = (uint8_t)(((int)pal[0][c] + 2 * (int)pal[1][c]) / 3);
        } else {
            pal[2][c] = (uint8_t)(((int)pal[0][c] + (int)pal[1][c]) / 2);
            pal[3][c] = 0;
        }
    }
    for (int k = 0; k < 4; ++k) pal[k][3] = 255;
    for (int i = 0; i < 16; ++i) {
        uint32_t k = (bits >> (2 * i)) & 3u;
        outRgba[i * 4 + 0] = pal[k][0];
        outRgba[i * 4 + 1] = pal[k][1];
        outRgba[i * 4 + 2] = pal[k][2];
        outRgba[i * 4 + 3] = 255;
    }
}

static void decodeBc4Block(const uint8_t block[8], uint8_t outVals[16]) {
    uint8_t e0 = block[0], e1 = block[1];
    uint8_t pal[8];
    pal[0] = e0; pal[1] = e1;
    if (e0 > e1) {
        for (int k = 2; k < 8; ++k) pal[k] = (uint8_t)(((8 - k) * (int)e0 + (k - 1) * (int)e1 + 3) / 7);
    } else {
        for (int k = 2; k < 6; ++k) pal[k] = (uint8_t)(((6 - k) * (int)e0 + (k - 1) * (int)e1 + 2) / 5);
        pal[6] = 0; pal[7] = 255;
    }
    uint64_t bits = 0;
    for (int b = 0; b < 6; ++b) bits |= ((uint64_t)block[2 + b]) << (8 * b);
    for (int i = 0; i < 16; ++i) outVals[i] = pal[(bits >> (3 * i)) & 7u];
}

void decodeBc5Block(const uint8_t block[16], uint8_t outRgba[16 * 4]) {
    uint8_t rx[16], gy[16];
    decodeBc4Block(block, rx);
    decodeBc4Block(block + 8, gy);
    for (int i = 0; i < 16; ++i) {
        float nx = (rx[i] / 255.0f) * 2.0f - 1.0f;
        float ny = (gy[i] / 255.0f) * 2.0f - 1.0f;
        float nz = std::sqrt(std::max(1.0f - nx * nx - ny * ny, 0.0f));
        outRgba[i * 4 + 0] = rx[i];
        outRgba[i * 4 + 1] = gy[i];
        outRgba[i * 4 + 2] = clampU8((nz * 0.5f + 0.5f) * 255.0f);
        outRgba[i * 4 + 3] = 255;
    }
}

double computeBc1Psnr(const uint8_t* origRgba, uint32_t width, uint32_t height, const BcnMipLevel& encoded) {
    double mse = 0.0;
    uint64_t cnt = 0;
    uint8_t dec[16 * 4];
    for (uint32_t by = 0; by < encoded.blocksY; ++by) {
        for (uint32_t bx = 0; bx < encoded.blocksX; ++bx) {
            decodeBc1Block(encoded.data.data() + ((size_t)by * encoded.blocksX + bx) * 8, dec);
            for (uint32_t y = 0; y < 4; ++y) {
                uint32_t sy = by * 4 + y; if (sy >= height) continue;
                for (uint32_t x = 0; x < 4; ++x) {
                    uint32_t sx = bx * 4 + x; if (sx >= width) continue;
                    const uint8_t* a = origRgba + ((size_t)sy * width + sx) * 4;
                    const uint8_t* b = dec + (y * 4 + x) * 4;
                    for (int c = 0; c < 3; ++c) {
                        double d = (double)a[c] - (double)b[c];
                        mse += d * d;
                        cnt++;
                    }
                }
            }
        }
    }
    mse /= std::max<uint64_t>(cnt, 1);
    return (mse < 1e-9) ? 99.0 : (10.0 * std::log10((255.0 * 255.0) / mse));
}

double computeBc5NormalPsnr(const uint8_t* origRgba, uint32_t width, uint32_t height, const BcnMipLevel& encoded) {
    double mse = 0.0;
    uint64_t cnt = 0;
    uint8_t dec[16 * 4];
    for (uint32_t by = 0; by < encoded.blocksY; ++by) {
        for (uint32_t bx = 0; bx < encoded.blocksX; ++bx) {
            decodeBc5Block(encoded.data.data() + ((size_t)by * encoded.blocksX + bx) * 16, dec);
            for (uint32_t y = 0; y < 4; ++y) {
                uint32_t sy = by * 4 + y; if (sy >= height) continue;
                for (uint32_t x = 0; x < 4; ++x) {
                    uint32_t sx = bx * 4 + x; if (sx >= width) continue;
                    const uint8_t* a = origRgba + ((size_t)sy * width + sx) * 4;
                    const uint8_t* b = dec + (y * 4 + x) * 4;
                    for (int c = 0; c < 2; ++c) {
                        double d = (double)a[c] - (double)b[c];
                        mse += d * d;
                        cnt++;
                    }
                }
            }
        }
    }
    mse /= std::max<uint64_t>(cnt, 1);
    return (mse < 1e-9) ? 99.0 : (10.0 * std::log10((255.0 * 255.0) / mse));
}

} // namespace apex
