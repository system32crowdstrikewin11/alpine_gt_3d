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

layout(set = 1, binding = 0) uniform sampler2D uDepth;
layout(set = 1, binding = 1) uniform sampler2D uNoiseTex;

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 fragColor;

float ignHash(vec2 p) {
    return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

float sampleNoise3D(vec3 p) {
    vec3 i = floor(p);
    vec3 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    vec2 uv = (i.xz + vec2(37.0, 17.0) * i.y + f.xz) / 256.0;
    vec2 rg = texture(uNoiseTex, uv).rg;
    return mix(rg.r, rg.g, f.y);
}

float cloudDensity(vec3 p, float time, float cov) {
    float h = clamp((p.y - 260.0) / 360.0, 0.0, 1.0);
    float prof = smoothstep(0.0, 0.22, h) * smoothstep(1.0, 0.56, h);
    if (prof < 0.01) return 0.0;
    vec3 q = p * 0.00145 + vec3(time * 0.011, 0.0, time * 0.006);
    float n = sampleNoise3D(q) * 0.62 + sampleNoise3D(q * 2.25 + 1.7) * 0.26 + sampleNoise3D(q * 4.7 + 3.1) * 0.12;
    return max(0.0, (n - (0.58 - cov * 0.24)) * 2.5) * prof;
}

float hgPhase(float mu, float gval) {
    float g2 = gval * gval;
    return (1.0 - g2) / (12.56637 * pow(max(1.0 + g2 - 2.0 * gval * mu, 0.01), 1.5));
}

void main() {
    float dScene = texture(uDepth, vUv).r;
    if (dScene < 0.9999) { fragColor = vec4(0.0); return; }

    vec2 ndc = vUv * 2.0 - 1.0;
    vec4 pFar = g.uInvVP * vec4(ndc, 1.0, 1.0);
    vec4 pNear = g.uInvVP * vec4(ndc, 0.0, 1.0);
    vec3 ro = g.uCamPosTime.xyz;
    vec3 rd = normalize(pFar.xyz / pFar.w - pNear.xyz / pNear.w);
    if (rd.y < 0.015) { fragColor = vec4(0.0); return; }

    float tMin = max((260.0 - ro.y) / rd.y, 0.0);
    float tMax = min((620.0 - ro.y) / rd.y, 4400.0);
    if (tMax <= tMin) { fragColor = vec4(0.0); return; }

    int steps = max(int(g.uQualityParams.y), 10);
    int lSteps = max(int(g.uQualityParams.w), 2);
    float dt = (tMax - tMin) / float(steps);
    float jitter = ignHash(gl_FragCoord.xy);
    float time = g.uCamPosTime.w;
    float cov = g.uZenithCov.w;
    vec3 sunDir = normalize(g.uSunDirInt.xyz);
    vec3 sunCol = g.uSunColorExp.rgb;
    vec3 cLit = g.uCloudLitVol.rgb;
    vec3 cShade = g.uCloudShadeSpd.rgb;
    float mu = dot(rd, sunDir);
    float phase = mix(hgPhase(mu, -0.25), hgPhase(mu, 0.65), 0.7) * 2.2 + 0.55;

    float trans = 1.0;
    vec3 lightAccum = vec3(0.0);
    float avgDist = 0.0, wDist = 0.0;

    for (int i = 0; i < 40; ++i) {
        if (i >= steps || trans < 0.02) break;
        float t = tMin + (float(i) + jitter) * dt;
        vec3 p = ro + rd * t;
        float dens = cloudDensity(p, time, cov);
        if (dens > 0.004) {
            float opt = 0.0;
            for (int li = 0; li < 4; ++li) {
                if (li >= lSteps) break;
                opt += cloudDensity(p + sunDir * (float(li) * 42.0 + 28.0), time, cov) * 42.0;
            }
            float beer = exp(-opt * 0.028);
            float powder = 1.0 - exp(-dens * 1.9);
            float sunLight = mix(0.28, 1.35, beer * (0.65 + 0.35 * powder)) * phase;
            vec3 col = mix(cShade, cLit * sunCol * 1.25, clamp(sunLight * 0.55, 0.0, 1.0));
            float stepT = exp(-dens * dt * 0.0115);
            lightAccum += trans * (1.0 - stepT) * col;
            avgDist += trans * (1.0 - stepT) * t;
            wDist += trans * (1.0 - stepT);
            trans *= stepT;
        }
    }

    float alpha = 1.0 - trans;
    if (alpha < 0.004) { fragColor = vec4(0.0); return; }
    float distMean = wDist > 0.001 ? avgDist / wDist : tMax;
    float hFade = smoothstep(0.018, 0.16, rd.y);
    float haze = smoothstep(1400.0, 4200.0, distMean);
    vec3 finalRgb = mix(lightAccum, g.uFogColorDens.rgb * alpha, haze * 0.55) * hFade;
    fragColor = vec4(max(finalRgb, 0.0), clamp(alpha * hFade, 0.0, 0.94));
}
