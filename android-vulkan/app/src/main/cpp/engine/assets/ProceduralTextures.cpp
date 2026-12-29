#include "ProceduralTextures.h"
#include "../core/ThreadPool.h"
#include "../platform/Platform.h"
#include "../scene/Track.h"
#include <vector>
#include <cmath>
#include <algorithm>
#include <cstring>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "../../third_party/stb_image.h"
#pragma GCC diagnostic pop

namespace apex {

static bool loadRealTextureAsset(const PlatformIO* io, const char* fileName,
                                 std::vector<uint8_t>& outRgba, uint32_t& outW, uint32_t& outH) {
    if (!io || !fileName) return false;
    std::vector<uint8_t> bytes;
    std::string p1 = std::string("textures/") + fileName;
    std::string p2 = std::string("src/main/assets/textures/") + fileName;
    if (!io->readBinaryAsset(p1, bytes) && !io->readBinaryAsset(p2, bytes)) return false;
    if (bytes.empty()) return false;
    int w = 0, h = 0, ch = 0;
    stbi_uc* raw = stbi_load_from_memory(bytes.data(), (int)bytes.size(), &w, &h, &ch, 4);
    if (!raw || w <= 0 || h <= 0) return false;
    outW = (uint32_t)w;
    outH = (uint32_t)h;
    outRgba.assign(raw, raw + (size_t)w * (size_t)h * 4);
    stbi_image_free(raw);
    return true;
}

static std::vector<uint8_t> tile2x2(const std::vector<uint8_t>& src, uint32_t sw, uint32_t sh,
                                    uint32_t outS, bool isNormal) {
    std::vector<uint8_t> dst((size_t)outS * outS * 4, 255);
    ThreadPool::global().parallelFor(outS, 64, [&](size_t y0, size_t y1) {
        for (size_t y = y0; y < y1; ++y) {
            uint32_t sy0 = (uint32_t)(((y * 2) % outS) * sh / outS);
            uint32_t sy1 = (sy0 + 1) % sh;
            for (uint32_t x = 0; x < outS; ++x) {
                uint32_t sx0 = (uint32_t)(((x * 2) % outS) * sw / outS);
                uint32_t sx1 = (sx0 + 1) % sw;
                const uint8_t* p00 = &src[((size_t)sy0 * sw + sx0) * 4];
                const uint8_t* p10 = &src[((size_t)sy0 * sw + sx1) * 4];
                const uint8_t* p01 = &src[((size_t)sy1 * sw + sx0) * 4];
                const uint8_t* p11 = &src[((size_t)sy1 * sw + sx1) * 4];
                uint8_t* o = &dst[(y * outS + x) * 4];
                if (isNormal) {
                    float nx = 0, ny = 0, nz = 0;
                    for (const uint8_t* p : {p00, p10, p01, p11}) {
                        nx += (p[0] / 255.0f) * 2.0f - 1.0f;
                        ny += (p[1] / 255.0f) * 2.0f - 1.0f;
                        nz += (p[2] / 255.0f) * 2.0f - 1.0f;
                    }
                    Vec3 n = Vec3{nx, ny, nz}.normalized();
                    o[0] = (uint8_t)std::clamp((int)std::lround((n.x * 0.5f + 0.5f) * 255.0f), 0, 255);
                    o[1] = (uint8_t)std::clamp((int)std::lround((n.y * 0.5f + 0.5f) * 255.0f), 0, 255);
                    o[2] = (uint8_t)std::clamp((int)std::lround((n.z * 0.5f + 0.5f) * 255.0f), 0, 255);
                } else {
                    for (int c = 0; c < 3; ++c) {
                        o[c] = (uint8_t)((p00[c] + p10[c] + p01[c] + p11[c] + 2) >> 2);
                    }
                }
                o[3] = 255;
            }
        }
    });
    return dst;
}

static void compositeTougeRoadOverlay(std::vector<uint8_t>& alb, std::vector<uint8_t>* rghOpt, uint32_t S) {
    const float centers[4] = {0.20f, 0.39f, 0.61f, 0.80f};
    ThreadPool::global().parallelFor(S, 64, [&](size_t y0, size_t y1) {
        for (size_t y = y0; y < y1; ++y) {
            float v = (float)y / (float)S;
            for (uint32_t x = 0; x < S; ++x) {
                float u = (float)x / (float)S;
                size_t idx = (y * S + x) * 4;
                float R = (float)alb[idx + 0] * 0.86f;
                float G = (float)alb[idx + 1] * 0.86f;
                float B = (float)alb[idx + 2] * 0.88f;
                float rv = rghOpt ? (float)(*rghOpt)[idx] : 205.0f;

                float tireWear = 0.0f;
                for (float lc : centers) {
                    float dl = std::fabs(u - (lc - 0.042f));
                    float dr = std::fabs(u - (lc + 0.042f));
                    tireWear = std::max({tireWear, std::exp(-dl * dl * 2500.0f), std::exp(-dr * dr * 2500.0f)});
                }
                R *= (1.0f - tireWear * 0.28f);
                G *= (1.0f - tireWear * 0.28f);
                B *= (1.0f - tireWear * 0.27f);
                rv = clampf(rv - tireWear * 64.0f, 68.0f, 248.0f);

                bool outerBand = (u < 0.095f && u > 0.015f) || (u > 0.905f && u < 0.985f);
                float diagPhase = (u < 0.5f) ? fractf(v * 16.0f + u * 8.0f) : fractf(v * 16.0f - u * 8.0f);
                bool hatchStripe = outerBand && (diagPhase < 0.42f);
                bool whiteLine = (std::fabs(u - 0.105f) < 0.0075f) || (std::fabs(u - 0.895f) < 0.0075f);
                bool laneDash  = (fractf(v * 3.0f) < 0.36f) &&
                                 ((std::fabs(u - 0.305f) < 0.0056f) || (std::fabs(u - 0.695f) < 0.0056f));
                bool centerAmb = (std::fabs(u - 0.487f) < 0.0062f) || (std::fabs(u - 0.513f) < 0.0062f);

                float chip = clampf(0.76f + ((R + G + B) / (3.0f * 255.0f)) * 0.55f, 0.72f, 0.94f);
                if (whiteLine || laneDash || hatchStripe) {
                    float w = (hatchStripe ? 0.78f : 0.88f) * chip;
                    R = lerpf(R, 236.0f, w); G = lerpf(G, 238.0f, w); B = lerpf(B, 242.0f, w);
                    rv = lerpf(rv, 132.0f, w);
                } else if (centerAmb) {
                    float w = 0.90f * chip;
                    R = lerpf(R, 242.0f, w); G = lerpf(G, 176.0f, w); B = lerpf(B, 30.0f, w);
                    rv = lerpf(rv, 128.0f, w);
                }
                alb[idx + 0] = (uint8_t)std::clamp((int)std::lround(R), 0, 255);
                alb[idx + 1] = (uint8_t)std::clamp((int)std::lround(G), 0, 255);
                alb[idx + 2] = (uint8_t)std::clamp((int)std::lround(B), 0, 255);
                alb[idx + 3] = 255;
                if (rghOpt) {
                    uint8_t u8r = (uint8_t)std::clamp((int)std::lround(rv), 0, 255);
                    (*rghOpt)[idx + 0] = (*rghOpt)[idx + 1] = (*rghOpt)[idx + 2] = u8r;
                    (*rghOpt)[idx + 3] = 255;
                }
            }
        }
    });
}


static uint8_t toU8f(float v) {
    return (uint8_t)std::clamp((int)std::round(v), 0, 255);
}

static uint8_t toU8(float v) {
    return (uint8_t)std::clamp((int)(v * 255.0f + 0.5f), 0, 255);
}

static std::vector<uint8_t> heightToSobelNormal(const std::vector<float>& h, uint32_t w, uint32_t hh, float strength) {
    std::vector<uint8_t> out(w * hh * 4);
    auto sample = [&](int x, int y) {
        x = ((x % (int)w) + (int)w) % (int)w;
        y = ((y % (int)hh) + (int)hh) % (int)hh;
        return h[y * w + x];
    };
    ThreadPool::global().parallelFor(hh, 64, [&](size_t y0, size_t y1) {
        for (size_t y = y0; y < y1; ++y) {
            for (uint32_t x = 0; x < w; ++x) {
                float gx = (sample((int)x+1,(int)y-1) + 2.0f*sample((int)x+1,(int)y) + sample((int)x+1,(int)y+1))
                         - (sample((int)x-1,(int)y-1) + 2.0f*sample((int)x-1,(int)y) + sample((int)x-1,(int)y+1));
                float gy = (sample((int)x-1,(int)y+1) + 2.0f*sample((int)x,(int)y+1) + sample((int)x+1,(int)y+1))
                         - (sample((int)x-1,(int)y-1) + 2.0f*sample((int)x,(int)y-1) + sample((int)x+1,(int)y-1));
                Vec3 n = Vec3{-gx * strength, -gy * strength, 1.0f}.normalized();
                size_t o = (y * w + x) * 4;
                out[o+0] = toU8(n.x * 0.5f + 0.5f);
                out[o+1] = toU8(n.y * 0.5f + 0.5f);
                out[o+2] = toU8(n.z * 0.5f + 0.5f);
                out[o+3] = 255;
            }
        }
    });
    return out;
}

static GpuImage uploadGray(VkContext& vk, const std::vector<float>& g, uint32_t w, uint32_t h, int astcBlockSize = 6) {
    std::vector<uint8_t> px(w * h * 4);
    for (size_t i = 0; i < g.size(); ++i) {
        uint8_t v = toU8(g[i]);
        px[i*4+0] = px[i*4+1] = px[i*4+2] = v; px[i*4+3] = 255;
    }
    return vk.uploadTextureAutoCompressed(px.data(), w, h, false, false, true, astcBlockSize);
}

// Compact crisp 5x7 ASCII font bitmap (chars 32..95)
static const uint8_t kFont5x7[64][7] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, {0x04,0x04,0x04,0x04,0x04,0x00,0x04},
    {0x0A,0x0A,0x00,0x00,0x00,0x00,0x00}, {0x0A,0x1F,0x0A,0x0A,0x1F,0x0A,0x00},
    {0x04,0x0F,0x14,0x0E,0x05,0x1E,0x04}, {0x19,0x19,0x02,0x04,0x08,0x13,0x13},
    {0x08,0x14,0x14,0x08,0x15,0x12,0x0D}, {0x04,0x04,0x00,0x00,0x00,0x00,0x00},
    {0x02,0x04,0x08,0x08,0x08,0x04,0x02}, {0x08,0x04,0x02,0x02,0x02,0x04,0x08},
    {0x00,0x0A,0x04,0x1F,0x04,0x0A,0x00}, {0x00,0x04,0x04,0x1F,0x04,0x04,0x00},
    {0x00,0x00,0x00,0x00,0x04,0x04,0x08}, {0x00,0x00,0x00,0x1F,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x06,0x06}, {0x01,0x01,0x02,0x04,0x08,0x10,0x10},
    {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E},
    {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}, {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E},
    {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E},
    {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, {0x1F,0x01,0x02,0x04,0x08,0x08,0x08},
    {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C},
    {0x00,0x06,0x06,0x00,0x06,0x06,0x00}, {0x00,0x06,0x06,0x00,0x06,0x04,0x08},
    {0x02,0x04,0x08,0x10,0x08,0x04,0x02}, {0x00,0x00,0x1F,0x00,0x1F,0x00,0x00},
    {0x08,0x04,0x02,0x01,0x02,0x04,0x08}, {0x0E,0x11,0x01,0x02,0x04,0x00,0x04},
    {0x0E,0x11,0x17,0x15,0x17,0x10,0x0E}, {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11},
    {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}, {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E},
    {0x1E,0x11,0x11,0x11,0x11,0x11,0x1E}, {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F},
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}, {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F},
    {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}, {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E},
    {0x07,0x02,0x02,0x02,0x02,0x12,0x0C}, {0x11,0x12,0x14,0x18,0x14,0x12,0x11},
    {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}, {0x11,0x1B,0x15,0x15,0x11,0x11,0x11},
    {0x11,0x19,0x15,0x13,0x11,0x11,0x11}, {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E},
    {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}, {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D},
    {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}, {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E},
    {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}, {0x11,0x11,0x11,0x11,0x11,0x11,0x0E},
    {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}, {0x11,0x11,0x11,0x15,0x15,0x1B,0x11},
    {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}, {0x11,0x11,0x0A,0x04,0x04,0x04,0x04},
    {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}, {0x0E,0x08,0x08,0x08,0x08,0x08,0x0E},
    {0x10,0x10,0x08,0x04,0x02,0x01,0x01}, {0x0E,0x02,0x02,0x02,0x02,0x02,0x0E},
    {0x04,0x0A,0x11,0x00,0x00,0x00,0x00}, {0x00,0x00,0x00,0x00,0x00,0x00,0x1F},
};

