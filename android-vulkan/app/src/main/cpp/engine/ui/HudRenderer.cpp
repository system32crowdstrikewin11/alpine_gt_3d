#include "HudRenderer.h"
#include "../scene/VehicleMeshes.h"
#include <cstdio>
#include <cstring>
#include <cctype>
#include <cmath>
#include <algorithm>

namespace apex {

bool HudRenderer::init(VkContext& vk) {
    vertexBuf = vk.createBuffer(sizeof(UIVertex) * maxVerts, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
    verts_.reserve(8192);
    return true;
}

void HudRenderer::destroy(VkContext& vk) {
    vk.destroyBuffer(vertexBuf);
}

void HudRenderer::upload(VkContext& vk) {
    activeVerts = std::min((uint32_t)verts_.size(), maxVerts);
    if (activeVerts > 0 && vertexBuf.mapped) {
        std::memcpy(vertexBuf.mapped, verts_.data(), sizeof(UIVertex) * activeVerts);
    }
}

void HudRenderer::pushRect(float x, float y, float w, float h, Vec4 col, float rad, float border, float bAlpha) {
    if (verts_.size() + 6 > maxVerts) return;
    UIVertex v0{x,   y,   0,0, col.x,col.y,col.z,col.w, 0,rad,w,h, border,bAlpha,0,0};
    UIVertex v1{x+w, y,   1,0, col.x,col.y,col.z,col.w, 0,rad,w,h, border,bAlpha,0,0};
    UIVertex v2{x+w, y+h, 1,1, col.x,col.y,col.z,col.w, 0,rad,w,h, border,bAlpha,0,0};
    UIVertex v3{x,   y+h, 0,1, col.x,col.y,col.z,col.w, 0,rad,w,h, border,bAlpha,0,0};
    verts_.push_back(v0); verts_.push_back(v1); verts_.push_back(v2);
    verts_.push_back(v0); verts_.push_back(v2); verts_.push_back(v3);
}

void HudRenderer::pushSolidTri(Vec2 a, Vec2 b, Vec2 c, Vec4 col) {
    if (verts_.size() + 3 > maxVerts) return;
    verts_.push_back({a.x,a.y,0,0, col.x,col.y,col.z,col.w, 3,0,0,0, 0,0,0,0});
    verts_.push_back({b.x,b.y,0,0, col.x,col.y,col.z,col.w, 3,0,0,0, 0,0,0,0});
    verts_.push_back({c.x,c.y,0,0, col.x,col.y,col.z,col.w, 3,0,0,0, 0,0,0,0});
}

void HudRenderer::pushLine(Vec2 a, Vec2 b, float thick, Vec4 col) {
    float dx = b.x - a.x, dy = b.y - a.y;
    float len = std::hypot(dx, dy);
    if (len < 0.001f) return;
    float nx = -dy / len * thick * 0.5f, ny = dx / len * thick * 0.5f;
    pushSolidTri({a.x+nx,a.y+ny}, {b.x+nx,b.y+ny}, {b.x-nx,b.y-ny}, col);
    pushSolidTri({a.x+nx,a.y+ny}, {b.x-nx,b.y-ny}, {a.x-nx,a.y-ny}, col);
}

void HudRenderer::pushArc(float cx, float cy, float r, float thickNorm, float fillFrac, Vec4 col) {
    if (verts_.size() + 6 > maxVerts) return;
    UIVertex v0{cx-r, cy-r, -1,-1, col.x,col.y,col.z,col.w, 1,r,r*2,r*2, thickNorm,fillFrac,0,0};
    UIVertex v1{cx+r, cy-r,  1,-1, col.x,col.y,col.z,col.w, 1,r,r*2,r*2, thickNorm,fillFrac,0,0};
    UIVertex v2{cx+r, cy+r,  1, 1, col.x,col.y,col.z,col.w, 1,r,r*2,r*2, thickNorm,fillFrac,0,0};
    UIVertex v3{cx-r, cy+r, -1, 1, col.x,col.y,col.z,col.w, 1,r,r*2,r*2, thickNorm,fillFrac,0,0};
    verts_.push_back(v0); verts_.push_back(v1); verts_.push_back(v2);
    verts_.push_back(v0); verts_.push_back(v2); verts_.push_back(v3);
}

void HudRenderer::pushText(float x, float y, float scale, const char* text, Vec4 col, bool centerX, float boxW) {
    if (!text) return;
    size_t len = std::strlen(text);
    float gw = 6.0f * scale, gh = 9.0f * scale;
    float totalW = (float)len * gw;
    float sx = centerX ? (x + (boxW - totalW) * 0.5f) : x;
    for (size_t i = 0; i < len; ++i) {
        if (verts_.size() + 6 > maxVerts) return;
        unsigned char ch = (unsigned char)std::toupper((unsigned char)text[i]);
        if (ch < 32 || ch > 95) ch = ' ';
        int idx = ch - 32;
        float u0 = (float)(idx % 16) / 16.0f;
        float v0 = (float)(idx / 16) / 4.0f;
        float u1 = u0 + (15.0f / 256.0f);
        float v1 = v0 + (23.0f / 96.0f);
        float px = sx + (float)i * gw;
        UIVertex q0{px,    y,    u0,v0, col.x,col.y,col.z,col.w, 2,0,0,0, 0,0,0,0};
        UIVertex q1{px+gw, y,    u1,v0, col.x,col.y,col.z,col.w, 2,0,0,0, 0,0,0,0};
        UIVertex q2{px+gw, y+gh, u1,v1, col.x,col.y,col.z,col.w, 2,0,0,0, 0,0,0,0};
        UIVertex q3{px,    y+gh, u0,v1, col.x,col.y,col.z,col.w, 2,0,0,0, 0,0,0,0};
        verts_.push_back(q0); verts_.push_back(q1); verts_.push_back(q2);
        verts_.push_back(q0); verts_.push_back(q2); verts_.push_back(q3);
    }
}

void HudRenderer::pushButton(float x, float y, float w, float h, const char* label, bool active, UIAction act, int param, Vec4 activeTint) {
    Vec4 bg = active ? activeTint : Vec4{0.06f, 0.08f, 0.13f, 0.68f};
    Vec4 txt = active ? Vec4{0.06f, 0.06f, 0.08f, 1.0f} : Vec4{0.94f, 0.96f, 0.99f, 0.96f};
    if (activeTint.w < 0.5f && active) txt = {0.99f, 0.95f, 0.78f, 1.0f};
    pushRect(x, y, w, h, bg, 9.0f, 1.1f, active ? 0.55f : 0.22f);
    float sc = std::clamp(h / 20.0f, 1.15f, 2.0f);
    pushText(x, y + (h - 9.0f * sc) * 0.5f, sc, label, txt, true, w);
    hits_.push_back({x, y, w, h, act, param});
}

void HudRenderer::pushSlider(float x, float y, float w, const char* label, float val, float minV, float maxV, const char* valStr, float* ptr, bool rebuild) {
    pushText(x, y, 1.25f, label, {0.86f, 0.90f, 0.96f, 0.92f});
    pushText(x + w - 72.0f, y, 1.25f, valStr, {0.99f, 0.90f, 0.54f, 1.0f}, false, 0);
    float ty = y + 17.0f, th = 6.0f;
    pushRect(x, ty, w, th, {1,1,1,0.16f}, 3.0f, 0.0f, 0.0f);
    float frac = clampf((val - minV) / std::max(maxV - minV, 1e-4f), 0.0f, 1.0f);
    pushRect(x, ty, std::max(6.0f, w * frac), th, {0.96f,0.62f,0.04f,0.95f}, 3.0f, 0.0f, 0.0f);
    pushRect(x + w * frac - 6.0f, ty - 4.0f, 12.0f, 14.0f, {0.99f,0.94f,0.72f,1.0f}, 6.0f, 1.0f, 0.6f);
    sliders_.push_back({x - 8.0f, ty - 12.0f, w + 16.0f, 30.0f, minV, maxV, ptr, rebuild});
}

static void fmtTime(float t, char* buf, size_t sz) {
    int m = (int)(t / 60.0f), s = ((int)t) % 60, ms = (int)(std::fmod(t, 1.0f) * 100.0f);
    std::snprintf(buf, sz, "%02d:%02d.%02d", m, s, ms);
}

void HudRenderer::build(float W, float H, const HudSnapshot& hs, const CarState& car,
                        const TrackData& track, const std::vector<TrafficCar>& traffic,
                        FitOptions& fit, TuningParams& tune) {
    verts_.clear();
    hits_.clear();
    touchHits_.clear();
    sliders_.clear();

    const char* todNames[] = {"GOLDEN", "DAY", "SUNSET", "BLUE HR"};
    const char* camNames[] = {"CHASE", "HOOD", "ORBIT"};
    const Vec4 glass{0.04f, 0.06f, 0.10f, 0.62f};
    const Vec4 amber{0.96f, 0.62f, 0.04f, 0.92f};
    const Vec4 emerald{0.06f, 0.72f, 0.50f, 0.90f};
    const Vec4 cream{0.99f, 0.90f, 0.54f, 1.0f};
    char buf[128];

    if (hs.gameState == 0) {
        // ---- TITLE SCREEN ----
        pushText(28, 22, 4.6f, "APEX PASS", {1,1,1,0.98f});
        pushText(30, 68, 1.7f, "ALPINE HIGHWAY GT * VULKAN ENGINE", {0.90f,0.93f,0.98f,0.82f});

        std::snprintf(buf, sizeof(buf), "%d FPS", (int)std::round(hs.fps));
        pushRect(W - 110, 24, 86, 30, glass, 8.0f, 1.0f, 0.2f);
        pushText(W - 110, 33, 1.4f, buf, {0.92f,0.95f,0.99f,0.9f}, true, 86);
        pushButton(W - 210, 24, 92, 30, hs.paused ? "RESUME" : "PHOTO", hs.paused, UIAction::TogglePause);

        // Bottom glass config bar
        float cw = std::min(780.0f, W - 260.0f), ch = 120.0f, cx = 24.0f, cy = H - ch - 24.0f;
        pushRect(cx, cy, cw, ch, {0.03f,0.05f,0.09f,0.68f}, 14.0f, 1.0f, 0.22f);
        pushText(cx + 16, cy + 12, 1.25f, "MODE", {0.72f,0.78f,0.88f,0.85f});
        pushButton(cx + 16, cy + 28, 96, 30, "TIME TRIAL", hs.timeTrial, UIAction::StartRace);
        pushButton(cx + 118, cy + 28, 96, 30, "CRUISE", !hs.timeTrial, UIAction::StartCruise);

        pushText(cx + 228, cy + 12, 1.25f, "SKY ATMOSPHERE", {0.72f,0.78f,0.88f,0.85f});
        for (int ti = 0; ti < 4; ++ti) {
            pushButton(cx + 228 + ti * 78.0f, cy + 28, 72, 30, todNames[ti], hs.todIdx == ti, UIAction::CycleTod, ti);
        }

        pushText(cx + 552, cy + 12, 1.25f, "QUALITY", {0.72f,0.78f,0.88f,0.85f});
        const char* qn[] = {"BAL", "HIGH", "ULT"};
        for (int qi = 0; qi < 3; ++qi) {
            pushButton(cx + 552 + qi * 66.0f, cy + 28, 60, 30, qn[qi], hs.quality == qi, UIAction::SelectQual, qi);
        }

        pushText(cx + 16, cy + 68, 1.25f, "CAR FINISH", {0.72f,0.78f,0.88f,0.85f});
        for (int pi = 0; pi < 6; ++pi) {
            Vec3 pc = kCarPaints[pi].base;
            pushRect(cx + 16 + pi * 34.0f, cy + 84, 26, 24, {pc.x,pc.y,pc.z,1.0f}, 12.0f,
                     hs.paintIdx == pi ? 2.5f : 1.0f, hs.paintIdx == pi ? 0.95f : 0.35f);
            hits_.push_back({cx + 16 + pi * 34.0f, cy + 84, 26, 24, UIAction::SelectPaint, pi});
        }
        pushButton(cx + 240, cy + 76, 128, 32, hs.cloudsOn ? "CLOUDS: ON" : "CLOUDS: OFF", hs.cloudsOn, UIAction::ToggleClouds);
        pushButton(cx + 376, cy + 76, 118, 32, hs.bgmMuted ? "MUSIC: OFF" : "MUSIC: ON", !hs.bgmMuted, UIAction::ToggleBgm);
        pushButton(cx + 502, cy + 76, 152, 32, "GARAGE & TUNE", hs.garageOpen, UIAction::ToggleGarage);

        // Start Driving CTA
        pushButton(W - 224, H - 88, 200, 62, "START DRIVING", true, hs.timeTrial ? UIAction::StartRace : UIAction::StartCruise, 0, amber);
    } else {
        // ---- DRIVING HUD ----
        // Top-left compact stats card (single-line values!)
        pushRect(16, 14, 298, 56, glass, 12.0f, 1.0f, 0.22f);
        if (hs.timeTrial) {
            fmtTime(car.raceTime, buf, sizeof(buf));
            pushText(28, 24, 1.15f, "TIME", {0.72f,0.78f,0.88f,0.85f});
            pushText(28, 41, 1.75f, buf, {1,1,1,1});
            std::snprintf(buf, sizeof(buf), "%d / %d", car.lap, car.maxLap);
            pushText(138, 24, 1.15f, "LAP", {0.72f,0.78f,0.88f,0.85f});
            pushText(138, 41, 1.75f, buf, cream);
            if (car.bestLap > 0.0f) fmtTime(car.bestLap, buf, sizeof(buf));
            else std::strcpy(buf, "--:--.--");
            pushText(212, 24, 1.15f, "BEST", {0.72f,0.78f,0.88f,0.85f});
            pushText(212, 41, 1.75f, buf, {1,1,1,1});
        } else {
            std::snprintf(buf, sizeof(buf), car.combo > 0 ? "X%d" : "-", car.combo);
            pushText(28, 24, 1.15f, "COMBO", {0.72f,0.78f,0.88f,0.85f});
            pushText(28, 41, 1.75f, buf, cream);
            std::snprintf(buf, sizeof(buf), "%d", car.nearMisses);
            pushText(122, 24, 1.15f, "NEAR MISS", {0.72f,0.78f,0.88f,0.85f});
            pushText(122, 41, 1.75f, buf, {1,1,1,1});
            std::snprintf(buf, sizeof(buf), "%d KMH", (int)std::round(car.peakSpeed));
            pushText(212, 24, 1.15f, "PEAK", {0.72f,0.78f,0.88f,0.85f});
            pushText(212, 41, 1.75f, buf, {1,1,1,1});
        }

        // Top-right HUD quick action pills
        float ax = W - 16.0f;
        auto topBtn = [&](const char* lbl, float bw, bool act, UIAction a) {
            ax -= bw + 6.0f;
            pushButton(ax, 14, bw, 32, lbl, act, a);
        };
        topBtn("MENU", 62, false, UIAction::Menu);
        topBtn(hs.bgmMuted ? "BGM X" : "BGM", 62, !hs.bgmMuted, UIAction::ToggleBgm);
        topBtn(hs.sfxMuted ? "SFX X" : "SFX", 62, !hs.sfxMuted, UIAction::ToggleSfx);
        topBtn(hs.paused ? "PLAY" : "PAUSE", 68, hs.paused, UIAction::TogglePause);
        topBtn("TUNE", 62, hs.garageOpen, UIAction::ToggleGarage);
        topBtn(todNames[hs.todIdx], 76, false, UIAction::CycleTod);
        topBtn(camNames[hs.camMode], 68, false, UIAction::CycleCam);
        topBtn(hs.aoOn ? "AO ON" : "AO", 62, hs.aoOn, UIAction::ToggleAO);
        topBtn("RST", 50, false, UIAction::Respawn);

        // Bottom-left Minimap (lifted cleanly above touch controls!)
        float liftY = hs.touchVisible ? 92.0f : 18.0f;
        float mmSz = 114.0f, mmX = 16.0f, mmY = H - mmSz - liftY - 24.0f;
        pushRect(mmX, mmY, mmSz, mmSz + 24.0f, glass, 12.0f, 1.0f, 0.2f);
        float minX=1e9f,maxX=-1e9f,minZ=1e9f,maxZ=-1e9f;
        for (const auto& sp : track.samples) {
            minX=std::min(minX,sp.pos.x); maxX=std::max(maxX,sp.pos.x);
            minZ=std::min(minZ,sp.pos.z); maxZ=std::max(maxZ,sp.pos.z);
        }
        float mmSc = (mmSz - 22.0f) / std::max(maxX - minX, maxZ - minZ);
        auto mMap = [&](float x, float z) -> Vec2 {
            return {mmX + mmSz*0.5f + (x - (minX+maxX)*0.5f)*mmSc,
                    mmY + mmSz*0.5f + (z - (minZ+maxZ)*0.5f)*mmSc};
        };
        for (int i = 0; i < kTrackN; i += 6) {
            int j = (i + 6) % kTrackN;
            Vec4 col = track.samples[i].isAnyBridge ? Vec4{0.22f,0.74f,0.97f,0.9f}
                     : (track.samples[i].isTunnel ? Vec4{0.96f,0.62f,0.04f,0.9f} : Vec4{1,1,1,0.38f});
            pushLine(mMap(track.samples[i].pos.x, track.samples[i].pos.z),
                     mMap(track.samples[j].pos.x, track.samples[j].pos.z), 3.2f, col);
        }
        for (const auto& tc : traffic) {
            Vec2 tp = mMap(tc.pos.x, tc.pos.z);
            pushRect(tp.x - 2, tp.y - 2, 4, 4, {0.95f,0.97f,1.0f,0.65f}, 2.0f, 0, 0);
        }
        Vec2 cp = mMap(car.x, car.z);
        pushRect(cp.x - 4, cp.y - 4, 8, 8, amber, 4.0f, 1.0f, 0.9f);
        pushText(mmX, mmY + mmSz + 5.0f, 1.1f, car.landmark, {0.9f,0.94f,0.99f,0.88f}, true, mmSz);

        // Bottom-right Tachometer + Speedometer + Gear + Nitro bar (lifted above touch controls!)
        float gW = 192.0f, gH = 144.0f, gX = W - gW - 16.0f, gY = H - gH - liftY;
        pushRect(gX, gY, gW, gH, glass, 16.0f, 1.0f, 0.22f);
        pushArc(gX + gW * 0.5f, gY + 72.0f, 62.0f, 0.14f, 1.0f, {1,1,1,0.12f});
        float rpmFrac = clampf(car.rpm / 8800.0f, 0.0f, 1.0f);
        Vec4 arcCol = rpmFrac > 0.82f ? Vec4{0.96f,0.25f,0.37f,1.0f} : (rpmFrac > 0.52f ? amber : Vec4{0.22f,0.74f,0.97f,1.0f});
        pushArc(gX + gW * 0.5f, gY + 72.0f, 62.0f, 0.14f, rpmFrac, arcCol);
        std::snprintf(buf, sizeof(buf), "%d", (int)std::round(car.speed));
        pushText(gX, gY + 46.0f, 4.0f, buf, {1,1,1,1}, true, gW);
        pushText(gX, gY + 84.0f, 1.25f, "KM/H", {0.72f,0.78f,0.88f,0.85f}, true, gW);

        // Gear badge + Nitro bar
        pushRect(gX + 16.0f, gY + 106.0f, 30.0f, 26.0f, {0.96f,0.62f,0.04f,0.22f}, 6.0f, 1.2f, 0.72f);
        pushText(gX + 16.0f, gY + 112.0f, 1.8f, car.gearLabel(), cream, true, 30.0f);
        pushText(gX + 54.0f, gY + 104.0f, 1.05f, "BOOST", {0.74f,0.82f,0.92f,0.75f});
        std::snprintf(buf, sizeof(buf), "%.1fK", car.rpm / 1000.0f);
        pushText(gX + 140.0f, gY + 104.0f, 1.05f, buf, {0.82f,0.88f,0.96f,0.85f});
        pushRect(gX + 54.0f, gY + 120.0f, 122.0f, 10.0f, {1,1,1,0.14f}, 5.0f, 0, 0);
        pushRect(gX + 54.0f, gY + 120.0f, 122.0f * clampf(car.nitro, 0.0f, 1.0f), 10.0f, {0.22f,0.78f,1.0f,0.95f}, 5.0f, 0, 0);

        // Multi-touch controls bar at bottom
        if (hs.touchVisible) {
            float bh = 68.0f, bw = 78.0f, by = H - bh - 12.0f;
            auto tcBtn = [&](float bx, float width, const char* lbl, bool pressed, int code, Vec4 tint) {
                Vec4 col = pressed ? Vec4{0.96f,0.62f,0.04f,0.78f} : tint;
                pushRect(bx, by, width, bh, col, 16.0f, 1.2f, pressed ? 0.9f : 0.35f);
                pushText(bx, by + 24.0f, 2.0f, lbl, {1,1,1,0.98f}, true, width);
                touchHits_.push_back({bx, by, width, bh, UIAction::None, code});
            };
            tcBtn(16.0f, bw, "<", hs.leftPressed, 1, {0.06f,0.08f,0.12f,0.58f});
            tcBtn(104.0f, bw, ">", hs.rightPressed, 2, {0.06f,0.08f,0.12f,0.58f});
            tcBtn(W - 284.0f, 78.0f, "BRK", hs.brkPressed, 3, {0.35f,0.08f,0.12f,0.58f});
            tcBtn(W - 196.0f, 78.0f, "NOS", hs.nosPressed, 4, {0.06f,0.22f,0.38f,0.58f});
            tcBtn(W - 108.0f, 92.0f, "GAS", hs.gasPressed, 5, {0.65f,0.38f,0.04f,0.64f});
        }
    }

    // ---- GARAGE & MANUAL CORRECTION MODE DRAWER ----
    if (hs.garageOpen) {
        float dw = 370.0f, dx = W - dw - 14.0f, dy = 14.0f, dh = H - 28.0f;
        pushRect(dx, dy, dw, dh, {0.04f,0.06f,0.10f,0.90f}, 16.0f, 1.2f, 0.30f);
        pushText(dx + 16, dy + 16, 1.9f, "GARAGE & TUNE", cream);
        pushButton(dx + dw - 76, dy + 12, 62, 28, "CLOSE", false, UIAction::CloseGarage);
        pushButton(dx + 14, dy + 48, 166, 30, "MODEL & FIT", hs.garageTab == 0, UIAction::TabModel);
        pushButton(dx + 188, dy + 48, 166, 30, "PERF & TUNE", hs.garageTab == 1, UIAction::TabTune);

        if (hs.garageTab == 0) {
            float y = dy + 88.0f;
            pushButton(dx + 14, y, dw - 28, 34, "IMPORT .OBJ / .STL CAR", false, UIAction::PickModel);
            y += 42.0f;
            pushRect(dx + 14, y, dw - 28, 44, {1,1,1,0.05f}, 10.0f, 1.0f, 0.14f);
            std::snprintf(buf, sizeof(buf), "%s  (%u TRIS / %dW)", hs.modelName.c_str(), hs.modelTris, hs.modelWheels);
            pushText(dx + 24, y + 10, 1.2f, buf, {1,1,1,0.95f});
            std::snprintf(buf, sizeof(buf), "%.1f X %.1f X %.1f M", hs.modelDims.x, hs.modelDims.y, hs.modelDims.z);
            pushText(dx + 24, y + 26, 1.15f, buf, {0.72f,0.78f,0.88f,0.85f});
            y += 52.0f;
            pushButton(dx + 14, y, dw - 28, 34, hs.corrMode ? "CORRECTION MODE: ON" : "CORRECTION MODE: OFF",
                       hs.corrMode, UIAction::ToggleCorrMode, 0, emerald);
            y += 42.0f;
            pushButton(dx + 14, y, dw - 28, 30, "FLIP FRONT/BACK (180)", false, UIAction::Flip180);
            y += 36.0f;
            float bw3 = (dw - 40.0f) / 3.0f;
            pushButton(dx + 14, y, bw3, 28, "YAW -90", false, UIAction::YawM90);
            pushButton(dx + 20 + bw3, y, bw3, 28, "YAW +90", false, UIAction::YawP90);
            pushButton(dx + 26 + bw3 * 2, y, bw3, 28, "PITCH +90", false, UIAction::PitchP90);
            y += 34.0f;
            pushButton(dx + 14, y, bw3, 28, "ROLL +90", false, UIAction::RollP90);
            pushButton(dx + 20 + bw3, y, bw3, 28, "GROUND", false, UIAction::AutoGround);
            pushButton(dx + 26 + bw3 * 2, y, bw3, 28, "RESET", false, UIAction::ResetAlign);
            y += 38.0f;
            std::snprintf(buf, sizeof(buf), "%+.0f DEG", fit.yawTrim);
            pushSlider(dx + 14, y, dw - 28, "YAW TRIM", fit.yawTrim, -180.0f, 180.0f, buf, &fit.yawTrim, true); y += 36.0f;
            std::snprintf(buf, sizeof(buf), "%+.1f DEG", fit.pitchTrim);
            pushSlider(dx + 14, y, dw - 28, "PITCH TRIM", fit.pitchTrim, -15.0f, 15.0f, buf, &fit.pitchTrim, true); y += 36.0f;
            std::snprintf(buf, sizeof(buf), "%+.2f M", fit.offsetX);
            pushSlider(dx + 14, y, dw - 28, "OFFSET X", fit.offsetX, -1.5f, 1.5f, buf, &fit.offsetX, false); y += 36.0f;
            std::snprintf(buf, sizeof(buf), "%+.2f M", fit.offsetY);
            pushSlider(dx + 14, y, dw - 28, "OFFSET Y (RIDE)", fit.offsetY, -0.6f, 0.8f, buf, &fit.offsetY, false); y += 36.0f;
            std::snprintf(buf, sizeof(buf), "%+.2f M", fit.offsetZ);
            pushSlider(dx + 14, y, dw - 28, "OFFSET Z", fit.offsetZ, -2.0f, 2.0f, buf, &fit.offsetZ, false); y += 36.0f;
            std::snprintf(buf, sizeof(buf), "%.2fX", fit.scaleMul);
            pushSlider(dx + 14, y, dw - 28, "SCALE", fit.scaleMul, 0.4f, 2.2f, buf, &fit.scaleMul, true); y += 38.0f;
            pushButton(dx + 14, y, 166, 28, fit.invertWheelSpin ? "INV SPIN: ON" : "INV SPIN: OFF", fit.invertWheelSpin, UIAction::ToggleInvSpin, 0, emerald);
            pushButton(dx + 188, y, 166, 28, fit.swapSteeringAxle ? "SWAP STEER: ON" : "SWAP STEER: OFF", fit.swapSteeringAxle, UIAction::ToggleSwapSteer, 0, emerald);
            y += 34.0f;
            const char* wml[] = {"WHL: AUTO", "WHL: STOCK", "WHL: MODEL"};
            pushButton(dx + 14, y, 166, 28, wml[fit.wheelMode % 3], false, UIAction::CycleWheelMode);
            pushButton(dx + 188, y, 166, 28, fit.useSwatchPaint ? "PAINT: SWATCH" : "PAINT: ORIG", fit.useSwatchPaint, UIAction::ToggleSwatchPaint);
            y += 34.0f;
            pushButton(dx + 14, y, dw - 28, 30, "RESTORE STOCK GT", false, UIAction::RestoreStock, 0, {0.72f,0.14f,0.22f,0.75f});
        } else {
            float y = dy + 88.0f;
            float bw3 = (dw - 40.0f) / 3.0f;
            pushButton(dx + 14, y, bw3, 28, "STOCK GT", false, UIAction::PresetStock);
            pushButton(dx + 20 + bw3, y, bw3, 28, "DRIFT", false, UIAction::PresetDrift);
            pushButton(dx + 26 + bw3*2, y, bw3, 28, "HYPER 450", false, UIAction::PresetHyper);
            y += 34.0f;
            pushButton(dx + 14, y, 166, 28, "ALPINE RALLY", false, UIAction::PresetRally);
            pushButton(dx + 188, y, 166, 28, "CRUISER", false, UIAction::PresetCruiser);
            y += 42.0f;
            std::snprintf(buf, sizeof(buf), "%.0f KMH", tune.topSpeed);
            pushSlider(dx + 14, y, dw - 28, "TOP SPEED", tune.topSpeed, 160.0f, 500.0f, buf, &tune.topSpeed, false); y += 40.0f;
            std::snprintf(buf, sizeof(buf), "%.0f MS2", tune.accel);
            pushSlider(dx + 14, y, dw - 28, "ACCELERATION", tune.accel, 10.0f, 65.0f, buf, &tune.accel, false); y += 40.0f;
            std::snprintf(buf, sizeof(buf), "%.2fX", tune.nitroThrust);
            pushSlider(dx + 14, y, dw - 28, "NITRO THRUST", tune.nitroThrust, 1.1f, 2.8f, buf, &tune.nitroThrust, false); y += 40.0f;
            std::snprintf(buf, sizeof(buf), "%.0f MS2", tune.brakeForce);
            pushSlider(dx + 14, y, dw - 28, "BRAKING", tune.brakeForce, 15.0f, 70.0f, buf, &tune.brakeForce, false); y += 40.0f;
            std::snprintf(buf, sizeof(buf), "%.2f", tune.steerAgility);
            pushSlider(dx + 14, y, dw - 28, "STEER AGILITY", tune.steerAgility, 0.8f, 3.5f, buf, &tune.steerAgility, false); y += 40.0f;
            std::snprintf(buf, sizeof(buf), "%.1f", tune.grip);
            pushSlider(dx + 14, y, dw - 28, "CORNER GRIP", tune.grip, 3.0f, 14.0f, buf, &tune.grip, false); y += 40.0f;
            std::snprintf(buf, sizeof(buf), "%.2fX", tune.driftSlip);
            pushSlider(dx + 14, y, dw - 28, "DRIFT SLIP", tune.driftSlip, 0.8f, 4.5f, buf, &tune.driftSlip, false); y += 40.0f;
            std::snprintf(buf, sizeof(buf), "%.2fX", tune.suspScale);
            pushSlider(dx + 14, y, dw - 28, "SUSPENSION", tune.suspScale, 0.0f, 2.5f, buf, &tune.suspScale, false); y += 40.0f;
            std::snprintf(buf, sizeof(buf), "%.2fX", tune.enginePitch);
            pushSlider(dx + 14, y, dw - 28, "ENGINE PITCH", tune.enginePitch, 0.6f, 1.6f, buf, &tune.enginePitch, false);
        }
    }

    // ---- FINISH MODAL ----
    if (hs.gameState == 2) {
        float mw = 380.0f, mh = 220.0f, mx = (W - mw) * 0.5f, my = (H - mh) * 0.5f;
        pushRect(mx, my, mw, mh, {0.03f,0.05f,0.09f,0.92f}, 20.0f, 1.5f, 0.45f);
        pushText(mx, my + 24, 3.4f, "FINISH!", cream, true, mw);
        fmtTime(car.raceTime, buf, sizeof(buf));
        pushText(mx, my + 78, 2.8f, buf, {1,1,1,1}, true, mw);
        std::snprintf(buf, sizeof(buf), "PEAK SPEED: %d KMH", (int)std::round(car.peakSpeed));
        pushText(mx, my + 118, 1.4f, buf, {0.8f,0.86f,0.94f,0.9f}, true, mw);
        pushButton(mx + 34, my + 154, 146, 42, "RACE AGAIN", true, UIAction::RetryRace);
        pushButton(mx + 200, my + 154, 146, 42, "FREE CRUISE", false, UIAction::FreeCruise);
    }

    // ---- TOAST ----
    if (hs.toastAlpha > 0.02f && !hs.toast.empty()) {
        float tw = std::min(W - 80.0f, (float)hs.toast.size() * 10.5f + 44.0f);
        float tx = (W - tw) * 0.5f, ty = 86.0f;
        pushRect(tx, ty, tw, 36.0f, {0.04f,0.06f,0.10f,0.84f * hs.toastAlpha}, 18.0f, 1.2f, 0.4f * hs.toastAlpha);
        pushText(tx, ty + 11.0f, 1.45f, hs.toast.c_str(), {0.99f,0.92f,0.62f,hs.toastAlpha}, true, tw);
    }
}

} // namespace apex
