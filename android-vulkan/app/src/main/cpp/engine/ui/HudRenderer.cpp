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
    const float s = uiScale_;
    x *= s; y *= s; w *= s; h *= s; rad *= s; border *= s;
    UIVertex v0{x,   y,   0,0, col.x,col.y,col.z,col.w, 0,rad,w,h, border,bAlpha,0,0};
    UIVertex v1{x+w, y,   1,0, col.x,col.y,col.z,col.w, 0,rad,w,h, border,bAlpha,0,0};
    UIVertex v2{x+w, y+h, 1,1, col.x,col.y,col.z,col.w, 0,rad,w,h, border,bAlpha,0,0};
    UIVertex v3{x,   y+h, 0,1, col.x,col.y,col.z,col.w, 0,rad,w,h, border,bAlpha,0,0};
    verts_.push_back(v0); verts_.push_back(v1); verts_.push_back(v2);
    verts_.push_back(v0); verts_.push_back(v2); verts_.push_back(v3);
}

void HudRenderer::pushSolidTri(Vec2 a, Vec2 b, Vec2 c, Vec4 col) {
    if (verts_.size() + 3 > maxVerts) return;
    const float s = uiScale_;
    a.x *= s; a.y *= s; b.x *= s; b.y *= s; c.x *= s; c.y *= s;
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
    const float s = uiScale_;
    cx *= s; cy *= s; r *= s;
    UIVertex v0{cx-r, cy-r, -1,-1, col.x,col.y,col.z,col.w, 1,r,r*2,r*2, thickNorm,fillFrac,0,0};
    UIVertex v1{cx+r, cy-r,  1,-1, col.x,col.y,col.z,col.w, 1,r,r*2,r*2, thickNorm,fillFrac,0,0};
    UIVertex v2{cx+r, cy+r,  1, 1, col.x,col.y,col.z,col.w, 1,r,r*2,r*2, thickNorm,fillFrac,0,0};
    UIVertex v3{cx-r, cy+r, -1, 1, col.x,col.y,col.z,col.w, 1,r,r*2,r*2, thickNorm,fillFrac,0,0};
    verts_.push_back(v0); verts_.push_back(v1); verts_.push_back(v2);
    verts_.push_back(v0); verts_.push_back(v2); verts_.push_back(v3);
}

void HudRenderer::pushText(float x, float y, float scale, const char* text, Vec4 col, bool centerX, float boxW) {
    if (!text) return;
    const float s = uiScale_;
    size_t len = std::strlen(text);
    float gw = 6.0f * scale * s, gh = 9.0f * scale * s;
    float totalW = (float)len * gw;
    float sx = centerX ? (x * s + (boxW * s - totalW) * 0.5f) : (x * s);
    float py = y * s;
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
        UIVertex q0{px,    py,    u0,v0, col.x,col.y,col.z,col.w, 2,0,0,0, 0,0,0,0};
        UIVertex q1{px+gw, py,    u1,v0, col.x,col.y,col.z,col.w, 2,0,0,0, 0,0,0,0};
        UIVertex q2{px+gw, py+gh, u1,v1, col.x,col.y,col.z,col.w, 2,0,0,0, 0,0,0,0};
        UIVertex q3{px,    py+gh, u0,v1, col.x,col.y,col.z,col.w, 2,0,0,0, 0,0,0,0};
        verts_.push_back(q0); verts_.push_back(q1); verts_.push_back(q2);
        verts_.push_back(q0); verts_.push_back(q2); verts_.push_back(q3);
    }
}

void HudRenderer::pushButton(float x, float y, float w, float h, const char* label, bool active, UIAction act, int param, Vec4 activeTint) {
    Vec4 bg = active ? activeTint : Vec4{0.06f, 0.08f, 0.13f, 0.72f};
    Vec4 txt = active ? Vec4{0.06f, 0.06f, 0.08f, 1.0f} : Vec4{0.95f, 0.97f, 1.0f, 0.98f};
    if (activeTint.w < 0.5f && active) txt = {0.99f, 0.95f, 0.78f, 1.0f};
    pushRect(x, y, w, h, bg, 9.0f, 1.2f, active ? 0.62f : 0.28f);
    float maxByW = (w - 8.0f) / std::max((float)std::strlen(label) * 6.0f, 6.0f);
    float sc = std::clamp(std::min(h / 20.0f, maxByW), 0.95f, 2.0f);
    pushText(x, y + (h - 9.0f * sc) * 0.5f, sc, label, txt, true, w);
    const float s = uiScale_;
    hits_.push_back({x * s, y * s, w * s, h * s, act, param});
}