static GpuImage buildFontAtlas(VkContext& vk) {
    const uint32_t CW = 32, CH = 48, COLS = 16, ROWS = 4;
    const uint32_t W = CW * COLS, H = CH * ROWS;
    std::vector<float> buf(W * H, 0.0f);
    for (int ch = 0; ch < 64; ++ch) {
        uint32_t gx = (ch % COLS) * CW;
        uint32_t gy = (ch / COLS) * CH;
        for (uint32_t py = 0; py < 42; ++py) {
            float fy = ((float)py + 0.5f) / 6.0f - 0.5f;
            int iy0 = std::clamp((int)std::floor(fy), 0, 6);
            int iy1 = std::min(iy0 + 1, 6);
            float ty = clampf(fy - iy0, 0.0f, 1.0f);
            for (uint32_t px_ = 0; px_ < 30; ++px_) {
                float fx = ((float)px_ + 0.5f) / 6.0f - 0.5f;
                int ix0 = std::clamp((int)std::floor(fx), 0, 4);
                int ix1 = std::min(ix0 + 1, 4);
                float tx = clampf(fx - ix0, 0.0f, 1.0f);
                auto bit = [&](int ix, int iy) { return (kFont5x7[ch][iy] & (1 << (4 - ix))) ? 1.0f : 0.0f; };
                float b00 = bit(ix0, iy0), b10 = bit(ix1, iy0), b01 = bit(ix0, iy1), b11 = bit(ix1, iy1);
                float v = lerpf(lerpf(b00, b10, tx), lerpf(b01, b11, tx), ty);
                v = smoothstep(0.30f, 0.56f, v);
                buf[(gy + py + 2) * W + (gx + px_)] = v;
            }
        }
    }
    std::vector<uint8_t> out(W * H * 4);
    for (size_t i = 0; i < buf.size(); ++i) {
        uint8_t v = toU8(buf[i]);
        out[i*4+0] = out[i*4+1] = out[i*4+2] = v; out[i*4+3] = 255;
    }
    return vk.uploadTextureRGBA8(out.data(), W, H, false, false);
}

// Seamless periodic integer hash matching WebGL2 pFbm (alpine_gt_3d_v2.html:2753-2785)
static float pHash(int ix, int iy, int p, int seed) {
    int x = ((ix % p) + p) % p;
    int y = ((iy % p) + p) % p;
    uint32_t n = (uint32_t)(x * 374761393 + y * 668265263 + seed * 1442695041);
    n = (n ^ (n >> 13)) * 1274126177u;
    n = (n ^ (n >> 16));
    return (float)n / 4294967295.0f;
}

static float pNoise(float u, float v, int p, int seed) {
    float x = u * p, y = v * p;
    int ix = (int)std::floor(x), iy = (int)std::floor(y);
    float fx = x - ix, fy = y - iy;
    float sx = fx * fx * (3.0f - 2.0f * fx), sy = fy * fy * (3.0f - 2.0f * fy);
    float a = pHash(ix, iy, p, seed), b = pHash(ix + 1, iy, p, seed);
    float c = pHash(ix, iy + 1, p, seed), d = pHash(ix + 1, iy + 1, p, seed);
    return lerpf(lerpf(a, b, sx), lerpf(c, d, sx), sy);
}

static float pFbm(float u, float v, int baseP, int seed) {
    return pNoise(u, v, baseP, seed) * 0.52f
         + pNoise(u, v, baseP * 2, seed + 17) * 0.28f
         + pNoise(u, v, baseP * 4, seed + 41) * 0.14f
         + pNoise(u, v, baseP * 8, seed + 73) * 0.06f;
}

void TextureSet::destroy(VkContext& vk) {
    vk.destroyImage(roadAlb); vk.destroyImage(roadNrm); vk.destroyImage(roadRgh);
    vk.destroyImage(concrete); vk.destroyImage(concreteNrm); vk.destroyImage(concreteRgh);
    vk.destroyImage(guardrail); vk.destroyImage(guardrailRgh);
    vk.destroyImage(terrain); vk.destroyImage(rock); vk.destroyImage(rockNrm);
    vk.destroyImage(bark); vk.destroyImage(barkNrm);
    vk.destroyImage(cityAlb); vk.destroyImage(cityNrm); vk.destroyImage(cityRgh);
    vk.destroyImage(jungleAlb); vk.destroyImage(jungleNrm);
    vk.destroyImage(airportAlb); vk.destroyImage(airportNrm);
    vk.destroyImage(trimSheet); vk.destroyImage(trimNrm);
    vk.destroyImage(lightmapTex);
    vk.destroyImage(noise256); vk.destroyImage(flatNrm); vk.destroyImage(white);
    vk.destroyImage(fontAtlas);
    vk.destroyImage(toonBodyDiff); vk.destroyImage(toonBodyLm); vk.destroyImage(toonBodyRamp);
    vk.destroyImage(toonHairDiff); vk.destroyImage(toonHairLm); vk.destroyImage(toonHairRamp);
    vk.destroyImage(toonFaceDiff); vk.destroyImage(toonFaceSdf); vk.destroyImage(toonMetalMap);
    vk.destroyImage(leafCardTex);
    vk.destroyImage(skyHdriTex);
    vk.destroyImage(satMap);
}

