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

layout(set = 1, binding = 0) uniform sampler2D uNoiseTex;

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 fragColor;

float hash21(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

void main() {
    vec2 ndc = vUv * 2.0 - 1.0;
    vec4 pFar = g.uInvVP * vec4(ndc, 1.0, 1.0);
    vec4 pNear = g.uInvVP * vec4(ndc, 0.0, 1.0);
    vec3 rd = normalize(pFar.xyz / pFar.w - pNear.xyz / pNear.w);

    vec3 sunDir = normalize(g.uSunDirInt.xyz);
    vec3 sunColor = g.uSunColorExp.rgb;
    vec3 zenith = g.uZenithCov.rgb;
    vec3 horizon = g.uHorizonStar.rgb;
    vec3 ground = g.uGroundLamp.rgb;
    float time = g.uCamPosTime.w;
    float starAlpha = g.uHorizonStar.w;
    float skipCumulus = g.uHlDirSkipCum.w;

    float h = clamp(rd.y, 0.0, 1.0);
    vec3 col = mix(horizon, zenith, pow(max(h, 1e-6), 0.48));
    if (rd.y < 0.0) {
        col = mix(horizon, ground, smoothstep(0.0, -0.35, rd.y));
    }

    // Mie forward scatter + glowing solar halo + crisp sun disc
    float mu = max(dot(rd, sunDir), 0.0);
    col += sunColor * pow(max(mu, 1e-6), 6.0) * 0.28;
    col += sunColor * pow(max(mu, 1e-6), 64.0) * 0.85;
    col += sunColor * smoothstep(0.9985, 0.9996, mu) * 14.0;

    // Subtle high-altitude wispy cirrus & cubemap cloud layer (fast noise256 lookup!)
    if (rd.y > 0.025) {
        vec2 cuv = rd.xz / (rd.y + 0.18) * 0.42 + vec2(time * 0.004, time * 0.002);
        float c1 = texture(uNoiseTex, cuv).r;
        float c2 = texture(uNoiseTex, cuv * 2.3 + 0.41).g;
        float cov = g.uZenithCov.w;
        float cloud = smoothstep(0.62 - cov * 0.28, 0.88, c1 * 0.65 + c2 * 0.35);
        if (skipCumulus > 0.5) cloud *= 0.28;
        vec3 cCol = mix(g.uCloudShadeSpd.rgb, g.uCloudLitVol.rgb, smoothstep(0.35, 0.85, c1) * 0.6 + pow(max(mu, 1e-6), 3.0) * 0.4);
        col = mix(col, cCol, cloud * smoothstep(0.025, 0.20, rd.y) * 0.78);
    }

    // Night/Blue-hour starfield
    if (starAlpha > 0.01 && rd.y > 0.05) {
        vec2 suv = floor(rd.xz / max(rd.y, 0.08) * 140.0);
        float st = hash21(suv);
        if (st > 0.994) {
            float tw = 0.6 + 0.4 * sin(time * 3.0 + st * 900.0);
            col += vec3(0.85, 0.92, 1.0) * starAlpha * tw * smoothstep(0.05, 0.28, rd.y) * 1.4;
        }
    }

    fragColor = vec4(max(col, 0.0), 1.0);
}
