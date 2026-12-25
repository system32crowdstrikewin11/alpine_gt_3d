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

layout(set = 1, binding = 0) uniform sampler2D uDepth;
layout(set = 1, binding = 1) uniform sampler2D uNormal;
layout(set = 1, binding = 2) uniform sampler2D uNoiseTex;

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 fragColor;

vec3 reconstructViewPos(vec2 uv, float depth) {
    vec4 clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
    vec4 vp = g.uInvProj * clip;
    return vp.xyz / max(vp.w, 1e-6);
}

void main() {
    float depth = texture(uDepth, vUv).r;
    if (depth >= 0.9999) { fragColor = vec4(1.0); return; }

    vec3 P = reconstructViewPos(vUv, depth);
    vec3 N = normalize(texture(uNormal, vUv).xyz * 2.0 - 1.0);
    vec2 noiseScale = g.uScreenBlur.xy / 4.0;
    vec2 rv = texture(uNoiseTex, vUv * noiseScale).rg * 2.0 - 1.0;
    vec3 rvec = normalize(vec3(rv.x, rv.y, 0.0) + vec3(1e-4, 0.0, 0.0));
    vec3 tangent = normalize(rvec - N * dot(rvec, N));
    vec3 bitangent = cross(N, tangent);
    mat3 TBN = mat3(tangent, bitangent, N);

    int smallTaps = int(g.uRenderFlags.w);
    int bigTaps = int(g.uQualityParams.x);
    float occSmall = 0.0, occBig = 0.0;

    for (int i = 0; i < 12; ++i) {
        if (i >= smallTaps) break;
        vec3 sPos = P + (TBN * g.uSsaoSamples[i].xyz) * 0.65;
        vec4 off = g.uProj * vec4(sPos, 1.0);
        vec2 suv = (off.xy / max(off.w, 1e-5)) * 0.5 + 0.5;
        if (suv.x >= 0.0 && suv.x <= 1.0 && suv.y >= 0.0 && suv.y <= 1.0) {
            float sd = texture(uDepth, suv).r;
            vec3 sp = reconstructViewPos(suv, sd);
            float range = smoothstep(0.0, 1.0, 0.65 / max(abs(P.z - sp.z), 0.001));
            occSmall += (sp.z >= sPos.z + 0.04 ? 1.0 : 0.0) * range;
        }
    }
    for (int i = 0; i < 12; ++i) {
        if (i >= bigTaps) break;
        vec3 sPos = P + (TBN * g.uSsaoSamples[12 + i].xyz) * 3.10;
        vec4 off = g.uProj * vec4(sPos, 1.0);
        vec2 suv = (off.xy / max(off.w, 1e-5)) * 0.5 + 0.5;
        if (suv.x >= 0.0 && suv.x <= 1.0 && suv.y >= 0.0 && suv.y <= 1.0) {
            float sd = texture(uDepth, suv).r;
            vec3 sp = reconstructViewPos(suv, sd);
            float range = smoothstep(0.0, 1.0, 3.10 / max(abs(P.z - sp.z), 0.001));
            occBig += (sp.z >= sPos.z + 0.12 ? 1.0 : 0.0) * range;
        }
    }

    float ao = 1.0 - ((occSmall / max(float(smallTaps), 1.0)) * 0.55 + (occBig / max(float(bigTaps), 1.0)) * 0.45) * 1.38;
    fragColor = vec4(vec3(clamp(ao, 0.15, 1.0)), 1.0);
}