TextureSet buildProceduralTextures(VkContext& vk, bool prefer8x8, const PlatformIO* io) {
    TextureSet ts{};
    const int worldBlk = prefer8x8 ? 8 : 6;
    int realMapsLoaded = 0;

    // 1) White + flat tangent normal
    {
        uint8_t wh[4] = {255,255,255,255};
        uint8_t fn[4] = {128,128,255,255};
        ts.white = vk.uploadTextureRGBA8(wh, 1, 1, false, false);
        ts.flatNrm = vk.uploadTextureRGBA8(fn, 1, 1, false, false);
    }

    // 2) Seamless Periodic 256x256 RGBA Procedural Noise (exact web pFbm recipe!)
    {
        const uint32_t NS = 256;
        std::vector<uint8_t> px(NS * NS * 4);
        for (uint32_t y = 0; y < NS; ++y) {
            float v = (float)y / NS;
            for (uint32_t x = 0; x < NS; ++x) {
                float u = (float)x / NS;
                size_t i = (y * NS + x) * 4;
                px[i+0] = toU8(clampf(pFbm(u, v, 4, 11), 0.0f, 1.0f));
                px[i+1] = toU8(clampf(pFbm(u, v, 8, 29), 0.0f, 1.0f));
                px[i+2] = toU8(clampf(pFbm(u, v, 16, 53), 0.0f, 1.0f));
                px[i+3] = toU8(clampf(pFbm(u + 0.37f, v + 0.61f, 8, 89), 0.0f, 1.0f));
            }
        }
        ts.noise256 = vk.uploadTextureRGBA8(px.data(), NS, NS, false, true);
    }

    // 3) Real 1K Asphalt PBR + Touge Markings Compositor
    {
        std::vector<uint8_t> rAlb, rNrm, rRgh;
        uint32_t aw = 0, ah = 0, nw = 0, nh = 0, rw = 0, rh = 0;
        if (loadRealTextureAsset(io, "asphalt_diff.jpg", rAlb, aw, ah)) {
            const uint32_t S = 1024;
            auto tiledAlb = tile2x2(rAlb, aw, ah, S, false);
            bool hasRgh = loadRealTextureAsset(io, "asphalt_rough.jpg", rRgh, rw, rh);
            std::vector<uint8_t> tiledRgh = hasRgh ? tile2x2(rRgh, rw, rh, S, false) : std::vector<uint8_t>(S * S * 4, 200);
            compositeTougeRoadOverlay(tiledAlb, &tiledRgh, S);
            ts.roadAlb = vk.uploadTextureAutoCompressed(tiledAlb.data(), S, S, false, false, true, 4);
            ts.roadRgh = vk.uploadTextureAutoCompressed(tiledRgh.data(), S, S, false, false, true, 4);
            realMapsLoaded += hasRgh ? 2 : 1;
            if (loadRealTextureAsset(io, "asphalt_nor.jpg", rNrm, nw, nh)) {
                auto tiledNrm = tile2x2(rNrm, nw, nh, S, true);
                ts.roadNrm = vk.uploadTextureAutoCompressed(tiledNrm.data(), S, S, false, true, true, 4);
                realMapsLoaded++;
            } else {
                uint8_t fn2[4] = {128,128,255,255};
                ts.roadNrm = vk.uploadTextureRGBA8(fn2, 1, 1, false, false);
            }
        }
    }
    if (!ts.roadAlb.image)
    {
        const uint32_t RW = 1024, RH = 1024;
        std::vector<uint8_t> alb(RW * RH * 4), nrm(RW * RH * 4), rgh(RW * RH * 4);
        std::vector<float> hmap(RW * RH);
        const float centers[4] = {0.20f, 0.39f, 0.61f, 0.80f};
        for (uint32_t y = 0; y < RH; ++y) {
            float v = (float)y / RH;
            for (uint32_t x = 0; x < RW; ++x) {
                float u = (float)x / RW;
                size_t p = y * RW + x;
                size_t idx = p * 4;

                float hFine = hash2((float)x * 1.13f, (float)y * 1.13f);
                float hSparkle = hash2((float)x * 3.77f + 11.0f, (float)y * 3.91f - 7.0f);
                float hAgg = valueNoise2D(u * 128.0f, v * 128.0f);
                float hMed = pFbm(u, v, 16, 19);
                float macro = pFbm(u, v, 4, 31);

                bool isShoulder = (u < 0.095f || u > 0.905f);
                float base = isShoulder ? 82.0f : 52.0f;
                base += (hFine - 0.5f) * 22.0f + (hAgg - 0.5f) * 20.0f + (hMed - 0.5f) * 18.0f + (macro - 0.5f) * 14.0f;
                // Quartz/basalt mineral flecks visible at grazing sunlight
                if (hSparkle > 0.93f) base += 28.0f;
                else if (hSparkle < 0.06f) base -= 14.0f;
                float hVal = (hFine * 0.38f + hAgg * 0.42f + hMed * 0.20f) * 0.65f;

                float tireWear = 0.0f;
                for (float lc : centers) {
                    float dl = std::fabs(u - (lc - 0.042f));
                    float dr = std::fabs(u - (lc + 0.042f));
                    tireWear = std::max({tireWear, std::exp(-dl * dl * 2600.0f), std::exp(-dr * dr * 2600.0f)});
                }
                // Subtle center-lane oil darkening + rubber polishing in tire tracks
                float oilBand = 0.0f;
                for (float lc : centers) {
                    float dc = std::fabs(u - lc);
                    oilBand = std::max(oilBand, std::exp(-dc * dc * 3200.0f) * smoothstep(0.35f, 0.75f, macro));
                }
                base -= tireWear * 14.0f + oilBand * 9.0f;

                // Dusty shoulder gravel taper near asphalt edges
                float dustT = isShoulder ? smoothstep(0.095f, 0.02f, std::min(u, 1.0f - u)) : 0.0f;
                float R = base + dustT * 24.0f;
                float G = base * 0.99f + dustT * 20.0f;
                float B = base * 1.02f + dustT * 10.0f;

                // Tar-sealed hairline cracks (glossy dark bitumen seams!)
                float crackNoise = std::fabs(pFbm(u + std::sin(v * kTwoPi) * 0.06f, v * 0.5f, 8, 71) - 0.50f);
                float roughVal = clampf(216.0f - tireWear * 78.0f - oilBand * 36.0f + (hFine - 0.5f) * 20.0f + dustT * 24.0f, 96.0f, 250.0f);
                if (hSparkle > 0.96f && !isShoulder) roughVal -= 14.0f;
                if (crackNoise < 0.0055f && !isShoulder) {
                    float ct = 1.0f - crackNoise / 0.0055f;
                    R = lerpf(R, 26.0f, ct * 0.85f); G = lerpf(G, 26.0f, ct * 0.85f); B = lerpf(B, 29.0f, ct * 0.85f);
                    roughVal = lerpf(roughVal, 88.0f, ct * 0.85f);
                    hVal -= ct * 0.36f;
                }

                // Milled rumble strips on shoulder edge (sharp Sobel grooves!)
                bool inRumble = (u > 0.072f && u < 0.095f) || (u > 0.905f && u < 0.928f);
                if (inRumble) {
                    float groove = std::sin(v * kTwoPi * 36.0f);
                    if (groove > 0.12f) {
                        R -= 18.0f; G -= 18.0f; B -= 17.0f; hVal -= 0.72f; roughVal = 238.0f;
                    } else if (groove < -0.55f) {
                        hVal += 0.25f;
                    }
                }

                // Crisp road markings with realistic chip/tire-scuff micro wear + glass-bead retroreflectivity
                bool whiteLine = (std::fabs(u - 0.108f) < 0.0076f) || (std::fabs(u - 0.892f) < 0.0076f);
                bool dashOn = (fractf(v * 3.0f) < 0.36f);
                bool laneDash = dashOn && ((std::fabs(u - 0.305f) < 0.0058f) || (std::fabs(u - 0.695f) < 0.0058f));
                bool centerAmber = (std::fabs(u - 0.487f) < 0.0064f) || (std::fabs(u - 0.513f) < 0.0064f);
                float chip = smoothstep(0.18f, 0.45f, hAgg * 0.7f + hFine * 0.3f);
                if (whiteLine || laneDash) {
                    float w = (0.86f - tireWear * 0.16f) * (0.82f + 0.18f * chip);
                    R = lerpf(R, 238.0f, w); G = lerpf(G, 240.0f, w); B = lerpf(B, 244.0f, w);
                    roughVal = lerpf(roughVal, 128.0f, w);
                    hVal += 0.10f * w;
                } else if (centerAmber) {
                    float w = 0.90f * (0.86f + 0.14f * chip);
                    R = lerpf(R, 244.0f, w); G = lerpf(G, 178.0f, w); B = lerpf(B, 28.0f, w);
                    roughVal = lerpf(roughVal, 124.0f, w);
                    hVal += 0.10f * w;
                }

                hmap[p] = hVal;
                alb[idx+0] = toU8f(R); alb[idx+1] = toU8f(G); alb[idx+2] = toU8f(B); alb[idx+3] = 255;
                uint8_t rv = toU8f(roughVal);
                rgh[idx+0] = rgh[idx+1] = rgh[idx+2] = rv; rgh[idx+3] = 255;
            }
        }
        nrm = heightToSobelNormal(hmap, RW, RH, 1.08f);
        ts.roadAlb = vk.uploadTextureAutoCompressed(alb.data(), RW, RH, false, false, true);
        ts.roadNrm = vk.uploadTextureAutoCompressed(nrm.data(), RW, RH, false, true, true);
        ts.roadRgh = vk.uploadTextureAutoCompressed(rgh.data(), RW, RH, false, false, true);
    }

    {
        std::vector<uint8_t> buf; uint32_t w = 0, h = 0;
        if (loadRealTextureAsset(io, "concrete_diff.jpg", buf, w, h)) {
            ts.concrete = vk.uploadTextureAutoCompressed(buf.data(), w, h, false, false, true, worldBlk);
            realMapsLoaded++;
            if (loadRealTextureAsset(io, "concrete_nor.jpg", buf, w, h)) {
                ts.concreteNrm = vk.uploadTextureAutoCompressed(buf.data(), w, h, false, true, true, 4);
                realMapsLoaded++;
            }
            if (loadRealTextureAsset(io, "concrete_rough.jpg", buf, w, h)) {
                ts.concreteRgh = vk.uploadTextureAutoCompressed(buf.data(), w, h, false, false, true, worldBlk);
                realMapsLoaded++;
            }
        }
    }
    if (!ts.concrete.image)
    {
        const uint32_t S = 512;
        std::vector<uint8_t> alb(S * S * 4);
        std::vector<float> hmap(S * S), rgh(S * S);
        for (uint32_t y = 0; y < S; ++y) {
            float v = (float)y / S;
            for (uint32_t x = 0; x < S; ++x) {
                float u = (float)x / S;
                size_t p = y * S + x, i = p * 4;
                float n = pFbm(u, v, 8, 17);
                float nHi = pFbm(u, v, 32, 43);
                float fine = hash2(x * 1.3f, y * 1.3f);
                float streak = pFbm(u * 4.0f, v * 0.5f, 4, 67);
                int lx = x % 128, ly = y % 128;
                bool seam = (lx <= 1 || ly <= 1);
                float seamH = seam ? -0.45f : 0.0f;
                // Recessed circular form tie holes (4 per panel!)
                float hole = 0.0f;
                for (int hx : {24, 104}) {
                    for (int hy : {24, 104}) {
                        float d = std::hypot((float)(lx - hx), (float)(ly - hy));
                        if (d < 4.5f) hole = std::max(hole, 1.0f - d / 4.5f);
                    }
                }
                float drip = smoothstep(0.55f, 0.90f, streak) * (1.0f - (float)ly / 128.0f) * 26.0f;
                float vCol = clampf(154.0f + (n - 0.5f) * 48.0f + (nHi - 0.5f) * 26.0f + (fine - 0.5f) * 18.0f
                                    - (seam ? 28.0f : 0.0f) - hole * 48.0f - drip, 62.0f, 224.0f);
                hmap[p] = n * 0.45f + nHi * 0.30f + fine * 0.16f + seamH - hole * 0.55f;
                alb[i+0] = toU8f(vCol); alb[i+1] = toU8f(vCol * 0.985f); alb[i+2] = toU8f(vCol * 0.94f); alb[i+3] = 255;
                rgh[p] = clampf((210.0f + (0.5f - n) * 46.0f + (fine - 0.5f) * 22.0f - drip * 0.008f * 255.0f + hole * 20.0f) / 255.0f, 0.58f, 0.96f);
            }
        }
        ts.concrete = vk.uploadTextureAutoCompressed(alb.data(), S, S, false, false, true, worldBlk);
        auto nrm = heightToSobelNormal(hmap, S, S, 1.75f);
        ts.concreteNrm = vk.uploadTextureAutoCompressed(nrm.data(), S, S, false, true, true, 4);
        ts.concreteRgh = uploadGray(vk, rgh, S, S, worldBlk);
    }

    // 5) Galvanized Steel W-Beam Guardrail (512x512 zinc spangle crystal pattern, bolt/rivet rows, rain grime)
    {
        const uint32_t S = 512;
        std::vector<uint8_t> alb(S * S * 4);
        std::vector<float> rgh(S * S);
        for (uint32_t y = 0; y < S; ++y) {
            float v = (float)y / S;
            float wave = std::sin(v * kTwoPi * 2.0f) * 32.0f;
            float baseV = clampf(178.0f + wave, 108.0f, 228.0f);
            for (uint32_t x = 0; x < S; ++x) {
                float u = (float)x / S;
                size_t p = y * S + x, i = p * 4;
                // Crystallized galvanized zinc spangle via dual Voronoi-like hash
                float sp1 = valueNoise2D(u * 42.0f, v * 42.0f);
                float sp2 = hash2(std::floor(u * 38.0f), std::floor(v * 38.0f));
                float spangle = (sp1 * 0.5f + sp2 * 0.5f - 0.5f) * 20.0f;
                float streak = pFbm(u * 2.0f, v * 8.0f, 4, 91);
                float grime = wave < -14.0f ? 42.0f : 0.0f;
                float micro = hash2((float)x, (float)y);
                // Bolt heads every 128px along splice
                float bolt = 0.0f;
                int bx = x % 128;
                for (int by : {128, 384}) {
                    float d = std::hypot((float)(bx - 64), (float)((int)y - by));
                    if (d < 8.0f) bolt = std::max(bolt, 1.0f - d / 8.0f);
                }
                float rvCol = clampf(baseV + spangle - bolt * 42.0f, 80.0f, 240.0f);
                alb[i+0] = toU8f(rvCol); alb[i+1] = toU8f(rvCol + 3.0f); alb[i+2] = toU8f(rvCol + 9.0f); alb[i+3] = 255;
                rgh[p] = clampf((78.0f + streak * 54.0f + grime + sp2 * 26.0f + (micro - 0.5f) * 14.0f + bolt * 36.0f) / 255.0f, 0.20f, 0.78f);
            }
        }
        ts.guardrail = vk.uploadTextureAutoCompressed(alb.data(), S, S, false, false, true, worldBlk);
        ts.guardrailRgh = uploadGray(vk, rgh, S, S, worldBlk);
    }

    {
        std::vector<uint8_t> buf; uint32_t w = 0, h = 0;
        if (loadRealTextureAsset(io, "grass_diff.jpg", buf, w, h)) {
            ts.terrain = vk.uploadTextureAutoCompressed(buf.data(), w, h, false, false, true, worldBlk);
            realMapsLoaded++;
        }
    }
    if (!ts.terrain.image)
    {
        const uint32_t S = 512;
        std::vector<uint8_t> alb(S * S * 4);
        for (uint32_t y = 0; y < S; ++y) {
            float v = (float)y / S;
            for (uint32_t x = 0; x < S; ++x) {
                float u = (float)x / S;
                size_t i = (y * S + x) * 4;
                float n = pFbm(u, v, 8, 13);
                float tuft = pFbm(u, v, 32, 37);
                float sp = hash2(x * 2.1f, y * 2.1f);
                float l = 0.68f + n * 0.36f + tuft * 0.16f + (sp - 0.5f) * 0.22f;
                float clover = smoothstep(0.66f, 0.85f, tuft);
                alb[i+0] = toU8f((112.0f + clover * 18.0f) * l);
                alb[i+1] = toU8f((162.0f + clover * 14.0f) * l);
                alb[i+2] = toU8f((86.0f - clover * 12.0f) * l);
                alb[i+3] = 255;
            }
        }
        ts.terrain = vk.uploadTextureAutoCompressed(alb.data(), S, S, false, false, true, worldBlk);
    }

    {
        std::vector<uint8_t> buf; uint32_t w = 0, h = 0;
        if (loadRealTextureAsset(io, "rock_diff.jpg", buf, w, h)) {
            ts.rock = vk.uploadTextureAutoCompressed(buf.data(), w, h, false, false, true, worldBlk);
            realMapsLoaded++;
            if (loadRealTextureAsset(io, "rock_nor.jpg", buf, w, h)) {
                ts.rockNrm = vk.uploadTextureAutoCompressed(buf.data(), w, h, false, true, true, 4);
                realMapsLoaded++;
            }
        }
    }
    if (!ts.rock.image)
    {
        const uint32_t S = 512;
        std::vector<uint8_t> alb(S * S * 4);
        std::vector<float> hmap(S * S);
        for (uint32_t y = 0; y < S; ++y) {
            float v = (float)y / S;
            for (uint32_t x = 0; x < S; ++x) {
                float u = (float)x / S;
                size_t p = y * S + x, i = p * 4;
                float r = ridgeNoise2D(u * 7.5f, v * 11.5f, 4);
                float n = pFbm(u, v, 16, 61);
                float crack = smoothstep(0.18f, 0.02f, std::fabs(ridgeNoise2D(u * 5.0f + 1.1f, v * 6.0f, 3) - 0.52f));
                float moss = smoothstep(0.58f, 0.80f, pFbm(u, v, 8, 97)) * (1.0f - crack) * 0.45f;
                hmap[p] = r * 0.68f + n * 0.28f - crack * 0.35f;
                float lum = clampf(92.0f + r * 92.0f + (n - 0.5f) * 42.0f - crack * 44.0f, 38.0f, 228.0f);
                alb[i+0] = toU8f(lerpf(lum * 1.03f, 78.0f, moss));
                alb[i+1] = toU8f(lerpf(lum * 0.99f, 108.0f, moss));
                alb[i+2] = toU8f(lerpf(lum * 0.95f, 68.0f, moss));
                alb[i+3] = 255;
            }
        }
        ts.rock = vk.uploadTextureAutoCompressed(alb.data(), S, S, false, false, true, worldBlk);
        auto nrm = heightToSobelNormal(hmap, S, S, 2.25f);
        ts.rockNrm = vk.uploadTextureAutoCompressed(nrm.data(), S, S, false, true, true, 4);
    }

    {
        std::vector<uint8_t> buf; uint32_t w = 0, h = 0;
        if (loadRealTextureAsset(io, "bark_diff.jpg", buf, w, h)) {
            ts.bark = vk.uploadTextureAutoCompressed(buf.data(), w, h, false, false, true, worldBlk);
            realMapsLoaded++;
            if (loadRealTextureAsset(io, "bark_nor.jpg", buf, w, h)) {
                ts.barkNrm = vk.uploadTextureAutoCompressed(buf.data(), w, h, false, true, true, 4);
                realMapsLoaded++;
            }
        }
    }
    if (!ts.bark.image)
    {
        const uint32_t S = 512;
        std::vector<uint8_t> alb(S * S * 4);
        std::vector<float> hmap(S * S);
        for (uint32_t y = 0; y < S; ++y) {
            float v = (float)y / S;
            for (uint32_t x = 0; x < S; ++x) {
                float u = (float)x / S;
                size_t p = y * S + x, i = p * 4;
                float fur = ridgeNoise2D(u * 22.0f, v * 5.0f, 4);
                float plate = pFbm(u * 3.0f, v, 8, 83);
                float fine = hash2((float)x, (float)y);
                hmap[p] = fur * 0.72f + plate * 0.20f + fine * 0.08f;
                float lum = clampf(54.0f + fur * 82.0f + (plate - 0.5f) * 28.0f + (fine - 0.5f) * 14.0f, 24.0f, 175.0f);
                alb[i+0] = toU8f(lum * 1.08f); alb[i+1] = toU8f(lum * 0.76f); alb[i+2] = toU8f(lum * 0.54f); alb[i+3] = 255;
            }
        }
        ts.bark = vk.uploadTextureAutoCompressed(alb.data(), S, S, false, false, true, worldBlk);
        auto nrm = heightToSobelNormal(hmap, S, S, 2.7f);
        ts.barkNrm = vk.uploadTextureAutoCompressed(nrm.data(), S, S, false, true, true, 4);
    }

    // 9) Real Atlanta Corporate Office Building Window PBR
    {
        std::vector<uint8_t> buf; uint32_t w = 0, h = 0;
        if (loadRealTextureAsset(io, "city_diff.jpg", buf, w, h)) {
            ts.cityAlb = vk.uploadTextureAutoCompressed(buf.data(), w, h, false, false, true, 4);
            realMapsLoaded++;
            if (loadRealTextureAsset(io, "city_nor.jpg", buf, w, h)) {
                ts.cityNrm = vk.uploadTextureAutoCompressed(buf.data(), w, h, false, true, true, 4);
                realMapsLoaded++;
            } else {
                uint8_t fn[4] = {128,128,255,255}; ts.cityNrm = vk.uploadTextureRGBA8(fn, 1, 1, false, false);
            }
            if (loadRealTextureAsset(io, "city_rough.jpg", buf, w, h)) {
                ts.cityRgh = vk.uploadTextureAutoCompressed(buf.data(), w, h, false, false, true, worldBlk);
                realMapsLoaded++;
            } else {
                uint8_t rg[4] = {45,45,45,255}; ts.cityRgh = vk.uploadTextureRGBA8(rg, 1, 1, false, false);
            }
        }
    }
    if (!ts.cityAlb.image)
    {
        const uint32_t S = 512;
        std::vector<uint8_t> alb(S * S * 4);
        std::vector<float> hmap(S * S), rgh(S * S);
        for (uint32_t y = 0; y < S; ++y) {
            float v = (float)y / S;
            for (uint32_t x = 0; x < S; ++x) {
                float u = (float)x / S;
                size_t p = y * S + x, i = p * 4;
                int cellX = (int)(x / 32), cellY = (int)(y / 42);
                int lx = (int)(x % 32), ly = (int)(y % 42);
                bool mullion = (lx < 3 || lx >= 30 || ly < 4 || ly >= 39);
                bool spandrel = (ly < 10 || ly >= 36);
                float cellRnd = hash2((float)cellX * 3.17f + 5.71f, (float)cellY * 2.33f - 1.93f);
                float floorRnd = hash2((float)cellY * 7.13f, 2.71f);
                float n = pFbm(u, v, 8, 131);
                if (mullion) {
                    float lum = 52.0f + (n - 0.5f) * 16.0f;
                    alb[i+0] = toU8f(lum * 0.92f); alb[i+1] = toU8f(lum * 0.98f); alb[i+2] = toU8f(lum * 1.12f);
                    hmap[p] = 0.85f;
                    rgh[p] = 0.52f;
                } else if (spandrel) {
                    float lum = 36.0f + (n - 0.5f) * 12.0f;
                    alb[i+0] = toU8f(lum * 0.88f); alb[i+1] = toU8f(lum * 0.96f); alb[i+2] = toU8f(lum * 1.16f);
                    hmap[p] = 0.60f;
                    rgh[p] = 0.36f;
                } else {
                    // Sleek dark-sapphire reflective glass pane with occasional lit amber/cyan office suites
                    float blind = (cellRnd > 0.35f && ly < 20) ? 0.65f : 1.0f;
                    float litChance = cellRnd * 0.72f + floorRnd * 0.28f;
                    float grad = 0.76f + 0.24f * ((float)ly / 42.0f);
                    bool warm = litChance > 0.78f;
                    bool cyanOffice = litChance < 0.14f;
                    float R = (warm ? 176.0f : (cyanOffice ? 58.0f : 26.0f)) * blind * grad;
                    float G = (warm ? 142.0f : (cyanOffice ? 118.0f : 42.0f)) * blind * grad;
                    float B = (warm ? 92.0f  : (cyanOffice ? 158.0f : 68.0f)) * blind * grad;
                    alb[i+0] = toU8f(R); alb[i+1] = toU8f(G); alb[i+2] = toU8f(B);
                    hmap[p] = 0.12f + (n - 0.5f) * 0.03f;
                    rgh[p] = 0.05f + 0.04f * n;
                }
                alb[i+3] = 255;
            }
        }
        ts.cityAlb = vk.uploadTextureAutoCompressed(alb.data(), S, S, false, false, true, 4);
        auto nrm = heightToSobelNormal(hmap, S, S, 2.1f);
        ts.cityNrm = vk.uploadTextureAutoCompressed(nrm.data(), S, S, false, true, true, 4);
        ts.cityRgh = uploadGray(vk, rgh, S, S, worldBlk);
    }

    {
        std::vector<uint8_t> buf; uint32_t w = 0, h = 0;
        if (loadRealTextureAsset(io, "mud_diff.jpg", buf, w, h)) {
            ts.jungleAlb = vk.uploadTextureAutoCompressed(buf.data(), w, h, false, false, true, worldBlk);
            realMapsLoaded++;
            if (loadRealTextureAsset(io, "mud_nor.jpg", buf, w, h)) {
                ts.jungleNrm = vk.uploadTextureAutoCompressed(buf.data(), w, h, false, true, true, 4);
                realMapsLoaded++;
            }
        }
    }
    if (!ts.jungleAlb.image)
    {
        const uint32_t S = 512;
        std::vector<uint8_t> alb(S * S * 4);
        std::vector<float> hmap(S * S);
        for (uint32_t y = 0; y < S; ++y) {
            float v = (float)y / S;
            for (uint32_t x = 0; x < S; ++x) {
                float u = (float)x / S;
                size_t p = y * S + x, i = p * 4;
                float n = pFbm(u, v, 8, 151);
                float fine = pFbm(u, v, 32, 173);
                float grit = hash2((float)x * 1.9f, (float)y * 2.1f);
                // Dual tire ruts carved along lanes
                float rut = std::max({
                    std::exp(-std::pow((u - 0.27f) * 18.0f, 2.0f)),
                    std::exp(-std::pow((u - 0.41f) * 18.0f, 2.0f)),
                    std::exp(-std::pow((u - 0.59f) * 18.0f, 2.0f)),
                    std::exp(-std::pow((u - 0.73f) * 18.0f, 2.0f))
                });
                float edgeMoss = smoothstep(0.18f, 0.02f, std::min(u, 1.0f - u)) * (0.55f + 0.45f * n);
                float pebble = smoothstep(0.88f, 0.96f, grit) * (1.0f - rut * 0.5f);
                float wet = smoothstep(0.50f, 0.85f, rut * (0.65f + 0.35f * n));
                float R = lerpf(118.0f + (n - 0.5f) * 34.0f + (fine - 0.5f) * 18.0f, 68.0f, wet);
                float G = lerpf(82.0f  + (n - 0.5f) * 26.0f + (fine - 0.5f) * 14.0f, 52.0f, wet);
                float B = lerpf(54.0f  + (n - 0.5f) * 18.0f + (fine - 0.5f) * 10.0f, 36.0f, wet);
                R = lerpf(R, 48.0f, edgeMoss); G = lerpf(G, 98.0f, edgeMoss); B = lerpf(B, 34.0f, edgeMoss);
                R = lerpf(R, 146.0f, pebble * 0.7f); G = lerpf(G, 138.0f, pebble * 0.7f); B = lerpf(B, 122.0f, pebble * 0.7f);
                alb[i+0] = toU8f(R); alb[i+1] = toU8f(G); alb[i+2] = toU8f(B); alb[i+3] = 255;
                hmap[p] = 0.50f + (n - 0.5f) * 0.34f + (fine - 0.5f) * 0.20f - rut * 0.42f + pebble * 0.28f;
            }
        }
        ts.jungleAlb = vk.uploadTextureAutoCompressed(alb.data(), S, S, false, false, true, worldBlk);
        auto nrm = heightToSobelNormal(hmap, S, S, 1.95f);
        ts.jungleNrm = vk.uploadTextureAutoCompressed(nrm.data(), S, S, false, true, true, 4);
    }

    // 11) Mountain Airport Runway / Concrete Apron (512x512 expansion slabs, piano-key bars, yellow centerline & skid rubber!)
    {
        const uint32_t S = 512;
        std::vector<uint8_t> alb(S * S * 4);
        std::vector<float> hmap(S * S);
        for (uint32_t y = 0; y < S; ++y) {
            float v = (float)y / S;
            for (uint32_t x = 0; x < S; ++x) {
                float u = (float)x / S;
                size_t p = y * S + x, i = p * 4;
                float n = pFbm(u, v, 8, 193);
                float fine = hash2((float)x * 1.4f, (float)y * 1.4f);
                int sx = (int)(x % 128), sy = (int)(y % 128);
                bool joint = (sx <= 1 || sy <= 1);
                float skid = std::exp(-std::pow((u - 0.5f) * 5.2f, 2.0f)) * smoothstep(0.25f, 0.78f, pFbm(u * 6.0f, v * 0.5f, 4, 211)) * 24.0f;
                float lum = clampf(96.0f + (n - 0.5f) * 26.0f + (fine - 0.5f) * 12.0f - (joint ? 24.0f : 0.0f) - skid, 44.0f, 165.0f);
                float R = lum, G = lum * 1.00f, B = lum * 1.03f;
                // Painted white runway edge & threshold dashes + amber/yellow taxi centerline!
                bool edgeW = (std::fabs(u - 0.08f) < 0.012f || std::fabs(u - 0.92f) < 0.012f);
                bool centerDash = (std::fabs(u - 0.50f) < 0.014f && fractf(v * 2.0f) < 0.52f);
                bool taxiY = (std::fabs(u - 0.25f) < 0.008f || std::fabs(u - 0.75f) < 0.008f);
                if (edgeW || centerDash) {
                    R = lerpf(R, 240.0f, 0.90f); G = lerpf(G, 242.0f, 0.90f); B = lerpf(B, 246.0f, 0.90f);
                } else if (taxiY) {
                    R = lerpf(R, 246.0f, 0.92f); G = lerpf(G, 192.0f, 0.92f); B = lerpf(B, 34.0f, 0.92f);
                }
                alb[i+0] = toU8f(R); alb[i+1] = toU8f(G); alb[i+2] = toU8f(B); alb[i+3] = 255;
                hmap[p] = 0.50f + (n - 0.5f) * 0.16f + (fine - 0.5f) * 0.08f - (joint ? 0.42f : 0.0f);
            }
        }
        ts.airportAlb = vk.uploadTextureAutoCompressed(alb.data(), S, S, false, false, true, worldBlk);
        auto nrm = heightToSobelNormal(hmap, S, S, 1.35f);
        ts.airportNrm = vk.uploadTextureAutoCompressed(nrm.data(), S, S, false, true, true, 4);
    }

    // 12) 512x512 8-Band PBR Architectural Trim Sheet + Sobel Normal Map
    //     Band 0 (v 0.000-0.125): Riveted steel girder
    //     Band 1 (v 0.125-0.250): Ribbed architectural concrete coping
    //     Band 2 (v 0.250-0.375): Yellow/black hazard stripe
    //     Band 3 (v 0.375-0.500): Concrete curb bevel with expansion joints
    //     Band 4 (v 0.500-0.625): Slatted HVAC vent louvers
    //     Band 5 (v 0.625-0.750): Brushed chrome architectural molding
    //     Band 6 (v 0.750-0.875): Dark anodized bezel + cyan/amber accent LED seam
    //     Band 7 (v 0.875-1.000): Fluted limestone / granite plinth
    {
        const uint32_t S = 512;
        std::vector<uint8_t> alb(S * S * 4);
        std::vector<float> hmap(S * S, 0.5f);
        ThreadPool::global().parallelFor(S, 32, [&](size_t y0, size_t y1) {
            for (size_t y = y0; y < y1; ++y) {
                float v = (float)y / (float)S;
                int band = std::clamp((int)(v * 8.0f), 0, 7);
                float bv = clampf(v * 8.0f - (float)band, 0.0f, 1.0f);
                for (uint32_t x = 0; x < S; ++x) {
                    float u = (float)x / (float)S;
                    size_t p = y * S + x, i = p * 4;
                    float n = pFbm(u, v, 16, 223);
                    float fine = hash2((float)x * 1.3f, (float)y * 1.7f);
                    float R = 140.0f, G = 142.0f, B = 146.0f, H = 0.5f;

                    if (band == 0) {
                        // Riveted structural steel girder
                        float seam = (std::fabs(u - 0.5f) < 0.012f || bv < 0.10f || bv > 0.90f) ? 1.0f : 0.0f;
                        float rv = 0.0f;
                        if ((bv > 0.16f && bv < 0.28f) || (bv > 0.72f && bv < 0.84f)) {
                            float rx = std::fabs(fractf(u * 8.0f) - 0.5f);
                            float ry = std::fabs(bv - (bv < 0.5f ? 0.22f : 0.78f));
                            float d = std::hypot(rx, ry * 1.35f);
                            if (d < 0.12f) rv = 1.0f - d / 0.12f;
                        }
                        float lum = 108.0f + (n - 0.5f) * 24.0f - seam * 30.0f + rv * 36.0f;
                        R = lum * 0.94f; G = lum * 0.98f; B = lum * 1.06f;
                        H = 0.52f - seam * 0.26f + rv * 0.34f + (fine - 0.5f) * 0.05f;
                    } else if (band == 1) {
                        // Ribbed architectural concrete coping
                        float rib = 0.5f + 0.5f * std::cos(u * kTwoPi * 16.0f);
                        float groove = (bv < 0.10f || bv > 0.90f || std::fabs(bv - 0.5f) < 0.045f) ? 1.0f : 0.0f;
                        float lum = 154.0f + rib * 24.0f + (n - 0.5f) * 22.0f - groove * 38.0f;
                        R = lum; G = lum * 0.98f; B = lum * 0.94f;
                        H = 0.45f + rib * 0.25f - groove * 0.32f + (n - 0.5f) * 0.10f;
                    } else if (band == 2) {
                        // Industrial yellow/black hazard stripe
                        float diag = fractf(u * 8.0f + bv * 0.9f);
                        bool yel = (diag < 0.50f) && (bv > 0.10f && bv < 0.90f);
                        float wear = (fine - 0.5f) * 18.0f + (n - 0.5f) * 16.0f;
                        if (yel) { R = 232.0f + wear; G = 178.0f + wear * 0.7f; B = 28.0f + wear * 0.2f; }
                        else     { R = 36.0f + wear * 0.4f; G = 38.0f + wear * 0.4f; B = 42.0f + wear * 0.4f; }
                        H = (bv < 0.10f || bv > 0.90f) ? 0.30f : (yel ? 0.62f : 0.50f);
                    } else if (band == 3) {
                        // Concrete curb bevel with expansion joints
                        float joint = (fractf(u * 4.0f) < 0.04f) ? 1.0f : 0.0f;
                        float bevel = (bv < 0.22f) ? (bv / 0.22f) : ((bv > 0.82f) ? (1.0f - bv) / 0.18f : 1.0f);
                        float lum = 138.0f + bevel * 32.0f + (n - 0.5f) * 26.0f - joint * 42.0f;
                        R = lum; G = lum * 0.99f; B = lum * 0.96f;
                        H = 0.28f + bevel * 0.48f - joint * 0.28f;
                    } else if (band == 4) {
                        // Slatted HVAC vent louvers
                        float slat = fractf(bv * 6.0f);
                        float frame = (u < 0.04f || u > 0.96f || bv < 0.08f || bv > 0.92f) ? 1.0f : 0.0f;
                        float shade = (frame > 0.5f) ? 0.82f : (0.30f + slat * 0.70f);
                        float lum = 74.0f + shade * 68.0f + (n - 0.5f) * 14.0f;
                        R = lum * 0.92f; G = lum * 0.97f; B = lum * 1.06f;
                        H = (frame > 0.5f) ? 0.82f : (0.20f + slat * 0.65f);
                    } else if (band == 5) {
                        // Brushed chrome architectural molding
                        float brush = pNoise(u * 2.0f, bv * 24.0f, 16, 251);
                        float crown = std::sin(bv * kPi);
                        float lum = 166.0f + crown * 48.0f + (brush - 0.5f) * 20.0f;
                        R = lum * 0.97f; G = lum * 0.99f; B = lum * 1.03f;
                        H = 0.35f + crown * 0.45f + (brush - 0.5f) * 0.04f;
                    } else if (band == 6) {
                        // Dark anodized bezel with clean emissive LED strip core
                        bool led = (std::fabs(bv - 0.5f) < 0.14f);
                        if (led) {
                            R = 72.0f; G = 216.0f; B = 248.0f; H = 0.85f;
                        } else {
                            float lum = 44.0f + (n - 0.5f) * 10.0f;
                            R = lum; G = lum * 1.04f; B = lum * 1.12f; H = 0.42f;
                        }
                    } else {
                        // Fluted limestone / granite plinth
                        float flute = std::pow(std::fabs(std::sin(u * kTwoPi * 10.0f)), 0.55f);
                        float cap = (bv < 0.14f || bv > 0.86f) ? 1.0f : 0.0f;
                        float lum = 130.0f + (cap > 0.5f ? 28.0f : flute * 26.0f) + (n - 0.5f) * 24.0f;
                        R = lum * 1.01f; G = lum * 0.99f; B = lum * 0.95f;
                        H = (cap > 0.5f) ? 0.78f : (0.35f + flute * 0.38f + (fine - 0.5f) * 0.06f);
                    }
                    alb[i+0] = toU8f(clampf(R, 0.0f, 255.0f));
                    alb[i+1] = toU8f(clampf(G, 0.0f, 255.0f));
                    alb[i+2] = toU8f(clampf(B, 0.0f, 255.0f));
                    alb[i+3] = 255;
                    hmap[p] = H;
                }
            }
        });
        ts.trimSheet = vk.uploadTextureAutoCompressed(alb.data(), S, S, false, false, true, worldBlk);
        auto nrm = heightToSobelNormal(hmap, S, S, 2.15f);
        ts.trimNrm = vk.uploadTextureAutoCompressed(nrm.data(), S, S, false, true, true, 4);
    }

    ts.fontAtlas = buildFontAtlas(vk);

    auto loadToon = [&](const char* rel, bool compressRgb, bool mips, uint8_t defR, uint8_t defG, uint8_t defB, uint8_t defA) {
        std::vector<uint8_t> buf; uint32_t w = 0, h = 0;
        if (loadRealTextureAsset(io, rel, buf, w, h)) {
            realMapsLoaded++;
            if (compressRgb) return vk.uploadTextureAutoCompressed(buf.data(), w, h, false, false, mips, 4);
            return vk.uploadTextureRGBA8(buf.data(), w, h, false, mips);
        }
        uint8_t fb[4] = {defR, defG, defB, defA};
        return vk.uploadTextureRGBA8(fb, 1, 1, false, false);
    };
    ts.toonBodyDiff = loadToon("citlali/body_diff.jpg", true,  true,  230, 220, 240, 255);
    ts.toonBodyLm   = loadToon("citlali/body_lm.png",   false, true,  128, 255,  64, 255);
    ts.toonBodyRamp = loadToon("citlali/body_ramp.png", false, false, 180, 170, 200, 255);
    ts.toonHairDiff = loadToon("citlali/hair_diff.jpg", true,  true,  240, 200, 225, 255);
    ts.toonHairLm   = loadToon("citlali/hair_lm.png",   false, true,  128, 255,  96, 255);
    ts.toonHairRamp = loadToon("citlali/hair_ramp.png", false, false, 190, 175, 205, 255);
    ts.toonFaceDiff = loadToon("chars/citlali/face_diff.jpg", true, true, 255, 230, 215, 255);
    if (ts.toonFaceDiff.width <= 1) ts.toonFaceDiff = loadToon("citlali/face_diff.jpg", true, true, 255, 230, 215, 255);
    ts.toonFaceSdf  = loadToon("citlali/face_sdf.png",  false, false, 128, 128, 128, 255);
    ts.toonMetalMap = loadToon("citlali/metal_map.jpg", true,  true,  200, 205, 220, 255);
    ts.leafCardTex  = loadToon("leaf_card.png",         false, true,   90, 145,  60, 255);
    ts.skyHdriTex   = loadToon("sky_hdri.jpg",          true,  true,  135, 178, 232, 255);
    { uint8_t sfb[4]={32,46,38,255}; ts.satMap = vk.uploadTextureRGBA8(sfb,1,1,false,false); }
    APEX_LOGI("Textures ready: %d real asset maps loaded (compressed via %s)", realMapsLoaded, vk.texFormatLabel());
    return ts;
}

