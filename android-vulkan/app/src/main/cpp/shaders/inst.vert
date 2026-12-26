#version 450

layout(set = 0, binding = 0, std140) uniform GlobalUBO {
    mat4 uViewProj;
    mat4 uInvVP;
    mat4 uView;
    mat4 uProj;
    mat4 uInvProj;
    mat4 uLightVP;
    mat4 uReflVP;
    vec4 uCamPosTime;
    vec4 uSunDirInt;
    vec4 uSunColorExp;
    vec4 uZenithCov;
    vec4 uHorizonStar;
    vec4 uGroundLamp;
    vec4 uSkyAmbBoost;
    vec4 uFogColorDens;
    vec4 uCloudLitVol;
    vec4 uCloudShadeSpd;
    vec4 uCarPosWaterY;
    vec4 uCarFwdClipY;
    vec4 uCarRightHalfW;
    vec4 uHlPos0HalfL;
    vec4 uHlPos1Boost;
    vec4 uHlDirSkipCum;
    vec4 uInvScreenFlags;
    vec4 uRenderFlags;
    vec4 uQualityParams;
    vec4 uScreenBlur;
    vec4 uSsaoSamples[24];
    vec4 uWaterWakePosStr;
    vec4 uRtParams;
    mat4 uPrevVP;
    vec4 uJitterParams;
    vec4 uFsrParams;
    vec4 uPrevCarPosWet;
    vec4 uWakeNodes[6];
    vec4 uRtExtra;
    vec4 uWeatherParams;
    vec4 uVoxelOriginSz;
    vec4 uGradeVxParams;
    vec4 uMblurParams;
    vec4 uCustomGfxParams;
} g;

layout(push_constant) uniform DrawPush {
    mat4 uModel;
    vec4 uBaseMetal;
    vec4 uFlakeRough;
    vec4 uEmissiveCC;
    ivec4 uFlags; // x=0, y=0, z=isGrass, w=useAlphaTex (0 crown/shrub, 1 bark, 2 boulder)
} pc;

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNorm;
layout(location = 2) in vec2 aUv;
layout(location = 3) in vec3 aCol;
layout(location = 4) in vec4 aInstPosScale; // xyz pos, w scale
layout(location = 5) in vec4 aInstParams;   // x yaw, y hue, z tiltX, w tiltZ

layout(location = 0) out vec3 vWPos;
layout(location = 1) out vec3 vWNorm;
layout(location = 2) out vec2 vUv;
layout(location = 3) out vec3 vCol;
layout(location = 4) out float vHue;
layout(location = 5) out float vGrassH;

void main() {
    float s = aInstPosScale.w;
    float yaw = aInstParams.x;
    float cy = cos(yaw), sy = sin(yaw);
    vec3 lp = aPos * s;
    float time = g.uCamPosTime.w;
    int isGrass = pc.uFlags.z;
    int wIdx = int(g.uWeatherParams.z + 0.5);
    float windMul = (wIdx == 2) ? 2.45 : ((wIdx == 1 || wIdx == 4) ? 1.65 : 1.0);
    vec2 wCoord = aInstPosScale.xz;
    float gustWave = 0.65 + 0.35 * sin(time * 0.55 + wCoord.x * 0.018 - wCoord.y * 0.014);
    float fastWave = sin(time * (1.85 + windMul * 0.45) + wCoord.x * 0.14 + wCoord.y * 0.11 + aPos.y * 0.45);
    float flutter  = sin(time * (4.6 + windMul * 1.4) + (aPos.x + aPos.z) * 3.1 + wCoord.x * 0.7);

    vGrassH = isGrass == 1 ? clamp(aPos.y * 1.45, 0.0, 1.0) : clamp(aPos.y * 0.14, 0.0, 1.0);
    if (isGrass == 1) {
        float h2 = vGrassH * vGrassH;
        float sway = (fastWave * 0.18 + flutter * 0.055) * gustWave * windMul * h2;
        lp.x += sway;
        lp.z += sway * 0.62 + cos(time * 1.4 + wCoord.y * 0.19) * 0.06 * h2 * windMul;
    } else if (pc.uFlags.w == 0) {
        float hNorm = clamp(aPos.y * 0.11, 0.0, 1.2);
        float tipMask = clamp(length(aPos.xz) * 0.32, 0.0, 1.0);
        float sway = (sin(time * 1.15 + wCoord.x * 0.075 + wCoord.y * 0.055) * 0.14
                    + fastWave * 0.06) * gustWave * windMul * (hNorm * hNorm);
        lp.x += sway + flutter * 0.032 * tipMask * windMul;
        lp.z += sway * 0.52 + cos(time * 0.92 + wCoord.y * 0.068) * 0.08 * gustWave * windMul * hNorm;
        lp.y += flutter * 0.018 * tipMask * windMul;
    } else if (pc.uFlags.w == 1) {
        float hNorm = clamp(aPos.y * 0.11, 0.0, 1.2);
        float sway = sin(time * 1.15 + wCoord.x * 0.075 + wCoord.y * 0.055) * 0.10 * gustWave * windMul * (hNorm * hNorm);
        lp.x += sway;
        lp.z += sway * 0.45;
    }
    vec3 rp = vec3(cy * lp.x + sy * lp.z, lp.y, -sy * lp.x + cy * lp.z);
    rp.x += aInstParams.z * lp.y;
    rp.z += aInstParams.w * lp.y;
    vec3 wp = rp + aInstPosScale.xyz;

    vec3 rn = normalize(vec3(cy * aNorm.x + sy * aNorm.z, aNorm.y, -sy * aNorm.x + cy * aNorm.z));
    vWPos = wp;
    vWNorm = rn;
    vUv = aUv;
    vCol = aCol;
    vHue = aInstParams.y;
    gl_Position = g.uViewProj * vec4(wp, 1.0);
}
