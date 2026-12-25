#include "ProceduralTextures.h"
#include <vector>
#include <cmath>
#include <algorithm>
#include <cstring>

namespace apex {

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
            float tl = sample(x-1, y-1), t = sample(x, y-1), tr = sample(x+1, y-1);
            float l  = sample(x-1, y),                        r  = sample(x+1, y);
            float bl = sample(x-1, y+1), b = sample(x, y+1), br = sample(x+1, y+1);
            float dx = (tr + 2.0f*r + br - (tl + 2.0f*l + bl)) * strength;
            float dy = (bl + 2.0f*b + br - (tl + 2.0f*t + tr)) * strength;
            Vec3 n = Vec3{-dx, -dy, 1.0f}.normalized();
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

// Compact crisp 5x7 ASCII font bitmap (chars 32..95 uppercase/digits/punct + lowercase mirrored)
static const uint8_t kFont5x7[64][7] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // ' '
    {0x04,0x04,0x04,0x04,0x04,0x00,0x04}, // '!'
    {0x0A,0x0A,0x00,0x00,0x00,0x00,0x00}, // '"'
    {0x0A,0x1F,0x0A,0x0A,0x1F,0x0A,0x00}, // '#'
    {0x04,0x0F,0x14,0x0E,0x05,0x1E,0x04}, // '$'
    {0x19,0x19,0x02,0x04,0x08,0x13,0x13}, // '%'
    {0x08,0x14,0x14,0x08,0x15,0x12,0x0D}, // '&'
    {0x04,0x04,0x00,0x00,0x00,0x00,0x00}, // '''
    {0x02,0x04,0x08,0x08,0x08,0x04,0x02}, // '('
    {0x08,0x04,0x02,0x02,0x02,0x04,0x08}, // ')'
    {0x00,0x0A,0x04,0x1F,0x04,0x0A,0x00}, // '*'
    {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}, // '+'
    {0x00,0x00,0x00,0x00,0x04,0x04,0x08}, // ','
    {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}, // '-'
    {0x00,0x00,0x00,0x00,0x00,0x06,0x06}, // '.'
    {0x01,0x01,0x02,0x04,0x08,0x10,0x10}, // '/'
    {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, // '0'
    {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}, // '1'
    {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}, // '2'
    {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E}, // '3'
    {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, // '4'
    {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}, // '5'
    {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, // '6'
    {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}, // '7'
    {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, // '8'
    {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}, // '9'
    {0x00,0x06,0x06,0x00,0x06,0x06,0x00}, // ':'
    {0x00,0x06,0x06,0x00,0x06,0x04,0x08}, // ';'
    {0x02,0x04,0x08,0x10,0x08,0x04,0x02}, // '<'
    {0x00,0x00,0x1F,0x00,0x1F,0x00,0x00}, // '='
    {0x08,0x04,0x02,0x01,0x02,0x04,0x08}, // '>'
    {0x0E,0x11,0x01,0x02,0x04,0x00,0x04}, // '?'
    {0x0E,0x11,0x17,0x15,0x17,0x10,0x0E}, // '@'
    {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}, // 'A'
    {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}, // 'B'
    {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}, // 'C'
    {0x1E,0x11,0x11,0x11,0x11,0x11,0x1E}, // 'D'
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}, // 'E'
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}, // 'F'
    {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}, // 'G'
    {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}, // 'H'
    {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}, // 'I'
    {0x07,0x02,0x02,0x02,0x02,0x12,0x0C}, // 'J'
    {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, // 'K'
    {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}, // 'L'
    {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}, // 'M'
    {0x11,0x19,0x15,0x13,0x11,0x11,0x11}, // 'N'
    {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, // 'O'
    {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}, // 'P'
    {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}, // 'Q'
    {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}, // 'R'
    {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}, // 'S'
    {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}, // 'T'
    {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}, // 'U'
    {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}, // 'V'
    {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}, // 'W'
    {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}, // 'X'
    {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}, // 'Y'
    {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}, // 'Z'
    {0x0E,0x08,0x08,0x08,0x08,0x08,0x0E}, // '['
    {0x10,0x10,0x08,0x04,0x02,0x01,0x01}, // '\'
    {0x0E,0x02,0x02,0x02,0x02,0x02,0x0E}, // ']'
    {0x04,0x0A,0x11,0x00,0x00,0x00,0x00}, // '^'
    {0x00,0x00,0x00,0x00,0x00,0x00,0x1F}, // '_'
};

static GpuImage buildFontAtlas(VkContext& vk) {
    // 16 cols x 4 rows of 16x24 cells (256x96) upscaled smoothly from 5x7 for crisp anti-aliased glyphs
    const uint32_t CW = 16, CH = 24, COLS = 16, ROWS = 4;
    const uint32_t W = CW * COLS, H = CH * ROWS;
    std::vector<uint8_t> px(W * H * 4, 0);
    for (int ch = 0; ch < 64; ++ch) {
        uint32_t gx = (ch % COLS) * CW;
        uint32_t gy = (ch / COLS) * CH;
        for (uint32_t py = 0; py < 21; ++py) {
            float fy = (float)py / 3.0f;
            int iy = std::clamp((int)fy, 0, 6);
            for (uint32_t px_ = 0; px_ < 15; ++px_) {
                int ix = std::clamp((int)(px_ / 3), 0, 4);
                bool on = (kFont5x7[ch][iy] & (1 << (4 - ix))) != 0;
                uint8_t v = on ? 255 : 0;
                uint32_t ox = gx + px_;
                uint32_t oy = gy + py + 1;
                size_t idx = (oy * W + ox) * 4;
                px[idx+0] = px[idx+1] = px[idx+2] = v;
                px[idx+3] = v;
            }
        }
    }
    // Slight 3x3 soft box smoothing on the alpha channel for crisp bilinear scaling
    std::vector<uint8_t> out = px;
    for (uint32_t y = 1; y + 1 < H; ++y) {
        for (uint32_t x = 1; x + 1 < W; ++x) {
            int sum = 0;
            sum += px[(y*W+x)*4] * 4;
            sum += px[((y-1)*W+x)*4] + px[((y+1)*W+x)*4] + px[(y*W+x-1)*4] + px[(y*W+x+1)*4];
            uint8_t v = (uint8_t)std::clamp(sum / 7, 0, 255);
            size_t idx = (y*W+x)*4;
            out[idx+0] = out[idx+1] = out[idx+2] = v; out[idx+3] = 255;
        }
    }
    return vk.uploadTextureRGBA8(out.data(), W, H, false, false);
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

    // 1) White + flat normal
    {
        uint8_t wh[4] = {255,255,255,255};
        uint8_t fn[4] = {128,128,255,255};
        ts.white = vk.uploadTextureRGBA8(wh, 1, 1, false, false);
        ts.flatNrm = vk.uploadTextureRGBA8(fn, 1, 1, false, false);
    }

    // 2) Tileable 256x256 RGBA procedural noise (used in water, clouds, fog, terrain macro)
    {
        const uint32_t S = 256;
        std::vector<uint8_t> px(S * S * 4);
        for (uint32_t y = 0; y < S; ++y) {
            for (uint32_t x = 0; x < S; ++x) {
                float u = (float)x / S, v = (float)y / S;
                auto pnoise = [&](float freq, float seed) {
                    float px_ = u * freq, py_ = v * freq;
                    int ix = (int)std::floor(px_), iy = (int)std::floor(py_);
                    float fx = px_ - ix, fy = py_ - iy;
                    fx = fx*fx*(3.0f-2.0f*fx); fy = fy*fy*(3.0f-2.0f*fy);
                    int F = (int)freq;
                    auto h = [&](int a, int b) { return hash2((float)((a%F+F)%F) + seed, (float)((b%F+F)%F) + seed*1.7f); };
                    return lerpf(lerpf(h(ix,iy), h(ix+1,iy), fx), lerpf(h(ix,iy+1), h(ix+1,iy+1), fx), fy);
                };
                float n1 = pnoise(8, 1.3f)*0.55f + pnoise(16, 4.1f)*0.30f + pnoise(32, 9.7f)*0.15f;
                float n2 = pnoise(8, 13.7f)*0.55f + pnoise(16, 21.3f)*0.30f + pnoise(32, 29.1f)*0.15f;
                float n3 = pnoise(6, 41.2f)*0.6f + pnoise(12, 53.8f)*0.4f;
                size_t o = (y * S + x) * 4;
                px[o+0] = toU8(n1); px[o+1] = toU8(n2); px[o+2] = toU8(n3); px[o+3] = toU8(pnoise(16, 71.0f));
            }
        }
        ts.noise256 = vk.uploadTextureRGBA8(px.data(), S, S, false, true);
    }

    // 3) 4-Lane Highway Road Asphalt + Markings + Tire Wear + Normal + Roughness
    {
        const uint32_t W = 512, H = 512;
        std::vector<uint8_t> alb(W * H * 4);
        std::vector<float> hmap(W * H), rgh(W * H);
        for (uint32_t y = 0; y < H; ++y) {
            float v = (float)y / H;
            for (uint32_t x = 0; x < W; ++x) {
                float u = (float)x / W;
                float grain = hash2((float)x * 0.91f, (float)y * 0.87f);
                float coarse = fbm2D(u * 12.0f, v * 12.0f, 3);
                float wear = 0.0f;
                for (float lc : {0.16f, 0.34f, 0.66f, 0.84f}) {
                    float d = std::fabs(u - lc);
                    wear = std::max(wear, std::exp(-d * d * 950.0f) * 0.25f);
                }
                float base = 0.145f + (coarse - 0.5f) * 0.055f + (grain - 0.5f) * 0.045f - wear * 0.04f;
                float r = base, g = base * 1.01f, b = base * 1.05f;
                float roughVal = 0.90f - wear * 0.38f + (grain - 0.5f) * 0.08f;
                hmap[y * W + x] = grain * 0.55f + coarse * 0.45f;

                // Double yellow centerline
                if (std::fabs(u - 0.491f) < 0.005f || std::fabs(u - 0.509f) < 0.005f) {
                    r = 0.94f; g = 0.72f; b = 0.14f; roughVal = 0.62f;
                }
                // White dashed lane dividers
                if ((std::fabs(u - 0.25f) < 0.0045f || std::fabs(u - 0.75f) < 0.0045f) && (std::fmod(v * 2.0f, 1.0f) < 0.42f)) {
                    r = 0.92f; g = 0.93f; b = 0.95f; roughVal = 0.64f;
                }
                // Crisp outer solid white shoulder lines + subtle rumble strips
                if (std::fabs(u - 0.042f) < 0.007f || std::fabs(u - 0.958f) < 0.007f) {
                    r = 0.93f; g = 0.94f; b = 0.95f; roughVal = 0.64f;
                }
                if ((u < 0.032f || u > 0.968f) && std::fmod(v * 26.0f, 1.0f) < 0.45f) {
                    hmap[y * W + x] += 0.35f;
                    r *= 0.78f; g *= 0.78f; b *= 0.80f;
                }
                size_t o = (y * W + x) * 4;
                alb[o+0] = toU8(r); alb[o+1] = toU8(g); alb[o+2] = toU8(b); alb[o+3] = 255;
                rgh[y * W + x] = clampf(roughVal, 0.25f, 0.98f);
            }
        }
        ts.roadAlb = vk.uploadTextureRGBA8(alb.data(), W, H, false, true);
        auto nrm = heightToSobelNormal(hmap, W, H, 2.2f);
        ts.roadNrm = vk.uploadTextureRGBA8(nrm.data(), W, H, false, true);
        ts.roadRgh = uploadGray(vk, rgh, W, H);
    }

    // 4) Concrete + Normal + Roughness
    {
        const uint32_t S = 256;
        std::vector<uint8_t> alb(S * S * 4);
        std::vector<float> hmap(S * S), rgh(S * S);
        for (uint32_t y = 0; y < S; ++y) {
            for (uint32_t x = 0; x < S; ++x) {
                float u = (float)x / S, v = (float)y / S;
                float n = fbm2D(u * 10.0f + 2.1f, v * 10.0f, 4);
                float g = hash2((float)x, (float)y) * 0.08f;
                float seam = (x % 64 < 2 || y % 64 < 2) ? -0.14f : 0.0f;
                float c = clampf(0.56f + (n - 0.5f) * 0.20f + g + seam, 0.2f, 0.9f);
                hmap[y*S+x] = c;
                rgh[y*S+x] = clampf(0.84f + (n - 0.5f) * 0.16f - seam * 0.3f, 0.4f, 0.98f);
                size_t o = (y*S+x)*4;
                alb[o+0] = toU8(c * 1.02f); alb[o+1] = toU8(c * 1.0f); alb[o+2] = toU8(c * 0.95f); alb[o+3] = 255;
            }
        }
        ts.concrete = vk.uploadTextureRGBA8(alb.data(), S, S, false, true);
        auto nrm = heightToSobelNormal(hmap, S, S, 2.5f);
        ts.concreteNrm = vk.uploadTextureRGBA8(nrm.data(), S, S, false, true);
        ts.concreteRgh = uploadGray(vk, rgh, S, S);
    }

    // 5) Galvanized Guardrail + Roughness
    {
        const uint32_t S = 128;
        std::vector<uint8_t> alb(S * S * 4);
        std::vector<float> rgh(S * S);
        for (uint32_t y = 0; y < S; ++y) {
            float rib = 0.5f + 0.5f * std::sin((float)y / S * kTwoPi * 3.0f);
            for (uint32_t x = 0; x < S; ++x) {
                float sp = hash2((float)x * 0.7f, (float)y * 0.7f) * 0.12f;
                float c = clampf(0.58f + rib * 0.16f + sp, 0.3f, 0.95f);
                rgh[y*S+x] = clampf(0.36f + sp * 1.8f + (1.0f - rib) * 0.12f, 0.2f, 0.75f);
                size_t o = (y*S+x)*4;
                alb[o+0] = toU8(c * 0.96f); alb[o+1] = toU8(c * 0.99f); alb[o+2] = toU8(c * 1.03f); alb[o+3] = 255;
            }
        }
        ts.guardrail = vk.uploadTextureRGBA8(alb.data(), S, S, false, true);
        ts.guardrailRgh = uploadGray(vk, rgh, S, S);
    }

    // 6) Terrain meadow grass
    {
        const uint32_t S = 256;
        std::vector<uint8_t> alb(S * S * 4);
        for (uint32_t y = 0; y < S; ++y) {
            for (uint32_t x = 0; x < S; ++x) {
                float u = (float)x / S, v = (float)y / S;
                float n = fbm2D(u * 14.0f + 7.2f, v * 14.0f - 3.4f, 4);
                float bl = hash2((float)x * 1.3f, (float)y * 0.8f);
                float r = clampf(0.24f + n * 0.16f + bl * 0.05f, 0.08f, 0.7f);
                float g = clampf(0.39f + n * 0.24f + bl * 0.06f, 0.15f, 0.8f);
                float b = clampf(0.14f + n * 0.09f + bl * 0.03f, 0.05f, 0.4f);
                size_t o = (y*S+x)*4;
                alb[o+0] = toU8(r); alb[o+1] = toU8(g); alb[o+2] = toU8(b); alb[o+3] = 255;
            }
        }
        ts.terrain = vk.uploadTextureRGBA8(alb.data(), S, S, false, true);
    }

    // 7) Granite rock + Sobel normal
    {
        const uint32_t S = 256;
        std::vector<uint8_t> alb(S * S * 4);
        std::vector<float> hmap(S * S);
        for (uint32_t y = 0; y < S; ++y) {
            for (uint32_t x = 0; x < S; ++x) {
                float u = (float)x / S, v = (float)y / S;
                float r1 = ridgeNoise2D(u * 6.0f + 1.1f, v * 6.0f + 3.2f, 4);
                float f = fbm2D(u * 14.0f, v * 14.0f, 3);
                float val = clampf(0.30f + r1 * 0.34f + f * 0.22f, 0.15f, 0.88f);
                hmap[y*S+x] = val;
                size_t o = (y*S+x)*4;
                alb[o+0] = toU8(val * 0.99f); alb[o+1] = toU8(val * 0.96f); alb[o+2] = toU8(val * 0.93f); alb[o+3] = 255;
            }
        }
        ts.rock = vk.uploadTextureRGBA8(alb.data(), S, S, false, true);
        auto nrm = heightToSobelNormal(hmap, S, S, 3.4f);
        ts.rockNrm = vk.uploadTextureRGBA8(nrm.data(), S, S, false, true);
    }

    // 8) Tree bark + Sobel normal
    {
        const uint32_t S = 128;
        std::vector<uint8_t> alb(S * S * 4);
        std::vector<float> hmap(S * S);
        for (uint32_t y = 0; y < S; ++y) {
            for (uint32_t x = 0; x < S; ++x) {
                float u = (float)x / S, v = (float)y / S;
                float ridge = fbm2D(u * 22.0f, v * 4.5f, 4);
                hmap[y*S+x] = ridge;
                float r = clampf(0.24f + ridge * 0.22f, 0.1f, 0.6f);
                float g = clampf(0.16f + ridge * 0.15f, 0.06f, 0.45f);
                float b = clampf(0.10f + ridge * 0.09f, 0.04f, 0.3f);
                size_t o = (y*S+x)*4;
                alb[o+0] = toU8(r); alb[o+1] = toU8(g); alb[o+2] = toU8(b); alb[o+3] = 255;
            }
        }
        ts.bark = vk.uploadTextureRGBA8(alb.data(), S, S, false, true);
        auto nrm = heightToSobelNormal(hmap, S, S, 3.6f);
        ts.barkNrm = vk.uploadTextureRGBA8(nrm.data(), S, S, false, true);
    }

    ts.fontAtlas = buildFontAtlas(vk);
    return ts;
}

} // namespace apex