void loadToonCharacterTextures(VkContext& vk, const PlatformIO* io, const char* charId, TextureSet& ts) {
    vk.destroyImage(ts.toonBodyDiff); vk.destroyImage(ts.toonBodyLm); vk.destroyImage(ts.toonBodyRamp);
    vk.destroyImage(ts.toonHairDiff); vk.destroyImage(ts.toonHairLm); vk.destroyImage(ts.toonHairRamp);
    vk.destroyImage(ts.toonFaceDiff); vk.destroyImage(ts.toonFaceSdf); vk.destroyImage(ts.toonMetalMap);
    std::string dir = std::string("chars/") + (charId ? charId : "citlali") + "/";
    auto loadOne = [&](const char* fname, bool compressRgb, bool mips, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
        std::vector<uint8_t> buf; uint32_t w = 0, h = 0;
        std::string p1 = dir + fname;
        std::string p2 = std::string("citlali/") + fname;
        if (loadRealTextureAsset(io, p1.c_str(), buf, w, h) || loadRealTextureAsset(io, p2.c_str(), buf, w, h)) {
            if (compressRgb) return vk.uploadTextureAutoCompressed(buf.data(), w, h, false, false, mips, 4);
            return vk.uploadTextureRGBA8(buf.data(), w, h, false, mips);
        }
        uint8_t fb[4] = {r, g, b, a};
        return vk.uploadTextureRGBA8(fb, 1, 1, false, false);
    };
    ts.toonBodyDiff = loadOne("body_diff.jpg", true,  true,  230, 220, 240, 255);
    ts.toonBodyLm   = loadOne("body_lm.png",   false, true,  128, 255,  64, 255);
    ts.toonBodyRamp = loadOne("body_ramp.png", false, false, 180, 170, 200, 255);
    ts.toonHairDiff = loadOne("hair_diff.jpg", true,  true,  240, 200, 225, 255);
    ts.toonHairLm   = loadOne("hair_lm.png",   false, true,  128, 255,  96, 255);
    ts.toonHairRamp = loadOne("hair_ramp.png", false, false, 190, 175, 205, 255);
    ts.toonFaceDiff = loadOne("face_diff.jpg", true,  true,  255, 230, 215, 255);
    ts.toonFaceSdf  = loadOne("face_sdf.png",  false, false, 128, 128, 128, 255);
    ts.toonMetalMap = loadOne("metal_map.jpg", true,  true,  200, 205, 220, 255);
}

