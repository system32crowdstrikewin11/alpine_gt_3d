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
    vGrassH = isGrass == 1 ? clamp(aPos.y * 1.45, 0.0, 1.0) : clamp(aPos.y * 0.14, 0.0, 1.0);
    if (isGrass == 1) {
        float sway = sin(time * 2.1 + aInstPosScale.x * 0.19 + aInstPosScale.z * 0.13) * 0.16 * vGrassH;
        lp.x += sway;
        lp.z += sway * 0.55;
    } else if (pc.uFlags.w == 0) {
        float gust = sin(time * 1.1 + aInstPosScale.x * 0.08 + aInstPosScale.z * 0.06) * 0.07 * clamp(aPos.y * 0.18, 0.0, 1.0);
        lp.x += gust;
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
