#include "ProceduralTextures.h"
#include <vector>
#include <cmath>
#include <algorithm>
#include <cstring>

namespace apex {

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
    for (uint32_t y = 0; y < hh; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            float gx = (sample(x+1,y-1) + 2.0f*sample(x+1,y) + sample(x+1,y+1))
                     - (sample(x-1,y-1) + 2.0f*sample(x-1,y) + sample(x-1,y+1));
            float gy = (sample(x-1,y+1) + 2.0f*sample(x,y+1) + sample(x+1,y+1))
                     - (sample(x-1,y-1) + 2.0f*sample(x,y-1) + sample(x+1,y-1));
            Vec3 n = Vec3{-gx * strength, -gy * strength, 1.0f}.normalized();
            size_t o = (y * w + x) * 4;
            out[o+0] = toU8(n.x * 0.5f + 0.5f);
            out[o+1] = toU8(n.y * 0.5f + 0.5f);
            out[o+2] = toU8(n.z * 0.5f + 0.5f);
            out[o+3] = 255;
        }
    }
    return out;
}

static GpuImage uploadGray(VkContext& vk, const std::vector<float>& g, uint32_t w, uint32_t h) {
    std::vector<uint8_t> px(w * h * 4);
    for (size_t i = 0; i < g.size(); ++i) {
        uint8_t v = toU8(g[i]);
        px[i*4+0] = px[i*4+1] = px[i*4+2] = v; px[i*4+3] = 255;
    }
    return vk.uploadTextureRGBA8(px.data(), w, h, false, true);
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
    vk.destroyImage(noise256); vk.destroyImage(flatNrm); vk.destroyImage(white);
    vk.destroyImage(fontAtlas);
}