GpuImage bakeWorldLightmap(VkContext& vk, const TrackData& track, bool prefer8x8) {
    // Parallel 256x256 baked world lightmap across kTerrainSpan:
    //   R = static horizon sky-visibility AO (8 azimuths x 8 heightfield steps)
    //   G = static directional valley/mountain sun shadow visibility (Golden sun direction)
    //   B = warm indirect bounce irradiance (city/airport/road + sunlit alpine slopes)
    const uint32_t LM = 256;
    const float half = kTerrainSpan * 0.5f;
    std::vector<float> hGrid(LM * LM);
    ThreadPool::global().parallelFor(LM, 16, [&](size_t z0, size_t z1) {
        for (size_t gz = z0; gz < z1; ++gz) {
            float vz = ((float)gz + 0.5f) / (float)LM * kTerrainSpan - half;
            for (uint32_t gx = 0; gx < LM; ++gx) {
                float vx = ((float)gx + 0.5f) / (float)LM * kTerrainSpan - half;
                hGrid[gz * LM + gx] = track.getTerrainHeight(vx, vz);
            }
        }
    });

    auto sampleH = [&](float x, float z) -> float {
        float u = clampf((x + half) / kTerrainSpan, 0.0f, 0.9999f) * (float)(LM - 1);
        float v = clampf((z + half) / kTerrainSpan, 0.0f, 0.9999f) * (float)(LM - 1);
        int x0 = (int)u, z0 = (int)v;
        int x1 = std::min(x0 + 1, (int)LM - 1), z1 = std::min(z0 + 1, (int)LM - 1);
        float fx = u - x0, fz = v - z0;
        float h0 = lerpf(hGrid[z0 * LM + x0], hGrid[z0 * LM + x1], fx);
        float h1 = lerpf(hGrid[z1 * LM + x0], hGrid[z1 * LM + x1], fx);
        return lerpf(h0, h1, fz);
    };

    const Vec3 sunDir = Vec3{-0.72f, 0.24f, -0.65f}.normalized();
    const float sunH = std::max(sunDir.y, 0.08f);
    const float sunDx = sunDir.x, sunDz = sunDir.z;
    const float sunHL = std::max(std::hypot(sunDx, sunDz), 1e-4f);
    const float sdx = sunDx / sunHL, sdz = sunDz / sunHL;
    const float slopeSun = sunH / sunHL;

    std::vector<uint8_t> px(LM * LM * 4);
    ThreadPool::global().parallelFor(LM, 16, [&](size_t z0, size_t z1) {
        for (size_t gz = z0; gz < z1; ++gz) {
            float vz = ((float)gz + 0.5f) / (float)LM * kTerrainSpan - half;
            for (uint32_t gx = 0; gx < LM; ++gx) {
                float vx = ((float)gx + 0.5f) / (float)LM * kTerrainSpan - half;
                float h0 = hGrid[gz * LM + gx];

                // 1) Horizon sky-visibility AO (8 azimuths x 8 steps)
                float occSum = 0.0f;
                for (int a = 0; a < 8; ++a) {
                    float ang = (float)a * (kTwoPi / 8.0f);
                    float dx = std::cos(ang), dz = std::sin(ang);
                    float maxTan = 0.0f;
                    for (int st = 1; st <= 8; ++st) {
                        float dist = 10.0f + (float)(st * st) * 2.8f;
                        float hs = sampleH(vx + dx * dist, vz + dz * dist);
                        float t = (hs - (h0 + 0.8f)) / dist;
                        if (t > maxTan) maxTan = t;
                    }
                    occSum += clampf(maxTan / std::sqrt(1.0f + maxTan * maxTan), 0.0f, 1.0f);
                }
                float skyAO = clampf(1.0f - (occSum / 8.0f) * 0.92f, 0.24f, 1.0f);

                // 2) Static directional sun visibility (12 heightfield steps)
                float maxPen = 0.0f;
                for (int st = 1; st <= 12; ++st) {
                    float dist = 12.0f + (float)st * 26.0f;
                    float hs = sampleH(vx + sdx * dist, vz + sdz * dist);
                    float rayY = h0 + 1.2f + dist * slopeSun;
                    float pen = clampf((hs - rayY) / (dist * 0.085f + 4.0f), 0.0f, 1.0f);
                    if (pen > maxPen) maxPen = pen;
                }
                float sunVis = clampf(1.0f - maxPen, 0.12f, 1.0f);

                // 3) Baked warm valley / road / city bounce irradiance
                TrackQuery q = track.queryNearest(vx, vz);
                float roadBounce = (q.dist < 34.0f) ? (1.0f - smoothstep(6.0f, 34.0f, q.dist)) * 0.24f : 0.0f;
                float cityBounce = (q.sample.isCity && q.dist < 85.0f) ? (1.0f - smoothstep(18.0f, 85.0f, q.dist)) * 0.42f : 0.0f;
                float airBounce  = (q.sample.isAirport && q.dist < 95.0f) ? (1.0f - smoothstep(20.0f, 95.0f, q.dist)) * 0.25f : 0.0f;
                float ridgeBounce = smoothstep(20.0f, 140.0f, h0) * 0.28f;
                float bounce = clampf(0.18f + skyAO * 0.26f + roadBounce + cityBounce + airBounce + ridgeBounce, 0.0f, 1.0f);

                size_t o = (gz * LM + gx) * 4;
                px[o + 0] = toU8(skyAO);
                px[o + 1] = toU8(sunVis);
                px[o + 2] = toU8(bounce);
                px[o + 3] = 255;
            }
        }
    });

    // Keep mipmapped ASTC/BC1/ETC2 compression consistent with world textures!
    return vk.uploadTextureAutoCompressed(px.data(), LM, LM, false, false, true, prefer8x8 ? 8 : 6);
}

