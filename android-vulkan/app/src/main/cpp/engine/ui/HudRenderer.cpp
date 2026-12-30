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

void HudRenderer::pushSatMap(float x, float y, float w, float h, float uC, float vC, float headingRad, float zoomSpan, float rad) {
    float s = uiScale_;
    float x0 = x * s, y0 = y * s, x1 = (x + w) * s, y1 = (y + h) * s;
    Vec4 col{uC, vC, headingRad, zoomSpan};
    Vec4 prm{4.0f, rad * s, w * s, h * s};
    Vec4 ext{2.4f * s, 0.85f, 0.0f, 0.0f};
    UIVertex v0{x0, y0, 0, 0, col.x, col.y, col.z, col.w, prm.x, prm.y, prm.z, prm.w, ext.x, ext.y, ext.z, ext.w};
    UIVertex v1{x1, y0, 1, 0, col.x, col.y, col.z, col.w, prm.x, prm.y, prm.z, prm.w, ext.x, ext.y, ext.z, ext.w};
    UIVertex v2{x1, y1, 1, 1, col.x, col.y, col.z, col.w, prm.x, prm.y, prm.z, prm.w, ext.x, ext.y, ext.z, ext.w};
    UIVertex v3{x0, y1, 0, 1, col.x, col.y, col.z, col.w, prm.x, prm.y, prm.z, prm.w, ext.x, ext.y, ext.z, ext.w};
    verts_.push_back(v0); verts_.push_back(v1); verts_.push_back(v2);
    verts_.push_back(v0); verts_.push_back(v2); verts_.push_back(v3);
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

void HudRenderer::build(float realW, float realH, HudSnapshot& hs, const CarState& car,
                        const TrackData& track, const std::vector<TrafficCar>& traffic,
                        FitOptions& fit, TuningParams& tune, float& resScaleRef) {
    verts_.clear();
    hits_.clear();
    touchHits_.clear();
    sliders_.clear();
    joyRect_ = {};

    // Resolution-independent virtual UI scaling: ~1.2x on 1280x720 desktop, ~2.08x on 2400x1080 phones!
    uiScale_ = clampf(std::min(realW / 1060.0f, realH / 520.0f), 1.0f, 2.5f);
    const float W = realW / uiScale_;
    const float H = realH / uiScale_;
    const float s = uiScale_;

    const char* todNames[] = {"GOLDEN", "DAY", "SUNSET", "BLUE HR"};
    const char* wthNames[] = {"CLEAR", "RAIN", "STORM", "FOG", "SNOW"};
    const char* camNames[] = {"CHASE", "HOOD", "ORBIT"};
    const char* upNames[]  = {"UP:OFF", "UP:FSR3", "UP:SGSR2"};
    const char* grdNames[] = {"GRD:CIN", "GRD:VIV", "GRD:NOI", "GRD:CLR"};
    const char* grdShort[] = {"G:CIN", "G:VIV", "G:NOI", "G:CLR"};
    const char* grdLong[]  = {"GRADE: CINEMA", "GRADE: VIVID", "GRADE: NOIR", "GRADE: CLEAN"};
    const char* locName = kShowcaseSpots[std::clamp(hs.locIdx, 0, kShowcaseCount - 1)].name;
    const Vec4 glass{0.04f, 0.06f, 0.11f, 0.68f};
    const Vec4 amber{0.96f, 0.62f, 0.04f, 0.94f};
    const Vec4 emerald{0.06f, 0.72f, 0.50f, 0.92f};
    const Vec4 cyan{0.16f, 0.70f, 0.95f, 0.92f};
    const Vec4 magenta{0.92f, 0.30f, 0.88f, 0.92f};
    const Vec4 cream{0.99f, 0.90f, 0.54f, 1.0f};
    char buf[128];

    // ---- DEDICATED PHOTO / SCREENSHOT MODE OVERLAY (Normal PNG + Multi-Sample PT Render!) ----
    if (hs.photoMode) {
        if (hs.photoHideUi) {
            pushButton(W - 64.0f, 12.0f, 52.0f, 28.0f, "UI", false, UIAction::PhotoToggleHideUi);
            return;
        }
        pushRect(14, 12, 224, 34, glass, 10.0f, 1.1f, 0.28f);
        pushText(24, 22, 1.35f, "PHOTO MODE", cream);
        if (hs.photoPtRunning) {
            std::snprintf(buf, sizeof(buf), "PT %d/%d", hs.photoPtProgress, hs.photoPtSamples);
            pushText(146, 22, 1.25f, buf, {0.48f, 1.0f, 0.78f, 1.0f});
        }
        pushButton(W - 92.0f, 12.0f, 78.0f, 32.0f, "HIDE UI", false, UIAction::PhotoToggleHideUi);

        float pw = std::min(760.0f, W - 28.0f), ph = 104.0f;
        float px = (W - pw) * 0.5f, py = H - ph - 14.0f;
        pushRect(px, py, pw, ph, {0.03f, 0.05f, 0.09f, 0.84f}, 14.0f, 1.2f, 0.32f);

        float sw = (pw - 52.0f) / 4.0f;
        std::snprintf(buf, sizeof(buf), "%.0fD", hs.photoFovDeg);
        pushSlider(px + 14.0f, py + 12.0f, sw, "FOV", hs.photoFovDeg, 25.0f, 90.0f, buf, &hs.photoFovDeg, false);
        std::snprintf(buf, sizeof(buf), "%.2fX", hs.exposureMul);
        pushSlider(px + 22.0f + sw, py + 12.0f, sw, "EXPOSURE", hs.exposureMul, 0.45f, 1.80f, buf, &hs.exposureMul, false);
        std::snprintf(buf, sizeof(buf), "%.2fX", hs.bloomStrength);
        pushSlider(px + 30.0f + sw * 2.0f, py + 12.0f, sw, "BLOOM", hs.bloomStrength, 0.0f, 1.80f, buf, &hs.bloomStrength, false);
        std::snprintf(buf, sizeof(buf), "%+.0fD", hs.photoRollDeg);
        pushSlider(px + 38.0f + sw * 3.0f, py + 12.0f, sw, "ROLL", hs.photoRollDeg, -30.0f, 30.0f, buf, &hs.photoRollDeg, false);

        float bw = (pw - 58.0f) / 5.0f, by = py + 56.0f;
        pushButton(px + 14.0f, by, bw, 36.0f, "SNAP PNG", true, UIAction::PhotoSnapPng, 0, amber);
        char ptLbl[24];
        if (hs.photoPtRunning) std::snprintf(ptLbl, sizeof(ptLbl), "PT %d/%d", hs.photoPtProgress, hs.photoPtSamples);
        else std::strcpy(ptLbl, "PT RENDER");
        pushButton(px + 21.0f + bw, by, bw, 36.0f, ptLbl, hs.photoPtRunning, UIAction::PhotoStartPt, 0, emerald);
        std::snprintf(buf, sizeof(buf), "SMP: %d", hs.photoPtSamples);
        pushButton(px + 28.0f + bw * 2.0f, by, bw, 36.0f, buf, false, UIAction::PhotoCyclePtSamples, 0, cyan);
        pushButton(px + 35.0f + bw * 3.0f, by, bw, 36.0f, grdShort[std::clamp(hs.gradeMode, 0, 3)], hs.gradeMode != 3, UIAction::CycleGrade, 0, amber);
        pushButton(px + 42.0f + bw * 4.0f, by, bw, 36.0f, "EXIT PHOTO", false, UIAction::ExitPhotoMode, 0, {0.72f,0.14f,0.22f,0.85f});
        if (hs.toastAlpha > 0.02f && !hs.toast.empty()) {
            float tw = std::min(W - 60.0f, (float)hs.toast.size() * 9.8f + 42.0f);
            float tx = (W - tw) * 0.5f, ty = 56.0f;
            pushRect(tx, ty, tw, 32.0f, {0.04f,0.06f,0.10f,0.86f * hs.toastAlpha}, 16.0f, 1.2f, 0.42f * hs.toastAlpha);
            pushText(tx, ty + 10.0f, 1.32f, hs.toast.c_str(), {0.99f,0.92f,0.62f,hs.toastAlpha}, true, tw);
        }
        return;
    }

    if (hs.gameState == 0) {
        // ---- TITLE SCREEN ----
        pushText(24, 20, 4.4f, "APEX PASS", {0.0f,0.0f,0.0f,0.68f});
        pushText(22, 18, 4.4f, "APEX PASS", {1,1,1,0.99f});
        pushRect(18, 57, 294, 22, {0.02f,0.04f,0.08f,0.52f}, 8.0f, 1.0f, 0.22f);
        const char* sub = hs.potatoMode ? "POTATO MODE * LOW-END 60FPS"
                        : (hs.ptSupported ? "PT + VXGI + HIGH-POLY + DRIVER"
                        : (hs.rtSupported ? "HW-RT + VXGI + HIGH-POLY + DRV"
                        : (hs.computeSupported ? "CS-RT + VXGI + HIGH-POLY + DRV" : "VULKAN ULTRA + HIGH-POLY + DRV")));
        pushText(25, 63, 1.34f, sub, {0.0f,0.0f,0.0f,0.65f});
        pushText(24, 62, 1.34f, sub, {0.96f,0.98f,1.0f,0.98f});

        if (!hs.garageOpen) {
            bool showFgFps = hs.fgMult >= 2 && hs.fgCapable;
            float fw = showFgFps ? 108.0f : 78.0f;
            if (showFgFps) {
                std::snprintf(buf, sizeof(buf), "%d/%d FPS", (int)std::round(hs.fps), (int)std::round(hs.baseFps));
            } else {
                std::snprintf(buf, sizeof(buf), "%d FPS", (int)std::round(hs.fps));
            }
            pushRect(W - fw - 18.0f, 18, fw, 30, showFgFps ? Vec4{0.02f,0.10f,0.08f,0.90f} : glass, 8.0f, 1.1f, showFgFps ? 0.55f : 0.25f);
            pushText(W - fw - 18.0f, 27, 1.24f, buf, showFgFps ? Vec4{0.48f,1.0f,0.78f,1.0f} : Vec4{0.92f,0.95f,0.99f,0.94f}, true, fw);
            pushButton(W - fw - 110.0f, 18, 86, 30, "PHOTO", false, UIAction::OpenPhotoMode, 0, cyan);
            // Compact hardware/rendering/multiplayer toggles under top-right controls
            pushButton(W - 76.0f,  54, 58, 26, hs.vrrOn ? "VRR:ON" : "VRR:0", hs.vrrOn, UIAction::ToggleVrr, 0, cyan);
            pushButton(W - 138.0f, 54, 58, 26, hs.vrsOn ? "VRS:ON" : "VRS:0", hs.vrsOn, UIAction::ToggleVrs, 0, emerald);
            pushButton(W - 204.0f, 54, 62, 26, hs.halfResAoRefl ? "AO/R:H" : "AO/R:F", hs.halfResAoRefl, UIAction::ToggleHalfResAoRefl, 0, amber);
            pushButton(W - 268.0f, 54, 60, 26, hs.drsOn ? "DRS:ON" : "DRS:0", hs.drsOn, UIAction::ToggleDrs, 0, cyan);
            pushButton(W - 336.0f, 54, 64, 26, (hs.vxgiReady && hs.vxgiOn && !hs.potatoMode) ? "VXGI:1" : "VXGI:0", hs.vxgiReady && hs.vxgiOn && !hs.potatoMode, UIAction::ToggleVxgi, 0, emerald);
            pushButton(W - 410.0f, 54, 70, 26, grdNames[std::clamp(hs.gradeMode, 0, 3)], hs.gradeMode != 3, UIAction::CycleGrade, 0, amber);
            char mpLbl[24];
            if (hs.netMode != 0) std::snprintf(mpLbl, sizeof(mpLbl), "MP:%d/8", hs.netPlayers);
            else std::strcpy(mpLbl, "MULTI");
            pushButton(W - 486.0f, 54, 72, 26, mpLbl, hs.netMode != 0, UIAction::OpenMulti, 0, magenta);
        }

        if (!hs.garageOpen) {
            float cw = std::min(846.0f, W - 210.0f), ch = 128.0f, cx = 14.0f, cy = H - ch - 14.0f;
            pushRect(cx, cy, cw, ch, {0.03f,0.05f,0.09f,0.76f}, 14.0f, 1.1f, 0.28f);
            pushText(cx + 10, cy + 9, 1.05f, "MODE", {0.72f,0.78f,0.88f,0.88f});
            pushButton(cx + 10, cy + 24, 80, 32, "TIME TRIAL", hs.timeTrial, UIAction::StartRace);
            pushButton(cx + 94, cy + 24, 62, 32, "CRUISE", !hs.timeTrial, UIAction::StartCruise);

            pushText(cx + 164, cy + 9, 1.05f, "SKY", {0.72f,0.78f,0.88f,0.88f});
            for (int ti = 0; ti < 4; ++ti) {
                pushButton(cx + 164 + ti * 60.0f, cy + 24, 56, 32, todNames[ti], hs.todIdx == ti, UIAction::CycleTod, ti);
            }

            pushText(cx + 408, cy + 9, 1.05f, "QUALITY / POTATO", {0.72f,0.78f,0.88f,0.88f});
            pushButton(cx + 408, cy + 24, 56, 32, "POTATO", hs.potatoMode, UIAction::SelectPotato, 0, {0.82f, 0.56f, 0.16f, 0.94f});
            const char* qn[] = {"BAL", "HIGH", "ULT"};
            for (int qi = 0; qi < 3; ++qi) {
                pushButton(cx + 468 + qi * 44.0f, cy + 24, 41, 32, qn[qi], !hs.potatoMode && hs.quality == qi, UIAction::SelectQual, qi);
            }
            pushText(cx + 605, cy + 9, 1.05f, "WEATHER", {0.72f,0.78f,0.88f,0.88f});
            pushButton(cx + 605, cy + 24, 72, 32, wthNames[std::clamp(hs.weatherIdx, 0, 4)], hs.weatherIdx > 0, UIAction::CycleWeather, 0, cyan);
            pushButton(cx + 681, cy + 24, 152, 32, "GARAGE / GFX / DRV", hs.garageOpen, UIAction::ToggleGarage);

            pushText(cx + 10, cy + 66, 1.05f, "FINISH", {0.72f,0.78f,0.88f,0.88f});
            for (int pi = 0; pi < 6; ++pi) {
                Vec3 pc = kCarPaints[pi].base;
                float sx = cx + 10 + pi * 25.0f, sy = cy + 84;
                pushRect(sx, sy, 21, 21, {pc.x,pc.y,pc.z,1.0f}, 10.5f,
                         hs.paintIdx == pi ? 2.5f : 1.0f, hs.paintIdx == pi ? 0.96f : 0.40f);
                hits_.push_back({sx * s, sy * s, 21.0f * s, 21.0f * s, UIAction::SelectPaint, pi});
            }
            const char* rtLbl = hs.potatoMode ? "RT: OFF" : (hs.rtMode == 3 ? "RT: PT" : (hs.rtMode == 1 ? "RT: HW" : (hs.rtMode == 2 ? "RT: CS" : "RT: OFF")));
            char fgLbl[16];
            if (hs.fgMult >= 2) std::snprintf(fgLbl, sizeof(fgLbl), "FG: %dX", hs.fgMult);
            else std::strcpy(fgLbl, "FG: OFF");
            std::snprintf(buf, sizeof(buf), "RES:%d%%", (int)std::round(hs.resScale * 100.0f));
            char locBtn[32];
            std::snprintf(locBtn, sizeof(locBtn), "LOC:%s", locName);
            pushButton(cx + 168, cy + 78, 72, 34, rtLbl, !hs.potatoMode && hs.rtMode > 0, UIAction::ToggleRT, 0, emerald);
            pushButton(cx + 244, cy + 78, 86, 34, upNames[std::clamp(hs.upMode, 0, 2)], hs.upMode > 0, UIAction::CycleUpscaler, 0, emerald);
            pushButton(cx + 334, cy + 78, 78, 34, buf, hs.resScale < 0.99f, UIAction::CycleResScale, 0, cyan);
            pushButton(cx + 416, cy + 78, 72, 34, fgLbl, hs.fgMult >= 2, UIAction::ToggleFG, 0, emerald);
            pushButton(cx + 492, cy + 78, 114, 34, locBtn, hs.locIdx > 0, UIAction::CycleLocation, 0, cyan);
            const char* barrLbl[] = {"BAR:BRK", "BAR:SLD", "BAR:OFF"};
            pushButton(cx + 610, cy + 78, 70, 34, barrLbl[std::clamp(hs.barrierMode, 0, 2)], hs.barrierMode != 1, UIAction::CycleBarrierMode, 0, amber);
            pushButton(cx + 683, cy + 78, 62, 34, hs.cloudsOn && !hs.potatoMode ? "CLOUDS" : "NO CLD", hs.cloudsOn && !hs.potatoMode, UIAction::ToggleClouds);
            pushButton(cx + 748, cy + 78, 42, 34, hs.bgmMuted ? "M X" : "BGM", !hs.bgmMuted, UIAction::ToggleBgm);
            pushButton(cx + 793, cy + 78, 42, 34, hs.sfxMuted ? "S X" : "SFX", !hs.sfxMuted, UIAction::ToggleSfx);

            // Start Driving CTA
            pushButton(W - 188, H - 84, 174, 68, "START DRIVING", true, hs.timeTrial ? UIAction::StartRace : UIAction::StartCruise, 0, amber);
        }
    } else {
        // ---- DRIVING HUD ----
        // Top-left compact stats card (single-line values!)
        pushRect(14, 12, 278, 54, glass, 12.0f, 1.1f, 0.25f);
        if (hs.timeTrial) {
            fmtTime(car.raceTime, buf, sizeof(buf));
            pushText(24, 21, 1.08f, "TIME", {0.72f,0.78f,0.88f,0.88f});
            pushText(24, 36, 1.72f, buf, {1,1,1,1});
            std::snprintf(buf, sizeof(buf), "%d / %d", car.lap, car.maxLap);
            pushText(130, 21, 1.08f, "LAP", {0.72f,0.78f,0.88f,0.88f});
            pushText(130, 36, 1.72f, buf, cream);
            if (car.bestLap > 0.0f) fmtTime(car.bestLap, buf, sizeof(buf));
            else std::strcpy(buf, "--:--.--");
            pushText(198, 21, 1.08f, "BEST", {0.72f,0.78f,0.88f,0.88f});
            pushText(198, 36, 1.72f, buf, {1,1,1,1});
        } else {
            std::snprintf(buf, sizeof(buf), car.combo > 0 ? "X%d" : "-", car.combo);
            pushText(24, 21, 1.08f, "COMBO", {0.72f,0.78f,0.88f,0.88f});
            pushText(24, 36, 1.72f, buf, cream);
            std::snprintf(buf, sizeof(buf), "%d", car.nearMisses);
            pushText(110, 21, 1.08f, "NEAR MISS", {0.72f,0.78f,0.88f,0.88f});
            pushText(110, 36, 1.72f, buf, {1,1,1,1});
            std::snprintf(buf, sizeof(buf), "%d KMH", (int)std::round(car.peakSpeed));
            pushText(198, 21, 1.08f, "PEAK", {0.72f,0.78f,0.88f,0.88f});
            pushText(198, 36, 1.72f, buf, {1,1,1,1});
        }

        // Top-right HUD quick action pills (2 compact rows, generous gap from stats card!)
        float ax = W - 12.0f;
        auto topBtn = [&](const char* lbl, float bw, bool act, UIAction a, Vec4 tint = {0.96f,0.62f,0.04f,0.88f}, float rowY = 12.0f) {
            ax -= bw + 4.0f;
            pushButton(ax, rowY, bw, 31, lbl, act, a, 0, tint);
        };
        topBtn("MENU", 48, false, UIAction::Menu);
        topBtn(hs.bgmMuted ? "M X" : "BGM", 42, !hs.bgmMuted, UIAction::ToggleBgm);
        topBtn(hs.sfxMuted ? "S X" : "SFX", 42, !hs.sfxMuted, UIAction::ToggleSfx);
        topBtn("PHOTO", 52, false, UIAction::OpenPhotoMode, cyan);
        topBtn(hs.jetActive ? "CAR" : "JET", 44, hs.jetActive, UIAction::ToggleJetMode, {0.96f,0.42f,0.14f,0.92f});
        if (hs.jetActive) topBtn(hs.jetGearDown ? "GR:DN" : "GR:UP", 52, hs.jetGearDown, UIAction::ToggleJetGear, amber);
        if (!hs.jetActive) {
            topBtn(hs.onFoot ? "CAR" : "EXIT", 48, hs.onFoot, UIAction::ToggleOnFoot, emerald);
            if (hs.onFoot) {
                topBtn(hs.firstPerson ? "1P" : "3P", 36, hs.firstPerson, UIAction::ToggleFirstPerson, cyan);
                topBtn(kCharLabels[std::clamp(hs.charIdx, 0, kCharCount - 1)], 78, true, UIAction::CycleCharacter, magenta);
            }
        }
        topBtn("TUNE", 46, hs.garageOpen, UIAction::ToggleGarage);
        topBtn(locName, 68, hs.locIdx > 0, UIAction::CycleLocation, cyan);
        topBtn(todNames[hs.todIdx], 56, false, UIAction::CycleTod);
        if (!hs.jetActive) topBtn(camNames[hs.camMode], 50, hs.camMode == 2, UIAction::CycleCam);
        topBtn(hs.navIdx >= 0 ? "GPS:ON" : "GPS", 50, hs.navIdx >= 0, UIAction::CycleNav, magenta);
        topBtn("RST", 36, false, UIAction::Respawn);

        // Compact second row for RT/PT / Upscaler / Res Scale / MFG / Weather / AO / live FPS badge
        ax = W - 12.0f;
        bool showFgFps = hs.fgMult >= 2 && hs.fgCapable;
        float fpsW = showFgFps ? 68.0f : 52.0f;
        if (showFgFps) {
            std::snprintf(buf, sizeof(buf), "%d/%d", (int)std::round(hs.fps), (int)std::round(hs.baseFps));
        } else {
            std::snprintf(buf, sizeof(buf), "%dFPS", (int)std::round(hs.fps));
        }
        ax -= (fpsW + 4.0f);
        pushButton(ax, 47.0f, fpsW, 28.0f, buf, hs.profilerOpen, UIAction::ToggleProfiler, 0,
                   showFgFps ? Vec4{0.20f,0.92f,0.72f,0.95f} : cyan);
        const char* rtS = hs.potatoMode ? "POTATO" : (hs.rtMode == 3 ? "RT:PT" : (hs.rtMode == 1 ? "RT:HW" : (hs.rtMode == 2 ? "RT:CS" : "RT:0")));
        char fgS[16];
        if (hs.fgMult >= 2) std::snprintf(fgS, sizeof(fgS), "FG:%dX", hs.fgMult);
        else std::strcpy(fgS, "FG:0");
        char resS[20];
        std::snprintf(resS, sizeof(resS), "R:%d%%", (int)std::round(hs.resScale * 100.0f));
        char mpS[20];
        if (hs.netMode != 0) std::snprintf(mpS, sizeof(mpS), "MP:%d", hs.netPlayers);
        else std::strcpy(mpS, "MP");
        topBtn(hs.aoOn && !hs.potatoMode ? "AO" : "AO X", 38, hs.aoOn && !hs.potatoMode, UIAction::ToggleAO, amber, 47.0f);
        topBtn(wthNames[std::clamp(hs.weatherIdx, 0, 4)], 56, hs.weatherIdx > 0, UIAction::CycleWeather, cyan, 47.0f);
        topBtn(fgS, 48, hs.fgMult >= 2, UIAction::ToggleFG, emerald, 47.0f);
        topBtn(resS, 50, hs.resScale < 0.99f, UIAction::CycleResScale, cyan, 47.0f);
        topBtn(upNames[std::clamp(hs.upMode, 0, 2)], 68, hs.upMode > 0, UIAction::CycleUpscaler, emerald, 47.0f);
        topBtn(rtS, 56, hs.potatoMode || hs.rtMode > 0, hs.potatoMode ? UIAction::SelectPotato : UIAction::ToggleRT, hs.potatoMode ? amber : emerald, 47.0f);
        topBtn((hs.vxgiReady && hs.vxgiOn && !hs.potatoMode) ? "VX:1" : "VX:0", 46, hs.vxgiReady && hs.vxgiOn && !hs.potatoMode, UIAction::ToggleVxgi, emerald, 47.0f);
        topBtn(grdShort[std::clamp(hs.gradeMode, 0, 3)], 52, hs.gradeMode != 3, UIAction::CycleGrade, amber, 47.0f);
        topBtn(mpS, 46, hs.netMode != 0, UIAction::OpenMulti, magenta, 47.0f);

        // Top-Center Drift Score & Curved Angle Arc HUD (fades in automatically while drifting!)
        if (!hs.jetActive && !hs.onFoot && !hs.garageOpen && car.driftHold > 0.0f && car.driftScore > 25.0f) {
            float fade = clampf(car.driftHold * 1.4f, 0.0f, 1.0f);
            float cx = W * 0.5f, cy = 84.0f;
            Vec4 orange{1.0f, 0.44f, 0.14f, fade};
            Vec4 white{0.97f, 0.98f, 1.0f, fade};

            // Live drift score readout with dark drop-shadow
            std::snprintf(buf, sizeof(buf), "%d", (int)std::round(car.driftScore));
            pushText(cx - 110.0f + 1.5f, cy - 32.0f + 1.5f, 3.0f, buf, {0,0,0,0.72f * fade}, true, 220.0f);
            pushText(cx - 110.0f, cy - 32.0f, 3.0f, buf, orange, true, 220.0f);

            // Curved downward-smiling tick-mark angle arc (-55 deg .. +55 deg)
            const int kSegs = 20;
            const float halfSpan = 96.0f, sag = 15.0f;
            auto arcPt = [&](float t) -> Vec2 {
                return {cx + t * halfSpan, cy + sag * (1.0f - t * t)};
            };
            float normAng = clampf(car.driftAngle / 55.0f, -1.0f, 1.0f);
            for (int i = 0; i < kSegs; ++i) {
                float t0 = -1.0f + 2.0f * (float)i / kSegs;
                float t1 = -1.0f + 2.0f * (float)(i + 1) / kSegs;
                float tm = 0.5f * (t0 + t1);
                bool activeSeg = (normAng >= 0.0f) ? (tm >= 0.0f && tm <= normAng) : (tm <= 0.0f && tm >= normAng);
                Vec4 segCol = activeSeg ? orange : Vec4{1,1,1,0.34f * fade};
                pushLine(arcPt(t0), arcPt(t1), activeSeg ? 3.2f : 2.0f, segCol);
                if (i % 2 == 0) {
                    Vec2 pt = arcPt(t0);
                    float tickH = (i % 4 == 0) ? 7.5f : 4.2f;
                    pushLine({pt.x, pt.y - tickH}, {pt.x, pt.y}, 1.6f, (std::fabs(t0) > 0.78f) ? orange : Vec4{1,1,1,0.68f * fade});
                }
            }
            // Live angle needle + degree readout + x1..x5 multiplier badge
            Vec2 np = arcPt(normAng);
            pushLine({np.x, np.y - 11.0f}, {np.x, np.y + 4.0f}, 3.2f, white);
            std::snprintf(buf, sizeof(buf), "%d DEG", (int)std::round(std::fabs(car.driftAngle)));
            pushText(cx - 56.0f, cy + sag + 5.0f, 1.12f, buf, white);
            pushRect(cx + 12.0f, cy + sag + 2.0f, 44.0f, 17.0f, {0.06f, 0.08f, 0.13f, 0.76f * fade}, 5.0f, 1.0f, 0.35f * fade);
            std::snprintf(buf, sizeof(buf), "X%d", car.driftMult);
            pushText(cx + 12.0f, cy + sag + 5.0f, 1.22f, buf, orange, true, 44.0f);
        }

        // Artificial pitch/roll horizon reticle when flying Fighter Jet!
        if (hs.jetActive && !hs.garageOpen) {
            float hx = W * 0.5f, hy = H * 0.46f;
            float cr = std::cos(-hs.jetRoll), sr = std::sin(-hs.jetRoll);
            float pOff = clampf(hs.jetPitch * 110.0f, -68.0f, 68.0f);
            Vec4 hCol = hs.jetAfterburner ? Vec4{1.0f,0.68f,0.22f,0.75f} : Vec4{0.28f,1.0f,0.58f,0.68f};
            pushLine({hx - 74.0f*cr, hy + pOff - 74.0f*sr}, {hx - 22.0f*cr, hy + pOff - 22.0f*sr}, 2.2f, hCol);
            pushLine({hx + 22.0f*cr, hy + pOff + 22.0f*sr}, {hx + 74.0f*cr, hy + pOff + 74.0f*sr}, 2.2f, hCol);
            pushLine({hx - 12.0f, hy}, {hx + 12.0f, hy}, 2.0f, {1,1,1,0.72f});
            pushLine({hx, hy - 8.0f}, {hx, hy + 8.0f}, 2.0f, {1,1,1,0.72f});
        }

        // Bottom-left GTA 5 Style Rotating Satellite Radar!
        float liftY = hs.touchVisible ? (hs.onFoot ? 16.0f : 98.0f) : 16.0f;
        float mmW = 158.0f, mmH = 104.0f, mmX = 14.0f;
        float mmY = hs.onFoot ? 78.0f : (H - mmH - liftY - 26.0f);
        float rx = hs.radarX, rz = hs.radarZ, rYaw = hs.radarYaw;
        float uC = (rx + kTerrainSpan * 0.5f) / kTerrainSpan;
        float vC = (rz + kTerrainSpan * 0.5f) / kTerrainSpan;
        float zoomSpan = hs.jetActive ? 0.30f : (hs.onFoot ? 0.11f : clampf(0.14f + ((std::fabs(car.speed) * 3.6f) / 320.0f) * 0.10f, 0.14f, 0.24f));
        pushSatMap(mmX, mmY, mmW, mmH, uC, vC, rYaw, zoomSpan, 9.0f);
        pushButton(mmX, mmY, mmW, mmH, "", false, UIAction::ToggleFullMap, 0, {0,0,0,0});
        pushRect(mmX + mmW - 22.0f, mmY + 4.0f, 18.0f, 14.0f, {0.05f,0.08f,0.14f,0.78f}, 4.0f, 0.8f, 0.45f);
        pushText(mmX + mmW - 22.0f, mmY + 6.5f, 0.80f, "+", cyan, true, 18.0f);

        // Transform world (wx, wz) -> heading-up GTA V radar pixel coordinates
        float aspectR = mmW / mmH;
        float worldSpan = zoomSpan * kTerrainSpan;
        float cosY = std::cos(rYaw), sinY = std::sin(rYaw);
        auto worldToRadar = [&](float wx, float wz, Vec2& out) -> bool {
            float dx = wx - rx, dz = wz - rz;
            float fwd = dx * sinY + dz * cosY;
            float rgt = -dx * cosY + dz * sinY;
            float nx = (rgt / worldSpan) / aspectR;
            float ny = -(fwd / worldSpan);
            if (std::fabs(nx) > 0.46f || std::fabs(ny) > 0.46f) return false;
            out = {mmX + (0.5f + nx) * mmW, mmY + (0.5f + ny) * mmH};
            return true;
        };

        // GTA V Purple GPS Route Polyline + Waypoint Pin + Turn Banner + 3D Floating Marker
        if (hs.navIdx >= 0 && hs.navIdx < kShowcaseCount) {
            Vec4 gpsCol{0.76f, 0.28f, 1.0f, 0.96f};
            float distRem = std::fmod((hs.navDir > 0 ? (hs.navDestS - hs.navPlayerS) : (hs.navPlayerS - hs.navDestS)) + track.totalLen, track.totalLen);
            float stepS = 18.0f;
            int nSegs = std::min((int)(distRem / stepS) + 1, 90);
            Vec2 prevPt{}; bool hasPrev = false;
            // Connect player's REAL position straight to route entry (never leaves a gap when off main road!)
            {
                TrackSample joinSp = track.sampleAtS(hs.navPlayerS);
                Vec2 joinPt;
                if (std::hypot(joinSp.pos.x - rx, joinSp.pos.z - rz) > kRoadHalfW + 14.0f &&
                    worldToRadar(joinSp.pos.x, joinSp.pos.z, joinPt)) {
                    pushLine({mmX + mmW * 0.5f, mmY + mmH * 0.5f}, joinPt, 2.8f, {0.32f, 0.90f, 1.0f, 0.90f});
                }
            }
            for (int si = 0; si <= nSegs; ++si) {
                float dNow = std::min((float)si * stepS, distRem);
                float sampleS = std::fmod(hs.navPlayerS + (float)hs.navDir * dNow + track.totalLen, track.totalLen);
                TrackSample tsp = track.sampleAtS(sampleS);
                Vec2 curPt;
                bool inside = worldToRadar(tsp.pos.x, tsp.pos.z, curPt);
                if (inside && hasPrev) pushLine(prevPt, curPt, 3.4f, gpsCol);
                prevPt = curPt; hasPrev = inside;
            }
            Vec2 wpPt;
            if (!worldToRadar(hs.navDestX, hs.navDestZ, wpPt)) {
                float dx = hs.navDestX - rx, dz = hs.navDestZ - rz;
                float fwd = dx * sinY + dz * cosY;
                float rgt = -dx * cosY + dz * sinY;
                float ang = std::atan2(rgt, fwd);
                float ex = clampf(std::sin(ang) * 0.45f, -0.45f, 0.45f);
                float ey = clampf(-std::cos(ang) * 0.43f, -0.43f, 0.43f);
                wpPt = {mmX + (0.5f + ex) * mmW, mmY + (0.5f + ey) * mmH};
            }
            pushRect(wpPt.x - 5.5f, wpPt.y - 5.5f, 11.0f, 11.0f, gpsCol, 5.5f, 1.5f, 1.0f);
            pushRect(wpPt.x - 2.2f, wpPt.y - 2.2f, 4.4f, 4.4f, {1, 1, 1, 1}, 2.2f, 0, 0);

            const char* turnStr = (hs.navDistM < 85.0f) ? "* ARRIVING"
                                : (hs.navTurn == -2 ? "<< SHARP L"
                                : (hs.navTurn == -1 ? "< TURN LEFT"
                                : (hs.navTurn ==  2 ? ">> SHARP R"
                                : (hs.navTurn ==  1 ? "> TURN RIGHT" : "^ STRAIGHT"))));
            float banY = hs.onFoot ? (mmY + mmH + 30.0f) : (mmY - 34.0f);
            pushRect(mmX, banY, mmW, 30.0f, {0.06f, 0.05f, 0.14f, 0.86f}, 8.0f, 1.2f, 0.65f);
            pushText(mmX + 6.0f, banY + 4.0f, 0.96f, turnStr, {0.86f, 0.56f, 1.0f, 1.0f});
            if (hs.navDistM >= 1000.0f) std::snprintf(buf, sizeof(buf), "%.1f KM", hs.navDistM * 0.001f);
            else std::snprintf(buf, sizeof(buf), "%d M", (int)std::round(hs.navDistM));
            pushText(mmX + mmW - 52.0f, banY + 4.0f, 0.96f, buf, amber, true, 48.0f);
            pushText(mmX + 6.0f, banY + 18.0f, 0.86f, kShowcaseSpots[hs.navIdx].name, {0.92f, 0.95f, 1.0f, 0.90f});

            if (hs.navScrVis) {
                float wx = hs.navScrX * W, wy = hs.navScrY * H;
                pushRect(wx - 46.0f, wy - 36.0f, 92.0f, 24.0f, {0.08f, 0.05f, 0.16f, 0.78f}, 8.0f, 1.2f, 0.75f);
                pushText(wx - 46.0f, wy - 32.0f, 0.88f, buf, {0.90f, 0.62f, 1.0f, 1.0f}, true, 92.0f);
                pushText(wx - 46.0f, wy - 21.0f, 0.76f, kShowcaseSpots[hs.navIdx].name, {1, 1, 1, 0.88f}, true, 92.0f);
                pushLine({wx - 8.0f, wy - 8.0f}, {wx, wy + 2.0f}, 2.6f, gpsCol);
                pushLine({wx + 8.0f, wy - 8.0f}, {wx, wy + 2.0f}, 2.6f, gpsCol);
            }
        }
        // Traffic dots, Multiplayer peers & Parked SU7 Ultra blip (gold!) when on-foot
        Vec2 bp;
        for (const auto& tc : traffic) {
            if (worldToRadar(tc.pos.x, tc.pos.z, bp))
                pushRect(bp.x - 2.2f, bp.y - 2.2f, 4.4f, 4.4f, {0.96f, 0.98f, 1.0f, 0.85f}, 2.2f, 0, 0);
        }
        for (const auto& np : hs.netPeers) {
            if (worldToRadar(np.x, np.z, bp))
                pushRect(bp.x - 3.5f, bp.y - 3.5f, 7.0f, 7.0f, {0.20f, 0.94f, 1.0f, 1.0f}, 3.5f, 1.0f, 0.95f);
        }
        if (worldToRadar(hs.trainX, hs.trainZ, bp)) {
            pushRect(bp.x - 4.0f, bp.y - 4.0f, 8.0f, 8.0f, {0.95f, 0.22f, 0.26f, 0.96f}, 2.0f, 1.0f, 0.95f);
        }
        if (hs.onFoot && worldToRadar(car.x, car.z, bp)) {
            pushRect(bp.x - 4.5f, bp.y - 4.5f, 9.0f, 9.0f, amber, 3.0f, 1.2f, 0.95f);
        }
        // Rotating North (N) badge riding on radar rim
        {
            float nAng = std::atan2(sinY, -cosY);
            float nx = clampf(std::sin(nAng) * 0.44f, -0.44f, 0.44f);
            float ny = clampf(-std::cos(nAng) * 0.42f, -0.42f, 0.42f);
            float bx = mmX + (0.5f + nx) * mmW, by = mmY + (0.5f + ny) * mmH;
            pushRect(bx - 7.5f, by - 7.5f, 15.0f, 15.0f, {0.06f, 0.08f, 0.12f, 0.92f}, 7.5f, 1.0f, 0.65f);
            pushText(bx - 7.5f, by - 4.2f, 0.95f, "N", {1.0f, 0.96f, 0.88f, 1.0f}, true, 15.0f);
        }
        // Center Player Directional Arrow (pointing UP since radar rotates heading-up!)
        {
            float px = mmX + mmW * 0.5f, py = mmY + mmH * 0.5f;
            pushLine({px, py - 6.5f}, {px - 4.8f, py + 4.8f}, 2.4f, {1, 1, 1, 0.98f});
            pushLine({px, py - 6.5f}, {px + 4.8f, py + 4.8f}, 2.4f, {1, 1, 1, 0.98f});
            pushLine({px - 4.2f, py + 4.0f}, {px, py + 1.8f}, 2.2f, amber);
            pushLine({px + 4.2f, py + 4.0f}, {px, py + 1.8f}, 2.2f, amber);
        }
        // GTA V Status Bars (Health green + Stamina/Boost cyan) + Landmark Strip underneath
        pushRect(mmX, mmY + mmH + 3.0f, mmW * 0.49f, 5.5f, {0.22f, 0.78f, 0.36f, 0.92f}, 2.5f, 0, 0);
        float secFill = hs.onFoot ? (hs.nosPressed ? 0.65f : 1.0f) : clampf(car.nitro, 0.0f, 1.0f);
        pushRect(mmX + mmW * 0.51f, mmY + mmH + 3.0f, mmW * 0.49f, 5.5f, {0.08f, 0.14f, 0.20f, 0.72f}, 2.5f, 0, 0);
        pushRect(mmX + mmW * 0.51f, mmY + mmH + 3.0f, mmW * 0.49f * secFill, 5.5f, cyan, 2.5f, 0, 0);
        pushRect(mmX, mmY + mmH + 10.5f, mmW, 15.5f, {0.05f, 0.07f, 0.11f, 0.72f}, 4.0f, 0.8f, 0.22f);
        pushText(mmX, mmY + mmH + 13.5f, 0.94f, hs.jetActive ? "AIRSPACE" : car.landmark, {0.92f, 0.96f, 1.0f, 0.94f}, true, mmW);

        // Bottom-right Tachometer + Speedometer + Gear + Nitro bar (OR Fighter Jet Avionics OR ON-FOOT badge!)
        float gW = 190.0f, gH = 140.0f, gX = W - gW - 16.0f, gY = H - gH - liftY;
        if (!hs.onFoot) pushRect(gX, gY, gW, gH, glass, 16.0f, 1.1f, 0.25f);
        if (hs.jetActive) {
            std::snprintf(buf, sizeof(buf), "%d", (int)std::round(hs.jetSpeedKmh));
            pushText(gX, gY + 18.0f, 3.6f, buf, {1,1,1,1}, true, gW);
            std::snprintf(buf, sizeof(buf), "KM/H  M%.2f", hs.jetMach);
            pushText(gX, gY + 52.0f, 1.15f, buf, hs.jetMach >= 1.0f ? amber : cyan, true, gW);
            std::snprintf(buf, sizeof(buf), "ALT %dM", (int)std::round(hs.jetAltAgl));
            pushText(gX + 16.0f, gY + 76.0f, 1.25f, buf, {0.58f,1.0f,0.74f,1.0f});
            pushText(gX + 118.0f, gY + 76.0f, 1.15f, hs.jetGearDown ? "GR:DN" : "GR:UP", hs.jetGearDown ? amber : cream);
            pushText(gX + 16.0f, gY + 100.0f, 1.02f, hs.jetAfterburner ? "BURNER" : "THROTTLE", hs.jetAfterburner ? Vec4{1.0f,0.48f,0.16f,1.0f} : Vec4{0.74f,0.82f,0.92f,0.86f});
            std::snprintf(buf, sizeof(buf), "%d%%", (int)std::round(hs.jetThrottle * 100.0f));
            pushText(gX + 138.0f, gY + 100.0f, 1.02f, buf, cream);
            pushRect(gX + 16.0f, gY + 116.0f, 158.0f, 10.0f, {1,1,1,0.16f}, 5.0f, 0, 0);
            pushRect(gX + 16.0f, gY + 116.0f, 158.0f * clampf(hs.jetThrottle, 0.0f, 1.0f), 10.0f,
                     hs.jetAfterburner ? Vec4{1.0f,0.46f,0.14f,0.98f} : Vec4{0.22f,0.82f,1.0f,0.96f}, 5.0f, 0, 0);
        } else if (hs.onFoot) {
        } else {
            pushArc(gX + gW * 0.5f, gY + 69.0f, 59.0f, 0.14f, 1.0f, {1,1,1,0.14f});
            float rpmFrac = clampf(car.rpm / 8800.0f, 0.0f, 1.0f);
            Vec4 arcCol = rpmFrac > 0.82f ? Vec4{0.96f,0.25f,0.37f,1.0f} : (rpmFrac > 0.52f ? amber : Vec4{0.22f,0.74f,0.97f,1.0f});
            pushArc(gX + gW * 0.5f, gY + 69.0f, 59.0f, 0.14f, rpmFrac, arcCol);
            std::snprintf(buf, sizeof(buf), "%d", (int)std::round(car.speed));
            pushText(gX, gY + 42.0f, 4.0f, buf, {1,1,1,1}, true, gW);
            pushText(gX, gY + 80.0f, 1.2f, "KM/H", {0.72f,0.78f,0.88f,0.88f}, true, gW);

            pushRect(gX + 16.0f, gY + 102.0f, 30.0f, 26.0f, {0.96f,0.62f,0.04f,0.24f}, 6.0f, 1.2f, 0.78f);
            pushText(gX + 16.0f, gY + 107.0f, 1.8f, car.gearLabel(), cream, true, 30.0f);
            pushText(gX + 54.0f, gY + 100.0f, 1.02f, car.lockedBrakes ? "LOCKUP" : "BOOST", car.lockedBrakes ? Vec4{1.0f,0.42f,0.32f,1.0f} : Vec4{0.74f,0.82f,0.92f,0.82f});
            std::snprintf(buf, sizeof(buf), "%.1fK", car.rpm / 1000.0f);
            pushText(gX + 138.0f, gY + 100.0f, 1.02f, buf, {0.86f,0.90f,0.98f,0.90f});
            pushRect(gX + 54.0f, gY + 116.0f, 120.0f, 10.0f, {1,1,1,0.16f}, 5.0f, 0, 0);
            pushRect(gX + 54.0f, gY + 116.0f, 120.0f * clampf(car.nitro, 0.0f, 1.0f), 10.0f, {0.22f,0.80f,1.0f,0.96f}, 5.0f, 0, 0);
        }

        // Extra-large thumb-friendly Multi-Touch Controls bar
        if (hs.touchVisible) {
            float bh = 76.0f, by = H - bh - 12.0f;
            auto tcBtn = [&](float bx, float width, const char* lbl, bool pressed, int code, Vec4 tint) {
                Vec4 col = pressed ? Vec4{0.96f,0.62f,0.04f,0.86f} : tint;
                pushRect(bx, by, width, bh, col, 18.0f, 1.6f, pressed ? 0.95f : 0.44f);
                float tSc = std::strlen(lbl) == 1 ? 2.8f : 1.95f;
                pushText(bx, by + (bh - 9.0f * tSc) * 0.5f, tSc, lbl, {1,1,1,0.99f}, true, width);
                touchHits_.push_back({bx * s, by * s, width * s, bh * s, UIAction::None, code});
            };
            if (hs.onFoot) {
                // BIG, DRIFT-FREE 360-DEGREE VIRTUAL JOYSTICK ON BOTTOM-LEFT!
                float jR = 74.0f, jCx = 98.0f, jCy = H - 94.0f;
                bool jAct = std::hypot(hs.joyX, hs.joyY) > 0.06f;
                pushRect(jCx - jR, jCy - jR, jR * 2.0f, jR * 2.0f, {0.04f, 0.07f, 0.13f, 0.58f}, jR, 2.2f, jAct ? 0.78f : 0.40f);
                pushRect(jCx - 42.0f, jCy - 42.0f, 84.0f, 84.0f, {1.0f, 1.0f, 1.0f, 0.04f}, 42.0f, 1.0f, 0.16f);
                // Subtle cardinal guide ticks
                pushLine({jCx, jCy - jR + 7.0f}, {jCx, jCy - jR + 15.0f}, 1.8f, {1,1,1,0.32f});
                pushLine({jCx, jCy + jR - 15.0f}, {jCx, jCy + jR - 7.0f}, 1.8f, {1,1,1,0.32f});
                pushLine({jCx - jR + 7.0f, jCy}, {jCx - jR + 15.0f, jCy}, 1.8f, {1,1,1,0.32f});
                pushLine({jCx + jR - 15.0f, jCy}, {jCx + jR - 7.0f, jCy}, 1.8f, {1,1,1,0.32f});
                float kR = 30.0f;
                float kx = jCx + clampf(hs.joyX, -1.0f, 1.0f) * (jR - kR + 6.0f);
                float ky = jCy + clampf(hs.joyY, -1.0f, 1.0f) * (jR - kR + 6.0f);
                pushRect(kx - kR, ky - kR, kR * 2.0f, kR * 2.0f,
                         jAct ? Vec4{0.96f, 0.62f, 0.04f, 0.92f} : Vec4{0.82f, 0.90f, 1.0f, 0.48f},
                         kR, 2.0f, jAct ? 0.98f : 0.60f);
                joyRect_ = {jCx * s, jCy * s, jR * s, true};
                // Right-hand JMP & RUN buttons cleanly on bottom-right!
                tcBtn(W - 216.0f, 92.0f, "JMP", hs.brkPressed, 3, {0.14f,0.36f,0.24f,0.76f});
                tcBtn(W - 114.0f, 98.0f, "RUN", hs.nosPressed, 4, {0.08f,0.28f,0.48f,0.78f});
            } else if (hs.jetActive) {
                tcBtn(16.0f, 92.0f, "<", hs.leftPressed, 1, {0.06f,0.08f,0.13f,0.66f});
                tcBtn(120.0f, 92.0f, ">", hs.rightPressed, 2, {0.06f,0.08f,0.13f,0.66f});
                tcBtn(224.0f, 76.0f, "UP", hs.upPressed, 7, {0.08f,0.22f,0.34f,0.70f});
                tcBtn(308.0f, 76.0f, "DN", hs.dnPressed, 6, {0.08f,0.22f,0.34f,0.70f});
                tcBtn(W - 306.0f, 84.0f, "BRK", hs.brkPressed, 3, {0.38f,0.08f,0.12f,0.68f});
                tcBtn(W - 212.0f, 84.0f, "AB", hs.nosPressed, 4, {0.52f,0.18f,0.04f,0.74f});
                tcBtn(W - 118.0f, 102.0f, "THR", hs.gasPressed, 5, {0.06f,0.34f,0.48f,0.76f});
            } else {
                tcBtn(16.0f, 92.0f, "<", hs.leftPressed, 1, {0.06f,0.08f,0.13f,0.66f});
                tcBtn(120.0f, 92.0f, ">", hs.rightPressed, 2, {0.06f,0.08f,0.13f,0.66f});
                tcBtn(W - 306.0f, 84.0f, "BRK", hs.brkPressed, 3, {0.38f,0.08f,0.12f,0.68f});
                tcBtn(W - 212.0f, 84.0f, "NOS", hs.nosPressed, 4, {0.06f,0.24f,0.42f,0.68f});
                tcBtn(W - 118.0f, 102.0f, "GAS", hs.gasPressed, 5, {0.72f,0.42f,0.04f,0.74f});
            }
        }
    }

    // ---- RESPONSIVE 4-TAB GARAGE, TUNING, CUSTOM GFX/DRIVER & MULTIPLAYER DRAWER ----
    if (hs.garageOpen) {
        float dw = 438.0f, dx = W - dw - 12.0f, dy = 10.0f, dh = H - 20.0f;
        pushRect(dx, dy, dw, dh, {0.04f,0.06f,0.10f,0.93f}, 16.0f, 1.3f, 0.34f);
        pushText(dx + 14, dy + 12, 1.65f, "GARAGE * GFX * DRIVER", cream);
        pushButton(dx + dw - 74, dy + 8, 62, 26, "CLOSE", false, UIAction::CloseGarage);
        float tabW = (dw - 34.0f) * 0.5f;
        float tabW4 = (dw - 46.0f) * 0.25f;
        pushButton(dx + 14, dy + 40, tabW4, 27, "MODEL", hs.garageTab == 0, UIAction::TabModel);
        pushButton(dx + 20 + tabW4, dy + 40, tabW4, 27, "TUNE", hs.garageTab == 1, UIAction::TabTune);
        pushButton(dx + 26 + tabW4 * 2.0f, dy + 40, tabW4, 27, "GFX/DRV", hs.garageTab == 2, UIAction::TabGfx, 0, cyan);
        pushButton(dx + 32 + tabW4 * 3.0f, dy + 40, tabW4, 27, hs.netMode != 0 ? "MULTI*" : "MULTI", hs.garageTab == 3, UIAction::TabMulti, 0, magenta);

        if (hs.garageTab == 0) {
            float y = dy + 76.0f;
            pushButton(dx + 14, y, dw - 28, 30, "IMPORT .GLB/.GLTF/.OBJ/.STL", false, UIAction::PickModel);
            y += 36.0f;
            pushRect(dx + 14, y, dw - 28, 36, {1,1,1,0.06f}, 8.0f, 1.0f, 0.16f);
            std::snprintf(buf, sizeof(buf), "%s (%uT / %dW)", hs.modelName.c_str(), hs.modelTris, hs.modelWheels);
            pushText(dx + 22, y + 7, 1.08f, buf, {1,1,1,0.96f});
            std::snprintf(buf, sizeof(buf), "%.1f X %.1f X %.1f M", hs.modelDims.x, hs.modelDims.y, hs.modelDims.z);
            pushText(dx + 22, y + 21, 1.00f, buf, {0.72f,0.78f,0.88f,0.86f});
            y += 42.0f;
            pushButton(dx + 14, y, dw - 28, 30, hs.corrMode ? "CORRECTION MODE: ON" : "CORRECTION MODE: OFF",
                       hs.corrMode, UIAction::ToggleCorrMode, 0, emerald);
            y += 36.0f;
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
            pushButton(dx + 14, y, dw - 28, 29, "RESTORE STOCK GT", false, UIAction::RestoreStock, 0, {0.72f,0.14f,0.22f,0.80f});
        } else if (hs.garageTab == 1) {
            float y = dy + 74.0f;
            float bw3 = (dw - 40.0f) / 3.0f;
            pushButton(dx + 14, y, bw3, 25, "STOCK GT", false, UIAction::PresetStock);
            pushButton(dx + 20 + bw3, y, bw3, 25, "DRIFT", false, UIAction::PresetDrift);
            pushButton(dx + 26 + bw3*2, y, bw3, 25, "HYPER 450", false, UIAction::PresetHyper);
            y += 29.0f;
            pushButton(dx + 14, y, tabW, 25, "ALPINE RALLY", false, UIAction::PresetRally);
            pushButton(dx + 20 + tabW, y, tabW, 25, "CRUISER", false, UIAction::PresetCruiser);
            y += 31.0f;
            float colW = (dw - 42.0f) * 0.5f, x1 = dx + 14, x2 = dx + 28 + colW;
            std::snprintf(buf, sizeof(buf), "%.0f KMH", tune.topSpeed);
            pushSlider(x1, y, colW, "TOP SPEED", tune.topSpeed, 160.0f, 500.0f, buf, &tune.topSpeed, false);
            std::snprintf(buf, sizeof(buf), "%.0f MS2", tune.accel);
            pushSlider(x2, y, colW, "ACCEL", tune.accel, 10.0f, 65.0f, buf, &tune.accel, false); y += 30.0f;
            std::snprintf(buf, sizeof(buf), "%.2fX", tune.nitroThrust);
            pushSlider(x1, y, colW, "NITRO", tune.nitroThrust, 1.1f, 2.8f, buf, &tune.nitroThrust, false);
            std::snprintf(buf, sizeof(buf), "%.0f MS2", tune.brakeForce);
            pushSlider(x2, y, colW, "BRAKING", tune.brakeForce, 15.0f, 70.0f, buf, &tune.brakeForce, false); y += 30.0f;
            std::snprintf(buf, sizeof(buf), "%.2f", tune.steerAgility);
            pushSlider(x1, y, colW, "STEER AGIL", tune.steerAgility, 0.8f, 3.5f, buf, &tune.steerAgility, false);
            std::snprintf(buf, sizeof(buf), "%.1f", tune.grip);
            pushSlider(x2, y, colW, "GRIP", tune.grip, 3.0f, 14.0f, buf, &tune.grip, false); y += 30.0f;
            std::snprintf(buf, sizeof(buf), "%.2fX", tune.driftSlip);
            pushSlider(x1, y, colW, "DRIFT SLIP", tune.driftSlip, 0.8f, 4.5f, buf, &tune.driftSlip, false);
            std::snprintf(buf, sizeof(buf), "%.2fX", tune.suspScale);
            pushSlider(x2, y, colW, "SUSPENSION", tune.suspScale, 0.0f, 2.5f, buf, &tune.suspScale, false); y += 30.0f;
            std::snprintf(buf, sizeof(buf), "%.2fX", tune.enginePitch);
            pushSlider(x1, y, colW, "ENG PITCH", tune.enginePitch, 0.6f, 1.6f, buf, &tune.enginePitch, false);
            std::snprintf(buf, sizeof(buf), "%.2fX", tune.nitroRegen);
            pushSlider(x2, y, colW, "NOS REGEN", tune.nitroRegen, 0.3f, 3.0f, buf, &tune.nitroRegen, false); y += 30.0f;
            std::snprintf(buf, sizeof(buf), "%d%%", (int)std::round(resScaleRef * 100.0f));
            pushSlider(dx + 14, y, dw - 28, "RES SCALE", resScaleRef, 0.50f, 1.00f, buf, &resScaleRef, false); y += 31.0f;
            float bw4 = (dw - 46.0f) / 4.0f;
            pushButton(dx + 14, y, bw4, 25, hs.halfResAoRefl ? "AO/R:H" : "AO/R:F",
                       hs.halfResAoRefl, UIAction::ToggleHalfResAoRefl, 0, amber);
            pushButton(dx + 20 + bw4, y, bw4, 25, hs.vrsOn ? "VRS:ON" : (hs.vrsSupported ? "VRS:0" : "VRS:NA"),
                       hs.vrsOn, UIAction::ToggleVrs, 0, emerald);
            pushButton(dx + 26 + bw4 * 2, y, bw4, 25, hs.vrrOn ? "VRR:ON" : "VRR:0",
                       hs.vrrOn, UIAction::ToggleVrr, 0, cyan);
            pushButton(dx + 32 + bw4 * 3, y, bw4, 25, hs.drsOn ? "DRS:ON" : "DRS:0",
                       hs.drsOn, UIAction::ToggleDrs, 0, cyan);
            y += 29.0f;
            pushButton(dx + 14, y, tabW, 25, grdLong[std::clamp(hs.gradeMode, 0, 3)],
                       hs.gradeMode != 3, UIAction::CycleGrade, 0, amber);
            pushButton(dx + 20 + tabW, y, tabW, 25, (hs.vxgiReady && hs.vxgiOn) ? "VXGI: 32X16X32 ON" : "VXGI: OFF",
                       hs.vxgiReady && hs.vxgiOn, UIAction::ToggleVxgi, 0, emerald);
            y += 30.0f;
            pushRect(dx + 14, y, dw - 28, 38, {1,1,1,0.06f}, 8.0f, 1.0f, 0.16f);
            std::snprintf(buf, sizeof(buf), "RENDER %uX%u -> OUT %uX%u", hs.renderW, hs.renderH, hs.outW, hs.outH);
            pushText(dx + 22, y + 7, 1.04f, buf, cream);
            std::snprintf(buf, sizeof(buf), "AO/R %uX%u * TEX: %s * FG: FSR3 %dX",
                          hs.aoW, hs.aoH, hs.texFormatLabel.c_str(), hs.fgMult >= 2 ? hs.fgMult : 0);
            pushText(dx + 22, y + 22, 0.96f, buf, {0.72f,0.78f,0.88f,0.86f});
        } else if (hs.garageTab == 2) {
            // ---- TAB 2: POTATO / CUSTOMIZABLE GRAPHICS & UNIVERSAL VULKAN DRIVER LOADER ----
            float y = dy + 74.0f;
            float bw5 = (dw - 52.0f) / 5.0f;
            pushButton(dx + 14, y, bw5, 25, "POTATO", hs.potatoMode, UIAction::SelectPotato, 0, {0.82f, 0.56f, 0.16f, 0.94f});
            pushButton(dx + 20 + bw5, y, bw5, 25, "LOW", false, UIAction::SelectLowQual, 0, cyan);
            pushButton(dx + 26 + bw5 * 2, y, bw5, 25, "BAL", !hs.potatoMode && hs.quality == 0, UIAction::SelectQual, 0);
            pushButton(dx + 32 + bw5 * 3, y, bw5, 25, "HIGH", !hs.potatoMode && hs.quality == 1, UIAction::SelectQual, 1);
            pushButton(dx + 38 + bw5 * 4, y, bw5, 25, "ULT", !hs.potatoMode && hs.quality == 2, UIAction::SelectQual, 2);
            y += 29.0f;
            float bw6 = (dw - 58.0f) / 6.0f;
            pushButton(dx + 14, y, bw6, 23, hs.shadowOn ? "SHD:1" : "SHD:0", hs.shadowOn && !hs.potatoMode, UIAction::ToggleShadow, 0, emerald);
            pushButton(dx + 20 + bw6, y, bw6, 23, hs.bloomOn ? "BLM:1" : "BLM:0", hs.bloomOn && !hs.potatoMode, UIAction::ToggleBloom, 0, emerald);
            pushButton(dx + 26 + bw6*2, y, bw6, 23, hs.volFogOn ? "VFG:1" : "VFG:0", hs.volFogOn && !hs.potatoMode, UIAction::ToggleVolFog, 0, emerald);
            pushButton(dx + 32 + bw6*3, y, bw6, 23, hs.waterReflOn ? "WRF:1" : "WRF:0", hs.waterReflOn && !hs.potatoMode, UIAction::ToggleWaterRefl, 0, emerald);
            pushButton(dx + 38 + bw6*4, y, bw6, 23, hs.aoOn ? "AO:1" : "AO:0", hs.aoOn && !hs.potatoMode, UIAction::ToggleAO, 0, amber);
            pushButton(dx + 44 + bw6*5, y, bw6, 23, hs.cloudsOn ? "CLD:1" : "CLD:0", hs.cloudsOn && !hs.potatoMode, UIAction::ToggleClouds, 0, cyan);
            y += 27.0f;
            const char* barrLong[] = {"BAR:BRK", "BAR:SLD", "BAR:OFF"};
            const char* trfLong[]  = {"TRF:OFF", "TRF:LOW", "TRF:MED", "TRF:HI"};
            float bw4 = (dw - 46.0f) * 0.25f;
            pushButton(dx + 14, y, bw4, 24, barrLong[std::clamp(hs.barrierMode, 0, 2)], hs.barrierMode != 1, UIAction::CycleBarrierMode, 0, amber);
            pushButton(dx + 20 + bw4, y, bw4, 24, trfLong[std::clamp(hs.trafficLevel, 0, 3)], hs.trafficLevel > 0, UIAction::CycleTraffic, 0, cyan);
            pushButton(dx + 26 + bw4 * 2, y, bw4, 24, "FIX BAR", hs.brokenBarriers > 0, UIAction::ResetBarriers, 0, amber);
            std::snprintf(buf, sizeof(buf), "T:%s", hs.texCodecPrefLabel.c_str());
            pushButton(dx + 32 + bw4 * 3, y, bw4, 24, buf, hs.texCodecPref != 4, UIAction::CycleTexCodec, 0, emerald);
            y += 28.0f;
            float colW = (dw - 42.0f) * 0.5f, x1 = dx + 14, x2 = dx + 28 + colW;
            std::snprintf(buf, sizeof(buf), "%d%%", (int)std::round(hs.sfxVol * 100.0f));
            pushSlider(x1, y, colW, "SFX VOLUME", hs.sfxVol, 0.0f, 1.5f, buf, &hs.sfxVol, false);
            std::snprintf(buf, sizeof(buf), "%d%%", (int)std::round(hs.bgmVol * 100.0f));
            pushSlider(x2, y, colW, "BGM VOLUME", hs.bgmVol, 0.0f, 1.5f, buf, &hs.bgmVol, false); y += 26.0f;
            std::snprintf(buf, sizeof(buf), "%d%%", (int)std::round(hs.motionBlur * 100.0f));
            pushSlider(x1, y, colW, "MOTION BLUR", hs.motionBlur, 0.0f, 1.0f, buf, &hs.motionBlur, false);
            std::snprintf(buf, sizeof(buf), "%.2fX", hs.clearcoatBoost);
            pushSlider(x2, y, colW, "CLEARCOAT", hs.clearcoatBoost, 0.0f, 1.8f, buf, &hs.clearcoatBoost, false); y += 26.0f;
            std::snprintf(buf, sizeof(buf), "%.2fX", hs.waterDetail);
            pushSlider(x1, y, colW, "WATER DETAIL", hs.waterDetail, 0.0f, 1.5f, buf, &hs.waterDetail, false);
            std::snprintf(buf, sizeof(buf), "%d%%", (int)std::round(hs.drawDistScale * 100.0f));
            pushSlider(x2, y, colW, "DRAW DIST", hs.drawDistScale, 0.35f, 1.5f, buf, &hs.drawDistScale, false); y += 26.0f;
            std::snprintf(buf, sizeof(buf), "%d%%", (int)std::round(hs.grassDensity * 100.0f));
            pushSlider(x1, y, colW, "GRASS DENS", hs.grassDensity, 0.0f, 1.0f, buf, &hs.grassDensity, false);
            std::snprintf(buf, sizeof(buf), "%.2fX", hs.exposureMul);
            pushSlider(x2, y, colW, "EXPOSURE", hs.exposureMul, 0.5f, 1.8f, buf, &hs.exposureMul, false); y += 27.0f;
            pushButton(dx + 14, y, dw - 28, 22, "RESET GRAPHICS DEFAULTS", false, UIAction::ResetGfxDefaults);
            y += 26.0f;

            // ---- Universal Vulkan Driver Loader + Live Capabilities & JSON Exporter ----
            pushRect(dx + 14, y, dw - 28, 126.0f, {0.06f, 0.10f, 0.16f, 0.86f}, 10.0f, 1.1f, 0.30f);
            pushText(dx + 22, y + 6, 0.96f, hs.vkCapsLine.c_str(), cyan);
            pushText(dx + 22, y + 19, 0.90f, hs.activeDriverStatus.c_str(), hs.customDriverActive ? Vec4{0.48f,1.0f,0.78f,1.0f} : cream);
            float dBw = (dw - 62.0f) / 3.0f;
            pushButton(dx + 22, y + 34, dBw, 24, "IMPORT .ZIP", false, UIAction::PickDriver, 0, emerald);
            pushButton(dx + 28 + dBw, y + 34, dBw, 24, "EXPORT JSON", false, UIAction::ExportVkInfo, 0, cyan);
            pushButton(dx + 34 + dBw * 2, y + 34, dBw, 24, "SYSTEM VK", !hs.customDriverActive, UIAction::UseSystemDriver);
            float dyList = y + 66.0f;
            if (hs.installedDrivers.empty()) {
                pushText(dx + 22, dyList + 8, 0.92f, "NO CUSTOM DRIVERS (TURNIP/PANVK/RADV)", {0.68f, 0.76f, 0.86f, 0.82f});
            } else {
                for (int di = 0; di < (int)hs.installedDrivers.size() && di < 2; ++di) {
                    const auto& drv = hs.installedDrivers[di];
                    std::snprintf(buf, sizeof(buf), "%s%s", drv.active ? "* " : "", drv.name.c_str());
                    pushButton(dx + 22, dyList + di * 22.0f, dw - 86, 20, buf, drv.active, UIAction::ActivateDriver, di, emerald);
                    pushButton(dx + dw - 58, dyList + di * 22.0f, 34, 20, "X", false, UIAction::RemoveDriver, di, {0.72f,0.14f,0.22f,0.85f});
                }
            }
            pushText(dx + 22, y + 111, 0.84f, "RESTART TO APPLY * AUTO-ROLLBACK ON CRASH", {0.78f, 0.82f, 0.88f, 0.80f});
        } else {
            // ---- TAB 3: ZERO-SERVER LAN & P2P MULTIPLAYER ----
            float y = dy + 78.0f;
            const char* modeLbls[] = {"OFFLINE", "LAN HOST", "LAN CLIENT", "P2P HOST", "P2P CLIENT"};
            pushRect(dx + 14, y, dw - 28, 42, hs.netMode != 0 ? Vec4{0.06f, 0.16f, 0.22f, 0.85f} : Vec4{1,1,1,0.06f}, 10.0f, 1.0f, 0.24f);
            std::snprintf(buf, sizeof(buf), "%s  *  %d / 8 PLAYERS", modeLbls[std::clamp(hs.netMode, 0, 4)], hs.netPlayers);
            pushText(dx + 24, y + 8, 1.24f, buf, hs.netMode != 0 ? Vec4{0.48f,1.0f,0.82f,1.0f} : cream);
            pushText(dx + 24, y + 25, 0.98f, hs.netStatus.c_str(), {0.78f, 0.86f, 0.96f, 0.92f});
            y += 50.0f;

            pushText(dx + 14, y, 1.08f, "ZERO-SERVER LAN (MULTICAST + BROADCAST)", cyan);
            y += 16.0f;
            float bw3 = (dw - 40.0f) / 3.0f;
            pushButton(dx + 14, y, bw3, 30, "HOST LAN", hs.netMode == 1, UIAction::HostLan, 0, emerald);
            pushButton(dx + 20 + bw3, y, bw3, 30, "SCAN LAN", hs.netMode == 2, UIAction::ScanLan, 0, cyan);
            pushButton(dx + 26 + bw3 * 2, y, bw3, 30, "STOP", false, UIAction::NetDisconnect, 0, {0.72f,0.14f,0.22f,0.85f});
            y += 38.0f;

            pushText(dx + 14, y, 1.04f, "DISCOVERED LAN ROOMS (TAP TO JOIN)", {0.74f, 0.82f, 0.92f, 0.88f});
            y += 14.0f;
            pushRect(dx + 14, y, dw - 28, 66, {1,1,1,0.04f}, 8.0f, 1.0f, 0.14f);
            if (hs.netRooms.empty()) {
                pushText(dx + 22, y + 26, 1.00f, "NO LAN ROOMS YET - HOST OR SCAN", {0.62f, 0.70f, 0.82f, 0.78f}, true, dw - 44);
            } else {
                for (int ri = 0; ri < (int)hs.netRooms.size() && ri < 2; ++ri) {
                    const auto& rm = hs.netRooms[ri];
                    std::snprintf(buf, sizeof(buf), "%s  %s (%d/8)", rm.name.c_str(), rm.ip.c_str(), rm.players);
                    pushButton(dx + 20, y + 5 + ri * 30.0f, dw - 40, 26, buf, false, UIAction::JoinLanRoom, ri, cyan);
                }
            }
            y += 74.0f;

            pushText(dx + 14, y, 1.08f, "SERVERLESS P2P & WI-FI DIRECT", magenta);
            y += 15.0f;
            pushButton(dx + 14, y, bw3, 28, "HOST P2P", hs.netMode == 3, UIAction::HostP2p, 0, magenta);
            pushButton(dx + 20 + bw3, y, bw3, 28, "JOIN CLIP", hs.netMode == 4, UIAction::JoinP2pClip, 0, amber);
            pushButton(dx + 26 + bw3 * 2, y, bw3, 28, "WIFI DIRECT", false, UIAction::StartWifiDirect, 0, cyan);
            y += 34.0f;

            pushRect(dx + 14, y, dw - 28, 32, {0.10f, 0.06f, 0.16f, 0.82f}, 8.0f, 1.0f, 0.30f);
            if (!hs.netInviteCode.empty()) {
                pushText(dx + 14, y + 10, 1.16f, hs.netInviteCode.c_str(), cream, true, dw - 28);
            } else {
                pushText(dx + 14, y + 10, 0.96f, "INVITE CODE (COPIED WHEN HOSTING P2P)", {0.72f, 0.78f, 0.88f, 0.76f}, true, dw - 28);
            }
            y += 38.0f;

            pushText(dx + 14, y, 1.04f, "CONNECTED RACERS", {0.74f, 0.82f, 0.92f, 0.88f});
            y += 14.0f;
            pushRect(dx + 14, y, dw - 28, 82, {1,1,1,0.04f}, 8.0f, 1.0f, 0.14f);
            if (hs.netPeers.empty()) {
                pushText(dx + 22, y + 34, 1.00f, "WAITING FOR PEERS ON LAN / P2P...", {0.62f, 0.70f, 0.82f, 0.78f}, true, dw - 44);
            } else {
                for (int pi = 0; pi < (int)hs.netPeers.size() && pi < 4; ++pi) {
                    const auto& pr = hs.netPeers[pi];
                    std::snprintf(buf, sizeof(buf), "%s  LAP %d  %s", pr.name.c_str(), pr.lap, pr.boosting ? "[NOS]" : "");
                    pushRect(dx + 20, y + 6 + pi * 18.5f, 7, 7, {0.20f, 0.94f, 1.0f, 1.0f}, 3.5f, 0, 0);
                    pushText(dx + 34, y + 4 + pi * 18.5f, 0.98f, buf, {0.92f, 0.97f, 1.0f, 0.95f});
                }
            }
            y += 89.0f;
            pushText(dx + 14, y, 0.88f, "LAN & WIFI DIRECT: OFFLINE 0-SERVER.", {0.62f, 0.82f, 0.76f, 0.88f});
            pushText(dx + 14, y + 12, 0.88f, "P2P CODE: DIRECT UDP (NO CGNAT RELAY).", {0.82f, 0.72f, 0.66f, 0.86f});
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

    // Toggleable & Draggable Live CPU + Mali-G615 GPU Pass Timing Bar (Tap FPS pill to show/hide, drag bar to move!)
    if (hs.profilerOpen && !hs.gpuTiming.empty() && !hs.fullMapOpen && !hs.photoMode) {
        float tw = 516.0f, th = 22.0f;
        float px = (hs.profX >= 0.0f) ? clampf(hs.profX, 6.0f, std::max(6.0f, W - tw - 6.0f)) : (W - tw - 12.0f);
        float py = (hs.profY >= 0.0f) ? clampf(hs.profY, 6.0f, std::max(6.0f, H - th - 6.0f)) : 82.0f;
        char pBuf[224];
        std::snprintf(pBuf, sizeof(pBuf), ":: CPU:%.1f W:%.1f P:%.1f %s", hs.cpuMs, hs.waitMs, hs.presMs, hs.gpuTiming.c_str());
        pushRect(px, py, tw, th, {0.03f, 0.05f, 0.09f, 0.80f}, 6.0f, 0.9f, 0.32f);
        pushText(px + 6.0f, py + 6.5f, 0.82f, pBuf, {0.58f, 0.96f, 0.82f, 0.96f});
    }

    // ---- FULLSCREEN INTERACTIVE SATELLITE MAP & GPS NAVIGATION PICKER ----
    if (hs.fullMapOpen) {
        pushRect(0, 0, W, H, {0.02f, 0.04f, 0.08f, 0.84f}, 0.0f, 0.0f, 0.0f);
        float pad = 18.0f;
        float sideW = std::min(210.0f, W * 0.30f);
        float fmSz = std::min(H - pad * 2.0f - 28.0f, W - sideW - pad * 3.0f);
        float fmX = (W - (fmSz + sideW + pad)) * 0.5f;
        float fmY = (H - fmSz) * 0.5f + 10.0f;

        pushText(fmX, fmY - 22.0f, 1.35f, "ALPINE SATELLITE MAP & GPS NAVIGATION", cyan);
        pushButton(fmX + fmSz + pad + sideW - 86.0f, fmY - 26.0f, 86.0f, 22.0f, "CLOSE X", true, UIAction::ToggleFullMap, 0, amber);

        // Full world North-Up Satellite Map
        pushSatMap(fmX, fmY, fmSz, fmSz, 0.5f, 0.5f, kPi, 1.0f, 12.0f);

        auto mapToFull = [&](float wx, float wz) -> Vec2 {
            float u = clampf((wx + kTerrainSpan * 0.5f) / kTerrainSpan, 0.02f, 0.98f);
            float v = clampf((wz + kTerrainSpan * 0.5f) / kTerrainSpan, 0.02f, 0.98f);
            return {fmX + u * fmSz, fmY + v * fmSz};
        };

        if (hs.navIdx >= 0 && hs.navIdx < kShowcaseCount) {
            Vec4 gpsCol{0.78f, 0.30f, 1.0f, 0.98f};
            float distRem = std::fmod((hs.navDir > 0 ? (hs.navDestS - hs.navPlayerS) : (hs.navPlayerS - hs.navDestS)) + track.totalLen, track.totalLen);
            int nSegs = std::min((int)(distRem / 24.0f) + 1, 140);
            Vec2 prev{};
            for (int si = 0; si <= nSegs; ++si) {
                float dNow = std::min((float)si * 24.0f, distRem);
                float ss = std::fmod(hs.navPlayerS + (float)hs.navDir * dNow + track.totalLen, track.totalLen);
                TrackSample tsp = track.sampleAtS(ss);
                Vec2 cur = mapToFull(tsp.pos.x, tsp.pos.z);
                if (si > 0) pushLine(prev, cur, 3.6f, gpsCol);
                prev = cur;
            }
        }

        for (int li = 0; li < kShowcaseCount; ++li) {
            TrackSample lsp = track.sampleAtS(kShowcaseSpots[li].sPos);
            Vec2 lp = mapToFull(lsp.pos.x, lsp.pos.z);
            bool sel = (hs.navIdx == li);
            pushButton(lp.x - 10.0f, lp.y - 10.0f, 20.0f, 20.0f, "", sel, UIAction::SelectNavSpot, li, sel ? magenta : cyan);
            pushRect(lp.x - 5.5f, lp.y - 5.5f, 11.0f, 11.0f, sel ? Vec4{0.82f, 0.32f, 1.0f, 1.0f} : Vec4{0.18f, 0.84f, 1.0f, 0.95f}, 5.5f, 1.5f, 1.0f);
        }

        for (const auto& tc : traffic) {
            Vec2 tp = mapToFull(tc.pos.x, tc.pos.z);
            pushRect(tp.x - 2.0f, tp.y - 2.0f, 4.0f, 4.0f, {0.95f,0.97f,1.0f,0.75f}, 2.0f, 0, 0);
        }
        {
            Vec2 trp = mapToFull(hs.trainX, hs.trainZ);
            pushRect(trp.x - 4.5f, trp.y - 4.5f, 9.0f, 9.0f, {0.96f, 0.22f, 0.26f, 1.0f}, 2.5f, 1.2f, 1.0f);
            Vec2 pp = mapToFull(hs.radarX, hs.radarZ);
            pushRect(pp.x - 5.5f, pp.y - 5.5f, 11.0f, 11.0f, amber, 5.5f, 1.8f, 1.0f);
        }

        float lx = fmX + fmSz + pad, ly = fmY;
        pushRect(lx, ly, sideW, fmSz, {0.05f, 0.08f, 0.14f, 0.92f}, 12.0f, 1.2f, 0.35f);
        pushText(lx + 10.0f, ly + 8.0f, 1.02f, "SELECT GPS TARGET", cream);
        float btnH = std::min(28.0f, (fmSz - 64.0f) / (float)kShowcaseCount - 4.0f);
        float by = ly + 28.0f;
        for (int li = 0; li < kShowcaseCount; ++li) {
            bool sel = (hs.navIdx == li);
            pushButton(lx + 10.0f, by, sideW - 20.0f, btnH, kShowcaseSpots[li].name, sel, UIAction::SelectNavSpot, li, magenta);
            by += btnH + 4.0f;
        }
        pushButton(lx + 10.0f, ly + fmSz - 32.0f, sideW - 20.0f, 24.0f, "CLEAR GPS ROUTE", hs.navIdx < 0, UIAction::SelectNavSpot, -1, cyan);
    }
}

} // namespace apex
