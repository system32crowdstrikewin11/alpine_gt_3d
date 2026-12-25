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
    // High-res 512x192 smooth anti-aliased glyph atlas (exact same 16x4 normalized grid!)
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
                // Crisp rounded-corner threshold while keeping smooth AA halo
                v = smoothstep(0.30f, 0.56f, v);
                buf[(gy + py + 2) * W + (gx + px_)] = v;
            }
        }
    }
    std::vector<uint8_t> out(W * H * 4);
    for (size_t i = 0; i < buf.size(); ++i) {
        uint8_t v = toU8(buf[i]);
        out[i * 4 + 0] = out[i * 4 + 1] = out[i * 4 + 2] = v;
        out[i * 4 + 3] = 255;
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

    // 3) Ultra-Crisp 1024x1024 4-Lane Highway Asphalt + Aggregate + Tar Cracks + Tire Wear + Normal + Roughness
    {
        const uint32_t W = 1024, H = 1024;
        std::vector<uint8_t> alb(W * H * 4);
        std::vector<float> hmap(W * H), rgh(W * H);
        for (uint32_t y = 0; y < H; ++y) {
            float v = (float)y / H;
            for (uint32_t x = 0; x < W; ++x) {
                float u = (float)x / W;
                float grain = hash2((float)x * 0.91f, (float)y * 0.87f);
                float micro = hash2((float)x * 1.73f + 9.2f, (float)y * 1.41f);
                float coarse = fbm2D(u * 14.0f, v * 14.0f, 4);
                float patch = fbm2D(u * 4.0f + 2.7f, v * 6.0f - 1.3f, 3);
                float wear = 0.0f;
                for (float lc : {0.16f, 0.34f, 0.66f, 0.84f}) {
                    float d = std::fabs(u - lc);
                    wear = std::max(wear, std::exp(-d * d * 820.0f) * 0.42f);
                }
                // Subtle damp tire-rut micro-puddles for sunset sky reflections!
                float damp = smoothstep(0.54f, 0.72f, patch) * wear * 1.65f;
                float crackLine = std::fabs(fbm2D(u * 9.0f + 1.1f, v * 9.0f, 3) - 0.5f);
                float crack = (1.0f - smoothstep(0.0025f, 0.0085f, crackLine)) * smoothstep(0.50f, 0.65f, patch) * 0.25f;

                float base = 0.135f + (coarse - 0.5f) * 0.068f + (grain - 0.5f) * 0.055f + (micro - 0.5f) * 0.025f - wear * 0.045f - damp * 0.035f - crack * 0.12f;
                float r = base, g = base * 1.015f, b = base * 1.055f;
                float roughVal = 0.88f - wear * 0.46f - damp * 0.36f + (grain - 0.5f) * 0.10f;
                hmap[y * W + x] = grain * 0.45f + micro * 0.25f + coarse * 0.30f - crack * 0.65f;

                // Subtle grit weathering on lane paint
                float pWear = 0.90f + 0.10f * grain;
                // Double yellow centerline
                if (std::fabs(u - 0.491f) < 0.0052f || std::fabs(u - 0.509f) < 0.0052f) {
                    r = 0.96f * pWear; g = 0.74f * pWear; b = 0.14f * pWear; roughVal = 0.52f;
                }
                // Crisp white dashed lane dividers
                if ((std::fabs(u - 0.25f) < 0.0046f || std::fabs(u - 0.75f) < 0.0046f) && (std::fmod(v * 2.0f, 1.0f) < 0.42f)) {
                    r = 0.94f * pWear; g = 0.95f * pWear; b = 0.97f * pWear; roughVal = 0.54f;
                }
                // Outer solid white shoulder lines + textured rumble strips
                if (std::fabs(u - 0.042f) < 0.0072f || std::fabs(u - 0.958f) < 0.0072f) {
                    r = 0.95f * pWear; g = 0.96f * pWear; b = 0.97f * pWear; roughVal = 0.54f;
                }
                if ((u < 0.032f || u > 0.968f) && std::fmod(v * 26.0f, 1.0f) < 0.45f) {
                    hmap[y * W + x] += 0.45f;
                    r *= 0.74f; g *= 0.74f; b *= 0.76f;
                }
                size_t o = (y * W + x) * 4;
                alb[o+0] = toU8(clampf(r, 0.03f, 1.0f));
                alb[o+1] = toU8(clampf(g, 0.03f, 1.0f));
                alb[o+2] = toU8(clampf(b, 0.03f, 1.0f));
                alb[o+3] = 255;
                rgh[y * W + x] = clampf(roughVal, 0.16f, 0.98f);
            }
        }
        ts.roadAlb = vk.uploadTextureRGBA8(alb.data(), W, H, false, true);
        auto nrm = heightToSobelNormal(hmap, W, H, 2.8f);
        ts.roadNrm = vk.uploadTextureRGBA8(nrm.data(), W, H, false, true);
        ts.roadRgh = uploadGray(vk, rgh, W, H);
    }

    // 4) 512x512 Weathered Concrete + Normal + Roughness
    {
        const uint32_t S = 512;
        std::vector<uint8_t> alb(S * S * 4);
        std::vector<float> hmap(S * S), rgh(S * S);
        for (uint32_t y = 0; y < S; ++y) {
            for (uint32_t x = 0; x < S; ++x) {
                float u = (float)x / S, v = (float)y / S;
                float n = fbm2D(u * 12.0f + 2.1f, v * 12.0f, 4);
                float g = hash2((float)x, (float)y) * 0.085f;
                float seam = (x % 128 < 3 || y % 128 < 3) ? -0.16f : 0.0f;
                float c = clampf(0.54f + (n - 0.5f) * 0.24f + g + seam, 0.18f, 0.88f);
                hmap[y*S+x] = c;
                rgh[y*S+x] = clampf(0.84f + (n - 0.5f) * 0.18f - seam * 0.25f, 0.4f, 0.98f);
                size_t o = (y*S+x)*4;
                alb[o+0] = toU8(c * 1.02f); alb[o+1] = toU8(c * 1.0f); alb[o+2] = toU8(c * 0.95f); alb[o+3] = 255;
            }
        }
        ts.concrete = vk.uploadTextureRGBA8(alb.data(), S, S, false, true);
        auto nrm = heightToSobelNormal(hmap, S, S, 2.8f);
        ts.concreteNrm = vk.uploadTextureRGBA8(nrm.data(), S, S, false, true);
        ts.concreteRgh = uploadGray(vk, rgh, S, S);
    }

    // 5) 256x256 Galvanized Brushed W-Beam Guardrail + Roughness
    {
        const uint32_t S = 256;
        std::vector<uint8_t> alb(S * S * 4);
        std::vector<float> rgh(S * S);
        for (uint32_t y = 0; y < S; ++y) {
            float rib = 0.5f + 0.5f * std::sin((float)y / S * kTwoPi * 2.5f);
            for (uint32_t x = 0; x < S; ++x) {
                float sp = hash2((float)x * 0.7f, (float)y * 0.7f) * 0.10f;
                float bolt = ((x % 128 < 6 && x % 128 > 0) && std::abs((int)y - (int)(S/2)) < 6) ? -0.25f : 0.0f;
                float c = clampf(0.52f + rib * 0.24f + sp + bolt, 0.18f, 0.94f);
                rgh[y*S+x] = clampf(0.28f + sp * 1.6f + (1.0f - rib) * 0.14f, 0.16f, 0.72f);
                size_t o = (y*S+x)*4;
                alb[o+0] = toU8(c * 0.95f); alb[o+1] = toU8(c * 0.98f); alb[o+2] = toU8(c * 1.04f); alb[o+3] = 255;
            }
        }
        ts.guardrail = vk.uploadTextureRGBA8(alb.data(), S, S, false, true);
        ts.guardrailRgh = uploadGray(vk, rgh, S, S);
    }

    // 6) 512x512 Rich Velvety Alpine Meadow Grass (less lime-plastic, deeper moss/clover detail!)
    {
        const uint32_t S = 512;
        std::vector<uint8_t> alb(S * S * 4);
        for (uint32_t y = 0; y < S; ++y) {
            for (uint32_t x = 0; x < S; ++x) {
                float u = (float)x / S, v = (float)y / S;
                float n = fbm2D(u * 14.0f + 7.2f, v * 14.0f - 3.4f, 4);
                float n2 = fbm2D(u * 28.0f - 1.7f, v * 28.0f + 5.1f, 3);
                float bl = hash2((float)x * 1.3f, (float)y * 0.8f);
                float dry = smoothstep(0.55f, 0.82f, n2) * 0.08f;
                float r = clampf(0.18f + n * 0.13f + dry + bl * 0.045f, 0.06f, 0.6f);
                float g = clampf(0.30f + n * 0.19f + dry * 0.55f + bl * 0.05f, 0.12f, 0.72f);
                float b = clampf(0.10f + n * 0.07f + bl * 0.025f, 0.04f, 0.32f);
                size_t o = (y*S+x)*4;
                alb[o+0] = toU8(r); alb[o+1] = toU8(g); alb[o+2] = toU8(b); alb[o+3] = 255;
            }
        }
        ts.terrain = vk.uploadTextureRGBA8(alb.data(), S, S, false, true);
    }

    // 7) 512x512 Striated Alpine Granite Rock + Crisp Sobel Normal
    {
        const uint32_t S = 512;
        std::vector<uint8_t> alb(S * S * 4);
        std::vector<float> hmap(S * S);
        for (uint32_t y = 0; y < S; ++y) {
            for (uint32_t x = 0; x < S; ++x) {
                float u = (float)x / S, v = (float)y / S;
                float r1 = ridgeNoise2D(u * 6.0f + 1.1f, v * 8.0f + 3.2f, 5);
                float f = fbm2D(u * 16.0f, v * 16.0f, 3);
                float strata = 0.06f * std::sin(v * kTwoPi * 7.0f + f * 3.0f);
                float val = clampf(0.28f + r1 * 0.36f + f * 0.22f + strata, 0.12f, 0.88f);
                hmap[y*S+x] = val;
                size_t o = (y*S+x)*4;
                alb[o+0] = toU8(val * 0.99f); alb[o+1] = toU8(val * 0.96f); alb[o+2] = toU8(val * 0.92f); alb[o+3] = 255;
            }
        }
        ts.rock = vk.uploadTextureRGBA8(alb.data(), S, S, false, true);
        auto nrm = heightToSobelNormal(hmap, S, S, 4.0f);
        ts.rockNrm = vk.uploadTextureRGBA8(nrm.data(), S, S, false, true);
    }

    // 8) 256x256 Deeply Furrowed Pine Bark + Sobel Normal
    {
        const uint32_t S = 256;
        std::vector<uint8_t> alb(S * S * 4);
        std::vector<float> hmap(S * S);
        for (uint32_t y = 0; y < S; ++y) {
            for (uint32_t x = 0; x < S; ++x) {
                float u = (float)x / S, v = (float)y / S;
                float ridge = fbm2D(u * 26.0f, v * 5.0f, 4);
                float fine = hash2((float)x * 0.9f, (float)y * 0.4f) * 0.08f;
                hmap[y*S+x] = ridge + fine;
                float r = clampf(0.20f + ridge * 0.20f + fine, 0.08f, 0.55f);
                float g = clampf(0.13f + ridge * 0.13f + fine * 0.7f, 0.05f, 0.40f);
                float b = clampf(0.08f + ridge * 0.08f + fine * 0.5f, 0.03f, 0.28f);
                size_t o = (y*S+x)*4;
                alb[o+0] = toU8(r); alb[o+1] = toU8(g); alb[o+2] = toU8(b); alb[o+3] = 255;
            }
        }
        ts.bark = vk.uploadTextureRGBA8(alb.data(), S, S, false, true);
        auto nrm = heightToSobelNormal(hmap, S, S, 4.2f);
        ts.barkNrm = vk.uploadTextureRGBA8(nrm.data(), S, S, false, true);
    }

    ts.fontAtlas = buildFontAtlas(vk);
    return ts;
}

} // namespace apex
