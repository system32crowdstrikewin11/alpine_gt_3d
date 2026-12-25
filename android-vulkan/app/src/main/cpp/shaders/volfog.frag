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
layout(set = 1, binding = 1) uniform sampler2D uShadowMap;
layout(set = 1, binding = 2) uniform sampler2D uNoiseTex;

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 fragColor;

float ignHash(vec2 p) {
    return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

void main() {
    float dScene = texture(uDepth, vUv).r;
    vec2 ndc = vUv * 2.0 - 1.0;
    vec4 wNear = g.uInvVP * vec4(ndc, 0.0, 1.0);
    vec4 wHit = g.uInvVP * vec4(ndc, min(dScene, 0.9999), 1.0);
    vec3 ro = g.uCamPosTime.xyz;
    vec3 hitPos = wHit.xyz / wHit.w;
    vec3 dir = hitPos - ro;
    float maxDist = min(length(dir), 115.0);
    vec3 rd = dir / max(length(dir), 1e-4);

    vec3 sunDir = normalize(g.uSunDirInt.xyz);
    float mu = dot(rd, sunDir);
    float phase = (1.0 - 0.5625) / (12.566 * pow(max(1.5625 - 1.5 * mu, 0.08), 1.5));
    int steps = max(int(g.uQualityParams.z), 8);
    float dt = maxDist / float(steps);
    float jitter = ignHash(gl_FragCoord.xy);
    float time = g.uCamPosTime.w;

    vec3 accum = vec3(0.0);
    for (int i = 0; i < 24; ++i) {
        if (i >= steps) break;
        float t = (float(i) + jitter) * dt;
        vec3 p = ro + rd * t;
        vec4 ls = g.uLightVP * vec4(p, 1.0);
        vec3 pr = ls.xyz / max(ls.w, 1e-5);
        vec2 suv = pr.xy * 0.5 + 0.5;
        float lit = 1.0;
        if (suv.x >= 0.0 && suv.x <= 1.0 && suv.y >= 0.0 && suv.y <= 1.0 && pr.z >= 0.0 && pr.z <= 1.0) {
            lit = (pr.z - 0.002 <= texture(uShadowMap, suv).r) ? 1.0 : 0.08;
        }
        float mist = texture(uNoiseTex, p.xz * 0.012 + vec2(time * 0.018, -time * 0.011)).r;
        float hDens = exp(-max(p.y - g.uCarPosWaterY.w, 0.0) * 0.036);
        accum += g.uSunColorExp.rgb * lit * hDens * (0.55 + 0.45 * mist) * dt;
    }

    float str = g.uCloudLitVol.w * 0.008;
    vec3 res = accum * phase * str + g.uFogColorDens.rgb * smoothstep(32.0, 115.0, maxDist) * 0.012;
    fragColor = vec4(clamp(res, 0.0, 0.85), 1.0);
}