void HudRenderer::pushSlider(float x, float y, float w, const char* label, float val, float minV, float maxV, const char* valStr, float* ptr, bool rebuild) {
    pushText(x, y, 1.1f, label, {0.86f, 0.90f, 0.96f, 0.94f});
    pushText(x + w - 58.0f, y, 1.1f, valStr, {0.99f, 0.90f, 0.54f, 1.0f}, false, 0);
    float ty = y + 14.0f, th = 6.0f;
    pushRect(x, ty, w, th, {1,1,1,0.18f}, 3.0f, 0.0f, 0.0f);
    float frac = clampf((val - minV) / std::max(maxV - minV, 1e-4f), 0.0f, 1.0f);
    pushRect(x, ty, std::max(6.0f, w * frac), th, {0.96f,0.62f,0.04f,0.96f}, 3.0f, 0.0f, 0.0f);
    pushRect(x + w * frac - 6.0f, ty - 4.0f, 12.0f, 14.0f, {0.99f,0.94f,0.72f,1.0f}, 6.0f, 1.0f, 0.65f);
    const float s = uiScale_;
    sliders_.push_back({(x - 8.0f) * s, (ty - 11.0f) * s, (w + 16.0f) * s, 28.0f * s, minV, maxV, ptr, rebuild});
}

static void fmtTime(float t, char* buf, size_t sz) {
    int m = (int)(t / 60.0f), s = ((int)t) % 60, ms = (int)(std::fmod(t, 1.0f) * 100.0f);
    std::snprintf(buf, sz, "%02d:%02d.%02d", m, s, ms);
}