GpuImage buildSatelliteMap(VkContext& vk, const TrackData& track) {
    const uint32_t S = 512;
    std::vector<uint8_t> px((size_t)S * S * 4, 255);
    ThreadPool::global().parallelFor(S, 32, [&](size_t y0, size_t y1) {
        for (size_t y = y0; y < y1; ++y) {
            float wz = ((float)y / (float)(S - 1) - 0.5f) * kTerrainSpan;
            for (uint32_t x = 0; x < S; ++x) {
                float wx = ((float)x / (float)(S - 1) - 0.5f) * kTerrainSpan;
                TrackQuery q = track.queryNearest(wx, wz);
                float h = track.getTerrainHeight(wx, wz, &q);
                float hx = track.getTerrainHeight(wx + 6.0f, wz);
                float hz = track.getTerrainHeight(wx, wz + 6.0f);
                Vec3 n = Vec3{h - hx, 6.0f, h - hz}.normalized();
                float shade = clampf(n.x * -0.45f + n.y * 0.72f + n.z * -0.45f, 0.32f, 1.25f);
                float slope = 1.0f - n.y;

                // Satellite natural alpine palette (deep emerald valleys, grey granite cliffs, snowy peaks)
                Vec3 col{0.18f, 0.30f, 0.16f};
                if (h < kLakeY + 0.15f) {
                    float depth = clampf((kLakeY - h) / 14.0f, 0.0f, 1.0f);
                    col = Vec3::lerp({0.14f, 0.44f, 0.56f}, {0.06f, 0.18f, 0.34f}, depth);
                    shade = 1.0f;
                } else {
                    float rockM = clampf((slope - 0.16f) * 3.4f, 0.0f, 1.0f);
                    col = Vec3::lerp(col, {0.36f, 0.35f, 0.33f}, rockM);
                    float snowM = clampf((h - 118.0f) / 60.0f, 0.0f, 1.0f) * clampf((n.y - 0.55f) * 3.0f, 0.0f, 1.0f);
                    col = Vec3::lerp(col, {0.86f, 0.90f, 0.96f}, snowM);
                    // Shore sand rim around lake/river
                    // Blooming Mustard Fields (gold), Terraced Paddy Fields (vibrant emerald) & Sandy Beach on Satellite Map!
                    if (slope < 0.16f && h > 3.0f && h < 52.0f) {
                        float ox = wx + std::sin(wz * 0.015f) * 48.0f;
                        float oz = wz + std::cos(wx * 0.015f) * 48.0f;
                        if (ox > 20.0f && ox < 270.0f && oz > -195.0f && oz < 120.0f) {
                            col = Vec3::lerp(col, {0.82f, 0.68f, 0.12f}, 0.78f); // mustardSat
                        } else if (ox > -235.0f && ox < 20.0f && oz > -140.0f && oz < 180.0f) {
                            float stepShade = 0.85f + 0.15f * std::sin(h * 2.4f);
                            col = Vec3::lerp(col, {0.16f * stepShade, 0.48f * stepShade, 0.14f * stepShade}, 0.82f);
                        }
                    }
                    if (h < kLakeY + 3.2f) col = Vec3::lerp({0.74f, 0.66f, 0.46f}, col, clampf((h - kLakeY) / 3.2f, 0.0f, 1.0f));
                }

                // Apex City rooftops & Airport apron footprint
                if (q.sample.isCity && q.dist > kRoadHalfW + 3.0f && q.dist < 56.0f) {
                    int gx = (int)std::floor(wx / 18.0f), gz = (int)std::floor(wz / 18.0f);
                    bool bldg = (((gx * 73856093) ^ (gz * 19349663)) & 3) != 0;
                    col = bldg ? Vec3{0.44f, 0.48f, 0.54f} : Vec3{0.26f, 0.28f, 0.32f};
                } else if (q.sample.isAirport && q.dist < 48.0f) {
                    col = Vec3{0.34f, 0.36f, 0.40f};
                }

                // Draw all 11 Open-World Sub-Routes (Outer Ring, Valley Cross-Roads & Mountain Spurs) on Satellite Map!
                {
                    SubRouteHit sr = track.querySubRoute(wx, wz);
                    if (sr.valid && sr.dist < sr.halfW + 3.2f) {
                        col = sr.isDirt ? Vec3{0.48f, 0.36f, 0.24f} : Vec3{0.23f, 0.25f, 0.29f};
                        if (!sr.isDirt && sr.dist < 1.3f) col = Vec3{0.84f, 0.68f, 0.24f};
                        shade = 1.0f;
                    }
                }
                // Crisp GTA V highway road ribbon + centerline!
                if (q.dist < kRoadHalfW + 2.5f) {
                    if (q.sample.isJungle) {
                        col = Vec3{0.42f, 0.31f, 0.20f};
                    } else if (q.sample.isAnyBridge) {
                        col = Vec3{0.46f, 0.54f, 0.62f};
                    } else {
                        col = Vec3{0.19f, 0.20f, 0.23f};
                    }
                    if (q.dist < 1.8f && !q.sample.isJungle) col = Vec3{0.88f, 0.70f, 0.22f};
                    shade = 1.0f;
                }

                size_t idx = (y * S + x) * 4;
                px[idx + 0] = (uint8_t)std::clamp((int)std::lround(col.x * shade * 255.0f), 0, 255);
                px[idx + 1] = (uint8_t)std::clamp((int)std::lround(col.y * shade * 255.0f), 0, 255);
                px[idx + 2] = (uint8_t)std::clamp((int)std::lround(col.z * shade * 255.0f), 0, 255);
                px[idx + 3] = 255;
            }
        }
    });
    return vk.uploadTextureRGBA8(px.data(), S, S, false, true);
}

} // namespace apex