TextureSet buildProceduralTextures(VkContext& vk) {
    TextureSet ts{};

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

    // 3) Exact Web 1024x1024 Highway Asphalt (dusty shoulders, milled rumble grooves, narrow wheel tracks, tar cracks, crisp white/amber lines!)
    {
        const uint32_t RW = 1024, RH = 1024;
        std::vector<uint8_t> alb(RW * RH * 4), nrm(RW * RH * 4), rgh(RW * RH * 4);
        const float centers[4] = {0.20f, 0.39f, 0.61f, 0.80f};
        for (uint32_t y = 0; y < RH; ++y) {
            float v = (float)y / RH;
            for (uint32_t x = 0; x < RW; ++x) {
                float u = (float)x / RW;
                size_t idx = (y * RW + x) * 4;

                float h1 = hash2((float)x * 1.13f, (float)y * 1.13f);
                float h2 = valueNoise2D(u * 28.0f, v * 28.0f);
                float macro = valueNoise2D(u * 8.0f, v * 10.0f);

                bool isShoulder = (u < 0.095f || u > 0.905f);
                float base = isShoulder ? 78.0f : 56.0f;
                base += (h1 - 0.5f) * 26.0f + (h2 - 0.5f) * 14.0f + (macro - 0.5f) * 12.0f;

                float tireWear = 0.0f;
                for (float lc : centers) {
                    float dl = std::fabs(u - (lc - 0.042f));
                    float dr = std::fabs(u - (lc + 0.042f));
                    tireWear = std::max({tireWear, std::exp(-dl * dl * 2800.0f), std::exp(-dr * dr * 2800.0f)});
                }
                base -= tireWear * 13.0f;

                float crackNoise = std::fabs(valueNoise2D(u * 16.0f + std::sin(v * 6.28318f) * 0.6f, v * 8.0f) - 0.5f);
                if (crackNoise < 0.008f && !isShoulder) base -= 16.0f;

                float R = base, G = base * 0.99f, B = base * 1.01f;
                float roughVal = clampf(210.0f - tireWear * 92.0f + (h1 - 0.5f) * 28.0f, 70.0f, 248.0f);
                float nx = (hash2((float)x + 3.1f, (float)y) - hash2((float)x - 3.1f, (float)y)) * 0.45f;
                float ny = (hash2((float)x, (float)y + 3.1f) - hash2((float)x, (float)y - 3.1f)) * 0.45f;

                // Milled rumble strips on shoulder edge
                bool inRumble = (u > 0.072f && u < 0.095f) || (u > 0.905f && u < 0.928f);
                if (inRumble) {
                    float groove = std::sin(v * kTwoPi * 36.0f);
                    if (groove > 0.15f) {
                        R -= 16.0f; G -= 16.0f; B -= 16.0f; ny -= 0.72f; roughVal = 235.0f;
                    } else if (groove < -0.55f) {
                        ny += 0.52f;
                    }
                }

                // Exact web highway markings
                bool whiteLine = (std::fabs(u - 0.108f) < 0.0075f) || (std::fabs(u - 0.892f) < 0.0075f);
                bool dashOn = (fractf(v * 3.0f) < 0.36f);
                bool laneDash = dashOn && ((std::fabs(u - 0.305f) < 0.0055f) || (std::fabs(u - 0.695f) < 0.0055f));
                bool centerAmber = (std::fabs(u - 0.487f) < 0.0062f) || (std::fabs(u - 0.513f) < 0.0062f);
                if (whiteLine || laneDash) {
                    float w = 0.88f - tireWear * 0.15f + (h1 - 0.5f) * 0.08f;
                    R = lerpf(R, 232.0f, w); G = lerpf(G, 234.0f, w); B = lerpf(B, 236.0f, w);
                    roughVal = 148.0f;
                } else if (centerAmber) {
                    float w = 0.92f + (h1 - 0.5f) * 0.08f;
                    R = lerpf(R, 238.0f, w); G = lerpf(G, 174.0f, w); B = lerpf(B, 34.0f, w);
                    roughVal = 142.0f;
                }

                alb[idx+0] = toU8f(R); alb[idx+1] = toU8f(G); alb[idx+2] = toU8f(B); alb[idx+3] = 255;
                float nLen = std::sqrt(nx * nx + ny * ny + 1.0f);
                nrm[idx+0] = toU8f((nx / nLen * 0.5f + 0.5f) * 255.0f);
                nrm[idx+1] = toU8f((ny / nLen * 0.5f + 0.5f) * 255.0f);
                nrm[idx+2] = toU8f((1.0f / nLen * 0.5f + 0.5f) * 255.0f);
                nrm[idx+3] = 255;
                uint8_t rv = toU8f(roughVal);
                rgh[idx+0] = rgh[idx+1] = rgh[idx+2] = rv; rgh[idx+3] = 255;
            }
        }
        ts.roadAlb = vk.uploadTextureRGBA8(alb.data(), RW, RH, false, true);
        ts.roadNrm = vk.uploadTextureRGBA8(nrm.data(), RW, RH, false, true);
        ts.roadRgh = vk.uploadTextureRGBA8(rgh.data(), RW, RH, false, true);
    }

    // 4) Weathered Concrete (512x512 matching web values + seams + Sobel Normal & Roughness)
    {
        const uint32_t S = 512;
        std::vector<uint8_t> alb(S * S * 4);
        std::vector<float> hmap(S * S), rgh(S * S);
        for (uint32_t y = 0; y < S; ++y) {
            for (uint32_t x = 0; x < S; ++x) {
                size_t p = y * S + x, i = p * 4;
                float n = fbm2D(x / 56.0f, y / 56.0f, 4);
                float fine = hash2(x * 1.3f, y * 1.3f);
                float seam = (x % 128 == 0 || y % 128 == 0) ? -22.0f : 0.0f;
                float seamH = (x % 128 == 0 || y % 128 == 0) ? -0.35f : ((x % 128 == 1 || y % 128 == 1) ? -0.15f : 0.0f);
                float v = clampf(152.0f + (n - 0.5f) * 56.0f + (fine - 0.5f) * 16.0f + seam, 75.0f, 220.0f);
                hmap[p] = n * 0.65f + fine * 0.18f + seamH;
                alb[i+0] = toU8f(v); alb[i+1] = toU8f(v * 0.98f); alb[i+2] = toU8f(v * 0.93f); alb[i+3] = 255;
                rgh[p] = clampf((216.0f + (0.5f - n) * 44.0f + (fine - 0.5f) * 20.0f - (seam < 0 ? 18.0f : 0.0f)) / 255.0f, 0.62f, 0.96f);
            }
        }
        ts.concrete = vk.uploadTextureRGBA8(alb.data(), S, S, false, true);
        auto nrm = heightToSobelNormal(hmap, S, S, 1.35f);
        ts.concreteNrm = vk.uploadTextureRGBA8(nrm.data(), S, S, false, true);
        ts.concreteRgh = uploadGray(vk, rgh, S, S);
    }

    // 5) Steel W-Beam Guardrail (256x256 exact web rib + grime streaks)
    {
        const uint32_t S = 256;
        std::vector<uint8_t> alb(S * S * 4);
        std::vector<float> rgh(S * S);
        for (uint32_t y = 0; y < S; ++y) {
            float wave = std::sin((float)y / S * kTwoPi * 2.0f) * 28.0f;
            float v = clampf(174.0f + wave, 110.0f, 224.0f);
            for (uint32_t x = 0; x < S; ++x) {
                size_t p = y * S + x, i = p * 4;
                float streak = fbm2D(x / 44.0f, y / 8.0f, 2);
                float grime = wave < -14.0f ? 42.0f : 0.0f;
                float micro = hash2((float)x, (float)y);
                float grain = (micro > 0.96f) ? -14.0f : 0.0f;
                alb[i+0] = toU8f(v + grain); alb[i+1] = toU8f(v + 3.0f + grain); alb[i+2] = toU8f(v + 8.0f + grain); alb[i+3] = 255;
                rgh[p] = clampf((92.0f + streak * 58.0f + grime + (micro - 0.5f) * 16.0f) / 255.0f, 0.24f, 0.78f);
            }
        }
        ts.guardrail = vk.uploadTextureRGBA8(alb.data(), S, S, false, true);
        ts.guardrailRgh = uploadGray(vk, rgh, S, S);
    }

    // 6) Exact Web Meadow Grass Detail Texture (tinted in PBR_FS by dual-scale macro/clover!)
    {
        const uint32_t S = 512;
        std::vector<uint8_t> alb(S * S * 4);
        for (uint32_t y = 0; y < S; ++y) {
            for (uint32_t x = 0; x < S; ++x) {
                size_t i = (y * S + x) * 4;
                float n = fbm2D(x / 48.0f, y / 48.0f, 4);
                float sp = hash2(x * 2.1f, y * 2.1f);
                float l = 0.72f + n * 0.35f + (sp - 0.5f) * 0.22f;
                alb[i+0] = toU8f(118.0f * l);
                alb[i+1] = toU8f(162.0f * l);
                alb[i+2] = toU8f(92.0f * l);
                alb[i+3] = 255;
            }
        }
        ts.terrain = vk.uploadTextureRGBA8(alb.data(), S, S, false, true);
    }

    // 7) Exact Web Striated Granite Rock Texture + Sobel Normal Map
    {
        const uint32_t S = 512;
        std::vector<uint8_t> alb(S * S * 4);
        std::vector<float> hmap(S * S);
        for (uint32_t y = 0; y < S; ++y) {
            for (uint32_t x = 0; x < S; ++x) {
                size_t p = y * S + x, i = p * 4;
                float r = ridgeNoise2D(x / 68.0f, y / 44.0f, 4);
                float n = fbm2D(x / 28.0f, y / 28.0f, 3);
                hmap[p] = r * 0.72f + n * 0.28f;
                float v = clampf(95.0f + r * 86.0f + (n - 0.5f) * 40.0f, 48.0f, 224.0f);
                alb[i+0] = toU8f(v * 1.02f); alb[i+1] = toU8f(v * 0.99f); alb[i+2] = toU8f(v * 0.95f); alb[i+3] = 255;
            }
        }
        ts.rock = vk.uploadTextureRGBA8(alb.data(), S, S, false, true);
        auto nrm = heightToSobelNormal(hmap, S, S, 1.85f);
        ts.rockNrm = vk.uploadTextureRGBA8(nrm.data(), S, S, false, true);
    }

    // 8) Exact Web Conifer Bark Texture + Sobel Normal Map
    {
        const uint32_t S = 256;
        std::vector<uint8_t> alb(S * S * 4);
        std::vector<float> hmap(S * S);
        for (uint32_t y = 0; y < S; ++y) {
            for (uint32_t x = 0; x < S; ++x) {
                size_t p = y * S + x, i = p * 4;
                float fur = fbm2D(x / 11.0f, y / 56.0f, 3);
                float fine = hash2((float)x, (float)y);
                hmap[p] = fur * 0.85f + fine * 0.15f;
                float v = clampf(62.0f + fur * 78.0f + (fine - 0.5f) * 16.0f, 30.0f, 165.0f);
                alb[i+0] = toU8f(v * 1.05f); alb[i+1] = toU8f(v * 0.76f); alb[i+2] = toU8f(v * 0.56f); alb[i+3] = 255;
            }
        }
        ts.bark = vk.uploadTextureRGBA8(alb.data(), S, S, false, true);
        auto nrm = heightToSobelNormal(hmap, S, S, 2.2f);
        ts.barkNrm = vk.uploadTextureRGBA8(nrm.data(), S, S, false, true);
    }

    ts.fontAtlas = buildFontAtlas(vk);
    return ts;
}

} // namespace apex