void HudRenderer::build(float realW, float realH, const HudSnapshot& hs, const CarState& car,
                        const TrackData& track, const std::vector<TrafficCar>& traffic,
                        FitOptions& fit, TuningParams& tune) {
    verts_.clear();
    hits_.clear();
    touchHits_.clear();
    sliders_.clear();

    // Resolution-independent virtual UI scaling: ~1.2x on 1280x720 desktop, ~2.08x on 2400x1080 phones!
    uiScale_ = clampf(std::min(realW / 1060.0f, realH / 520.0f), 1.0f, 2.5f);
    const float W = realW / uiScale_;
    const float H = realH / uiScale_;
    const float s = uiScale_;

    const char* todNames[] = {"GOLDEN", "DAY", "SUNSET", "BLUE HR"};
    const char* camNames[] = {"CHASE", "HOOD", "ORBIT"};
    const Vec4 glass{0.04f, 0.06f, 0.11f, 0.68f};
    const Vec4 amber{0.96f, 0.62f, 0.04f, 0.94f};
    const Vec4 emerald{0.06f, 0.72f, 0.50f, 0.92f};
    const Vec4 cream{0.99f, 0.90f, 0.54f, 1.0f};
    char buf[128];

    if (hs.gameState == 0) {
        // ---- TITLE SCREEN ----
        pushText(24, 20, 4.4f, "APEX PASS", {0.0f,0.0f,0.0f,0.52f});
        pushText(22, 18, 4.4f, "APEX PASS", {1,1,1,0.99f});
        const char* sub = hs.rtSupported ? "ALPINE GT * HW RT + FSR3 + FG" : (hs.computeSupported ? "ALPINE GT * COMPUTE RT + FSR3 + FG" : "ALPINE HIGHWAY GT * VULKAN ULTRA");
        pushText(25.5f, 63.5f, 1.55f, sub, {0.0f,0.0f,0.0f,0.50f});
        pushText(24, 62, 1.55f, sub, {0.95f,0.97f,1.0f,0.94f});

        if (!hs.garageOpen) {
            std::snprintf(buf, sizeof(buf), "%d FPS", (int)std::round(hs.fps));
            pushRect(W - 96, 18, 78, 30, glass, 8.0f, 1.0f, 0.25f);
            pushText(W - 96, 27, 1.3f, buf, {0.92f,0.95f,0.99f,0.92f}, true, 78);
            pushButton(W - 190, 18, 86, 30, hs.paused ? "RESUME" : "PHOTO", hs.paused, UIAction::TogglePause);
        }

        // Bottom glass config bar (expanded cleanly for RT mode, FSR3 & FG pills)
        float cw = std::min(786.0f, W - 232.0f), ch = 128.0f, cx = 16.0f, cy = H - ch - 16.0f;
        pushRect(cx, cy, cw, ch, {0.03f,0.05f,0.09f,0.74f}, 14.0f, 1.1f, 0.26f);
        pushText(cx + 12, cy + 10, 1.1f, "MODE", {0.72f,0.78f,0.88f,0.88f});
        pushButton(cx + 12, cy + 25, 88, 32, "TIME TRIAL", hs.timeTrial, UIAction::StartRace);
        pushButton(cx + 105, cy + 25, 76, 32, "CRUISE", !hs.timeTrial, UIAction::StartCruise);

        pushText(cx + 190, cy + 10, 1.1f, "SKY ATMOSPHERE", {0.72f,0.78f,0.88f,0.88f});
        for (int ti = 0; ti < 4; ++ti) {
            pushButton(cx + 190 + ti * 70.0f, cy + 25, 65, 32, todNames[ti], hs.todIdx == ti, UIAction::CycleTod, ti);
        }

        pushText(cx + 478, cy + 10, 1.1f, "QUALITY", {0.72f,0.78f,0.88f,0.88f});
        const char* qn[] = {"BAL", "HIGH", "ULT"};
        for (int qi = 0; qi < 3; ++qi) {
            pushButton(cx + 478 + qi * 56.0f, cy + 25, 51, 32, qn[qi], hs.quality == qi, UIAction::SelectQual, qi);
        }
        pushButton(cx + 650, cy + 25, 124, 32, "GARAGE & TUNE", hs.garageOpen, UIAction::ToggleGarage);

        pushText(cx + 12, cy + 68, 1.1f, "FINISH", {0.72f,0.78f,0.88f,0.88f});
        for (int pi = 0; pi < 6; ++pi) {
            Vec3 pc = kCarPaints[pi].base;
            float sx = cx + 12 + pi * 30.0f, sy = cy + 85;
            pushRect(sx, sy, 24, 24, {pc.x,pc.y,pc.z,1.0f}, 12.0f,
                     hs.paintIdx == pi ? 2.5f : 1.0f, hs.paintIdx == pi ? 0.96f : 0.40f);
            hits_.push_back({sx * s, sy * s, 24.0f * s, 24.0f * s, UIAction::SelectPaint, pi});
        }
        const char* rtLbl = hs.rtMode == 1 ? "RT: HW" : (hs.rtMode == 2 ? "RT: CS" : "RT: OFF");
        const char* fsrLbls[] = {"FSR: OFF", "FSR: QUA", "FSR: BAL", "FSR: PRF"};
        pushButton(cx + 198, cy + 78, 86, 34, rtLbl, hs.rtMode > 0, UIAction::ToggleRT, 0, emerald);
        pushButton(cx + 289, cy + 78, 96, 34, fsrLbls[std::clamp(hs.fsrMode, 0, 3)], hs.fsrMode > 0, UIAction::ToggleFSR, 0, emerald);
        pushButton(cx + 390, cy + 78, 80, 34, hs.frameGenOn ? "FG: ON" : "FG: OFF", hs.frameGenOn, UIAction::ToggleFG, 0, emerald);
        pushButton(cx + 475, cy + 78, 86, 34, hs.ssrOn ? "SSR: ON" : "SSR: OFF", hs.ssrOn, UIAction::ToggleSSR, 0, emerald);
        pushButton(cx + 566, cy + 78, 96, 34, hs.cloudsOn ? "CLOUDS" : "NO CLD", hs.cloudsOn, UIAction::ToggleClouds);
        pushButton(cx + 667, cy + 78, 107, 34, hs.bgmMuted ? "BGM OFF" : "BGM ON", !hs.bgmMuted, UIAction::ToggleBgm);

        // Start Driving CTA
        pushButton(W - 208, H - 86, 190, 68, "START DRIVING", true, hs.timeTrial ? UIAction::StartRace : UIAction::StartCruise, 0, amber);
    } else {
        // ---- DRIVING HUD ----
        // Top-left compact stats card (single-line values!)
        pushRect(14, 12, 286, 54, glass, 12.0f, 1.1f, 0.25f);
        if (hs.timeTrial) {
            fmtTime(car.raceTime, buf, sizeof(buf));
            pushText(24, 21, 1.08f, "TIME", {0.72f,0.78f,0.88f,0.88f});
            pushText(24, 36, 1.72f, buf, {1,1,1,1});
            std::snprintf(buf, sizeof(buf), "%d / %d", car.lap, car.maxLap);
            pushText(132, 21, 1.08f, "LAP", {0.72f,0.78f,0.88f,0.88f});
            pushText(132, 36, 1.72f, buf, cream);
            if (car.bestLap > 0.0f) fmtTime(car.bestLap, buf, sizeof(buf));
            else std::strcpy(buf, "--:--.--");
            pushText(202, 21, 1.08f, "BEST", {0.72f,0.78f,0.88f,0.88f});
            pushText(202, 36, 1.72f, buf, {1,1,1,1});
        } else {
            std::snprintf(buf, sizeof(buf), car.combo > 0 ? "X%d" : "-", car.combo);
            pushText(24, 21, 1.08f, "COMBO", {0.72f,0.78f,0.88f,0.88f});
            pushText(24, 36, 1.72f, buf, cream);
            std::snprintf(buf, sizeof(buf), "%d", car.nearMisses);
            pushText(112, 21, 1.08f, "NEAR MISS", {0.72f,0.78f,0.88f,0.88f});
            pushText(112, 36, 1.72f, buf, {1,1,1,1});
            std::snprintf(buf, sizeof(buf), "%d KMH", (int)std::round(car.peakSpeed));
            pushText(202, 21, 1.08f, "PEAK", {0.72f,0.78f,0.88f,0.88f});
            pushText(202, 36, 1.72f, buf, {1,1,1,1});
        }

        // Top-right HUD quick action pills (2 compact rows if needed so zero overlap with stats card!)
        float ax = W - 12.0f;
        auto topBtn = [&](const char* lbl, float bw, bool act, UIAction a, Vec4 tint = {0.96f,0.62f,0.04f,0.88f}, float rowY = 12.0f) {
            ax -= bw + 4.0f;
            pushButton(ax, rowY, bw, 32, lbl, act, a, 0, tint);
        };
        topBtn("MENU", 52, false, UIAction::Menu);
        topBtn(hs.bgmMuted ? "BGM X" : "BGM", 48, !hs.bgmMuted, UIAction::ToggleBgm);
        topBtn(hs.sfxMuted ? "SFX X" : "SFX", 48, !hs.sfxMuted, UIAction::ToggleSfx);
        topBtn(hs.paused ? "PLAY" : "PAUSE", 54, hs.paused, UIAction::TogglePause);
        topBtn("TUNE", 50, hs.garageOpen, UIAction::ToggleGarage);
        topBtn(todNames[hs.todIdx], 64, false, UIAction::CycleTod);
        topBtn(camNames[hs.camMode], 54, false, UIAction::CycleCam);
        topBtn("RST", 40, false, UIAction::Respawn);

        // Compact second row for RT / FSR3 / FG / AO / live FPS badge
        ax = W - 12.0f;
        std::snprintf(buf, sizeof(buf), "%dFPS", (int)std::round(hs.fps));
        ax -= 56.0f;
        pushRect(ax, 48.0f, 52.0f, 28.0f, glass, 8.0f, 1.0f, 0.24f);
        pushText(ax, 57.0f, 1.1f, buf, cream, true, 52.0f);
        const char* rtS = hs.rtMode == 1 ? "RT:HW" : (hs.rtMode == 2 ? "RT:CS" : "RT:0");
        const char* fsrS[] = {"FSR:0", "FSR:Q", "FSR:B", "FSR:P"};
        topBtn(hs.aoOn ? "AO" : "AO X", 44, hs.aoOn, UIAction::ToggleAO, amber, 48.0f);
        topBtn(hs.frameGenOn ? "FG:ON" : "FG:0", 54, hs.frameGenOn, UIAction::ToggleFG, emerald, 48.0f);
        topBtn(fsrS[std::clamp(hs.fsrMode, 0, 3)], 58, hs.fsrMode > 0, UIAction::ToggleFSR, emerald, 48.0f);
        topBtn(rtS, 58, hs.rtMode > 0, UIAction::ToggleRT, emerald, 48.0f);

        // Bottom-left Minimap (cleanly lifted above large touch controls!)
        float liftY = hs.touchVisible ? 98.0f : 16.0f;
        float mmSz = 110.0f, mmX = 16.0f, mmY = H - mmSz - liftY - 22.0f;
        pushRect(mmX, mmY, mmSz, mmSz + 22.0f, glass, 14.0f, 1.1f, 0.24f);
        float minX=1e9f,maxX=-1e9f,minZ=1e9f,maxZ=-1e9f;
        for (const auto& sp : track.samples) {
            minX=std::min(minX,sp.pos.x); maxX=std::max(maxX,sp.pos.x);
            minZ=std::min(minZ,sp.pos.z); maxZ=std::max(maxZ,sp.pos.z);
        }
        float mmSc = (mmSz - 20.0f) / std::max(maxX - minX, maxZ - minZ);
        auto mMap = [&](float x, float z) -> Vec2 {
            return {mmX + mmSz*0.5f + (x - (minX+maxX)*0.5f)*mmSc,
                    mmY + mmSz*0.5f + (z - (minZ+maxZ)*0.5f)*mmSc};
        };
        for (int i = 0; i < kTrackN; i += 6) {
            int j = (i + 6) % kTrackN;
            Vec4 col = track.samples[i].isAnyBridge ? Vec4{0.22f,0.74f,0.97f,0.92f}
                     : (track.samples[i].isTunnel ? Vec4{0.96f,0.62f,0.04f,0.92f} : Vec4{1,1,1,0.42f});
            pushLine(mMap(track.samples[i].pos.x, track.samples[i].pos.z),
                     mMap(track.samples[j].pos.x, track.samples[j].pos.z), 3.4f, col);
        }
        for (const auto& tc : traffic) {
            Vec2 tp = mMap(tc.pos.x, tc.pos.z);
            pushRect(tp.x - 2, tp.y - 2, 4, 4, {0.95f,0.97f,1.0f,0.7f}, 2.0f, 0, 0);
        }
        Vec2 cp = mMap(car.x, car.z);
        pushRect(cp.x - 4, cp.y - 4, 8, 8, amber, 4.0f, 1.0f, 0.92f);
        pushText(mmX, mmY + mmSz + 4.0f, 1.02f, car.landmark, {0.92f,0.95f,1.0f,0.92f}, true, mmSz);

        // Bottom-right Tachometer + Speedometer + Gear + Nitro bar
        float gW = 190.0f, gH = 140.0f, gX = W - gW - 16.0f, gY = H - gH - liftY;
        pushRect(gX, gY, gW, gH, glass, 16.0f, 1.1f, 0.25f);
        pushArc(gX + gW * 0.5f, gY + 69.0f, 59.0f, 0.14f, 1.0f, {1,1,1,0.14f});
        float rpmFrac = clampf(car.rpm / 8800.0f, 0.0f, 1.0f);
        Vec4 arcCol = rpmFrac > 0.82f ? Vec4{0.96f,0.25f,0.37f,1.0f} : (rpmFrac > 0.52f ? amber : Vec4{0.22f,0.74f,0.97f,1.0f});
        pushArc(gX + gW * 0.5f, gY + 69.0f, 59.0f, 0.14f, rpmFrac, arcCol);
        std::snprintf(buf, sizeof(buf), "%d", (int)std::round(car.speed));
        pushText(gX, gY + 42.0f, 4.0f, buf, {1,1,1,1}, true, gW);
        pushText(gX, gY + 80.0f, 1.2f, "KM/H", {0.72f,0.78f,0.88f,0.88f}, true, gW);

        // Gear badge + Nitro bar
        pushRect(gX + 16.0f, gY + 102.0f, 30.0f, 26.0f, {0.96f,0.62f,0.04f,0.24f}, 6.0f, 1.2f, 0.78f);
        pushText(gX + 16.0f, gY + 107.0f, 1.8f, car.gearLabel(), cream, true, 30.0f);
        pushText(gX + 54.0f, gY + 100.0f, 1.02f, "BOOST", {0.74f,0.82f,0.92f,0.82f});
        std::snprintf(buf, sizeof(buf), "%.1fK", car.rpm / 1000.0f);
        pushText(gX + 138.0f, gY + 100.0f, 1.02f, buf, {0.86f,0.90f,0.98f,0.90f});
        pushRect(gX + 54.0f, gY + 116.0f, 120.0f, 10.0f, {1,1,1,0.16f}, 5.0f, 0, 0);
        pushRect(gX + 54.0f, gY + 116.0f, 120.0f * clampf(car.nitro, 0.0f, 1.0f), 10.0f, {0.22f,0.80f,1.0f,0.96f}, 5.0f, 0, 0);

        // Extra-large thumb-friendly Multi-Touch Controls bar (~158px tall on 2400x1080 phones!)
        if (hs.touchVisible) {
            float bh = 76.0f, by = H - bh - 12.0f;
            auto tcBtn = [&](float bx, float width, const char* lbl, bool pressed, int code, Vec4 tint) {
                Vec4 col = pressed ? Vec4{0.96f,0.62f,0.04f,0.86f} : tint;
                pushRect(bx, by, width, bh, col, 18.0f, 1.6f, pressed ? 0.95f : 0.44f);
                float tSc = std::strlen(lbl) == 1 ? 2.8f : 2.15f;
                pushText(bx, by + (bh - 9.0f * tSc) * 0.5f, tSc, lbl, {1,1,1,0.99f}, true, width);
                touchHits_.push_back({bx * s, by * s, width * s, bh * s, UIAction::None, code});
            };
            tcBtn(16.0f, 92.0f, "<", hs.leftPressed, 1, {0.06f,0.08f,0.13f,0.66f});
            tcBtn(120.0f, 92.0f, ">", hs.rightPressed, 2, {0.06f,0.08f,0.13f,0.66f});
            tcBtn(W - 306.0f, 84.0f, "BRK", hs.brkPressed, 3, {0.38f,0.08f,0.12f,0.68f});
            tcBtn(W - 212.0f, 84.0f, "NOS", hs.nosPressed, 4, {0.06f,0.24f,0.42f,0.68f});
            tcBtn(W - 118.0f, 102.0f, "GAS", hs.gasPressed, 5, {0.72f,0.42f,0.04f,0.74f});
        }
    }

    // ---- RESPONSIVE COMPACT 2-COLUMN GARAGE & MANUAL CORRECTION DRAWER (fits cleanly inside VH=520!) ----
    if (hs.garageOpen) {
        float dw = 420.0f, dx = W - dw - 12.0f, dy = 12.0f, dh = H - 24.0f;
        pushRect(dx, dy, dw, dh, {0.04f,0.06f,0.10f,0.92f}, 16.0f, 1.3f, 0.34f);
        pushText(dx + 14, dy + 14, 1.75f, "GARAGE & TUNE", cream);
        pushButton(dx + dw - 74, dy + 10, 62, 28, "CLOSE", false, UIAction::CloseGarage);
        float tabW = (dw - 34.0f) * 0.5f;
        pushButton(dx + 14, dy + 44, tabW, 30, "MODEL & FIT", hs.garageTab == 0, UIAction::TabModel);
        pushButton(dx + 20 + tabW, dy + 44, tabW, 30, "PERF & TUNE", hs.garageTab == 1, UIAction::TabTune);

        if (hs.garageTab == 0) {
            float y = dy + 82.0f;
            pushButton(dx + 14, y, dw - 28, 32, "IMPORT .OBJ / .STL CAR", false, UIAction::PickModel);
            y += 38.0f;
            pushRect(dx + 14, y, dw - 28, 36, {1,1,1,0.06f}, 8.0f, 1.0f, 0.16f);
            std::snprintf(buf, sizeof(buf), "%s (%uT / %dW)", hs.modelName.c_str(), hs.modelTris, hs.modelWheels);
            pushText(dx + 22, y + 7, 1.1f, buf, {1,1,1,0.96f});
            std::snprintf(buf, sizeof(buf), "%.1f X %.1f X %.1f M", hs.modelDims.x, hs.modelDims.y, hs.modelDims.z);
            pushText(dx + 22, y + 21, 1.02f, buf, {0.72f,0.78f,0.88f,0.86f});
            y += 42.0f;
            pushButton(dx + 14, y, dw - 28, 32, hs.corrMode ? "CORRECTION MODE: ON" : "CORRECTION MODE: OFF",
                       hs.corrMode, UIAction::ToggleCorrMode, 0, emerald);
            y += 38.0f;
            pushButton(dx + 14, y, dw - 28, 28, "FLIP FRONT/BACK (180)", false, UIAction::Flip180);
            y += 33.0f;
            float bw3 = (dw - 40.0f) / 3.0f;
            pushButton(dx + 14, y, bw3, 26, "YAW -90", false, UIAction::YawM90);
            pushButton(dx + 20 + bw3, y, bw3, 26, "YAW +90", false, UIAction::YawP90);
            pushButton(dx + 26 + bw3 * 2, y, bw3, 26, "PITCH +90", false, UIAction::PitchP90);
            y += 31.0f;
            pushButton(dx + 14, y, bw3, 26, "ROLL +90", false, UIAction::RollP90);
            pushButton(dx + 20 + bw3, y, bw3, 26, "GROUND", false, UIAction::AutoGround);
            pushButton(dx + 26 + bw3 * 2, y, bw3, 26, "RESET", false, UIAction::ResetAlign);
            y += 34.0f;
            float colW = (dw - 42.0f) * 0.5f, x1 = dx + 14, x2 = dx + 28 + colW;
            std::snprintf(buf, sizeof(buf), "%+.0fD", fit.yawTrim);
            pushSlider(x1, y, colW, "YAW TRIM", fit.yawTrim, -180.0f, 180.0f, buf, &fit.yawTrim, true);
            std::snprintf(buf, sizeof(buf), "%+.1fD", fit.pitchTrim);
            pushSlider(x2, y, colW, "PITCH TRIM", fit.pitchTrim, -15.0f, 15.0f, buf, &fit.pitchTrim, true); y += 34.0f;
            std::snprintf(buf, sizeof(buf), "%+.2fM", fit.offsetX);
            pushSlider(x1, y, colW, "OFFSET X", fit.offsetX, -1.5f, 1.5f, buf, &fit.offsetX, false);
            std::snprintf(buf, sizeof(buf), "%+.2fM", fit.offsetY);
            pushSlider(x2, y, colW, "OFFSET Y", fit.offsetY, -0.6f, 0.8f, buf, &fit.offsetY, false); y += 34.0f;
            std::snprintf(buf, sizeof(buf), "%+.2fM", fit.offsetZ);
            pushSlider(x1, y, colW, "OFFSET Z", fit.offsetZ, -2.0f, 2.0f, buf, &fit.offsetZ, false);
            std::snprintf(buf, sizeof(buf), "%.2fX", fit.scaleMul);
            pushSlider(x2, y, colW, "SCALE", fit.scaleMul, 0.4f, 2.2f, buf, &fit.scaleMul, true); y += 36.0f;
            pushButton(dx + 14, y, tabW, 27, fit.invertWheelSpin ? "INV SPIN: ON" : "INV SPIN: OFF", fit.invertWheelSpin, UIAction::ToggleInvSpin, 0, emerald);
            pushButton(dx + 20 + tabW, y, tabW, 27, fit.swapSteeringAxle ? "SWAP STR: ON" : "SWAP STR: OFF", fit.swapSteeringAxle, UIAction::ToggleSwapSteer, 0, emerald);
            y += 32.0f;
            const char* wml[] = {"WHL: AUTO", "WHL: STOCK", "WHL: MODEL"};
            pushButton(dx + 14, y, tabW, 27, wml[fit.wheelMode % 3], false, UIAction::CycleWheelMode);
            pushButton(dx + 20 + tabW, y, tabW, 27, fit.useSwatchPaint ? "PAINT: SWATCH" : "PAINT: ORIG", fit.useSwatchPaint, UIAction::ToggleSwatchPaint);
            y += 33.0f;
            pushButton(dx + 14, y, dw - 28, 30, "RESTORE STOCK GT", false, UIAction::RestoreStock, 0, {0.72f,0.14f,0.22f,0.80f});
        } else {
            float y = dy + 82.0f;
            float bw3 = (dw - 40.0f) / 3.0f;
            pushButton(dx + 14, y, bw3, 28, "STOCK GT", false, UIAction::PresetStock);
            pushButton(dx + 20 + bw3, y, bw3, 28, "DRIFT", false, UIAction::PresetDrift);
            pushButton(dx + 26 + bw3*2, y, bw3, 28, "HYPER 450", false, UIAction::PresetHyper);
            y += 33.0f;
            pushButton(dx + 14, y, tabW, 28, "ALPINE RALLY", false, UIAction::PresetRally);
            pushButton(dx + 20 + tabW, y, tabW, 28, "CRUISER", false, UIAction::PresetCruiser);
            y += 40.0f;
            float colW = (dw - 42.0f) * 0.5f, x1 = dx + 14, x2 = dx + 28 + colW;
            std::snprintf(buf, sizeof(buf), "%.0f KMH", tune.topSpeed);
            pushSlider(x1, y, colW, "TOP SPEED", tune.topSpeed, 160.0f, 500.0f, buf, &tune.topSpeed, false);
            std::snprintf(buf, sizeof(buf), "%.0f MS2", tune.accel);
            pushSlider(x2, y, colW, "ACCEL", tune.accel, 10.0f, 65.0f, buf, &tune.accel, false); y += 38.0f;
            std::snprintf(buf, sizeof(buf), "%.2fX", tune.nitroThrust);
            pushSlider(x1, y, colW, "NITRO", tune.nitroThrust, 1.1f, 2.8f, buf, &tune.nitroThrust, false);
            std::snprintf(buf, sizeof(buf), "%.0f MS2", tune.brakeForce);
            pushSlider(x2, y, colW, "BRAKING", tune.brakeForce, 15.0f, 70.0f, buf, &tune.brakeForce, false); y += 38.0f;
            std::snprintf(buf, sizeof(buf), "%.2f", tune.steerAgility);
            pushSlider(x1, y, colW, "STEER AGIL", tune.steerAgility, 0.8f, 3.5f, buf, &tune.steerAgility, false);
            std::snprintf(buf, sizeof(buf), "%.1f", tune.grip);
            pushSlider(x2, y, colW, "GRIP", tune.grip, 3.0f, 14.0f, buf, &tune.grip, false); y += 38.0f;
            std::snprintf(buf, sizeof(buf), "%.2fX", tune.driftSlip);
            pushSlider(x1, y, colW, "DRIFT SLIP", tune.driftSlip, 0.8f, 4.5f, buf, &tune.driftSlip, false);
            std::snprintf(buf, sizeof(buf), "%.2fX", tune.suspScale);
            pushSlider(x2, y, colW, "SUSPENSION", tune.suspScale, 0.0f, 2.5f, buf, &tune.suspScale, false); y += 38.0f;
            std::snprintf(buf, sizeof(buf), "%.2fX", tune.enginePitch);
            pushSlider(x1, y, colW, "ENG PITCH", tune.enginePitch, 0.6f, 1.6f, buf, &tune.enginePitch, false);
            std::snprintf(buf, sizeof(buf), "%.2fX", tune.nitroRegen);
            pushSlider(x2, y, colW, "NOS REGEN", tune.nitroRegen, 0.3f, 3.0f, buf, &tune.nitroRegen, false);
        }
    }

    // ---- FINISH MODAL ----
    if (hs.gameState == 2) {
        float mw = 380.0f, mh = 216.0f, mx = (W - mw) * 0.5f, my = (H - mh) * 0.5f;
        pushRect(mx, my, mw, mh, {0.03f,0.05f,0.09f,0.92f}, 20.0f, 1.5f, 0.48f);
        pushText(mx, my + 24, 3.4f, "FINISH!", cream, true, mw);
        fmtTime(car.raceTime, buf, sizeof(buf));
        pushText(mx, my + 78, 2.8f, buf, {1,1,1,1}, true, mw);
        std::snprintf(buf, sizeof(buf), "PEAK SPEED: %d KMH", (int)std::round(car.peakSpeed));
        pushText(mx, my + 116, 1.4f, buf, {0.82f,0.88f,0.96f,0.92f}, true, mw);
        pushButton(mx + 34, my + 150, 146, 44, "RACE AGAIN", true, UIAction::RetryRace);
        pushButton(mx + 200, my + 150, 146, 44, "FREE CRUISE", false, UIAction::FreeCruise);
    }

    // ---- TOAST ----
    if (hs.toastAlpha > 0.02f && !hs.toast.empty()) {
        float tw = std::min(W - 60.0f, (float)hs.toast.size() * 9.8f + 42.0f);
        float tx = (W - tw) * 0.5f, ty = 74.0f;
        pushRect(tx, ty, tw, 34.0f, {0.04f,0.06f,0.10f,0.86f * hs.toastAlpha}, 17.0f, 1.2f, 0.42f * hs.toastAlpha);
        pushText(tx, ty + 11.0f, 1.4f, hs.toast.c_str(), {0.99f,0.92f,0.62f,hs.toastAlpha}, true, tw);
    }
}

} // namespace apex
