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

// True multi-altitude 3D cumulus slab (250m..680m) sampling tileable uNoiseTex at proper world frequency!
float cloudDensity(vec3 p, float time, float cov) {
    float h = clamp((p.y - 250.0) / 430.0, 0.0, 1.0);
    float prof = smoothstep(0.0, 0.18, h) * smoothstep(1.0, 0.38, h);
    if (prof < 0.01) return 0.0;
    vec2 wind = vec2(time * 10.0, time * 4.5);
    vec2 q = p.xz + wind;
    float ys = h * 3.0;
    float y0 = floor(ys);
    float yf = ys - y0;
    vec4 s0 = texture(uNoiseTex, q * 0.00046 + vec2(y0 * 0.17, y0 * 0.11));
    vec4 s1 = texture(uNoiseTex, q * 0.00046 + vec2((y0 + 1.0) * 0.17, (y0 + 1.0) * 0.11));
    float base   = mix(s0.r, s1.r, yf);
    float billow = mix(s0.g * 0.65 + s0.b * 0.35, s1.g * 0.65 + s1.b * 0.35, yf);
    float shape  = base * 0.72 + billow * 0.28;
    float threshold = mix(0.62, 0.35, clamp(cov, 0.0, 1.0)) + h * 0.09;
    return clamp((shape - threshold) * 3.8, 0.0, 1.0) * prof;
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
    if (rd.y < 0.012 && ro.y < 250.0) { fragColor = vec4(0.0); return; }

    // Handle BOTH below-cloud (ground/car) AND inside/above-cloud (Fighter Jet!) rays!
    float tMin = 0.0, tMax = 4800.0;
    if (ro.y < 250.0) {
        if (rd.y <= 0.012) { fragColor = vec4(0.0); return; }
        tMin = (250.0 - ro.y) / rd.y;
        tMax = min((680.0 - ro.y) / rd.y, 4800.0);
    } else if (ro.y > 680.0) {
        if (rd.y >= -0.012) { fragColor = vec4(0.0); return; }
        tMin = (680.0 - ro.y) / rd.y;
        tMax = min((250.0 - ro.y) / rd.y, 4800.0);
    } else {
        tMin = 8.0;
        if (rd.y > 0.015) tMax = min((680.0 - ro.y) / rd.y, 3800.0);
        else if (rd.y < -0.015) tMax = min((250.0 - ro.y) / rd.y, 3800.0);
        else tMax = 2800.0;
    }
    if (tMax <= tMin) { fragColor = vec4(0.0); return; }

    int steps = max(int(g.uQualityParams.y), 12);
    int lSteps = max(int(g.uQualityParams.w), 2);
    float dt = (tMax - tMin) / float(steps);
    float jitter = ignHash(gl_FragCoord.xy);
    float time = g.uCamPosTime.w;
    float cov = g.uZenithCov.w;
    vec3 sunDir = normalize(g.uSunDirInt.xyz);
    vec3 moonDir = normalize(vec3(-sunDir.x * 0.82 + 0.18, max(-sunDir.y * 0.70 + 0.34, 0.28), -sunDir.z * 0.82 + 0.12));
    vec3 lightDir = (sunDir.y > -0.06) ? sunDir : moonDir;
    vec3 sunCol = g.uSunColorExp.rgb;
    float sunVis = smoothstep(-0.08, 0.08, sunDir.y);
    float moonVis = mix(0.25, 1.0, smoothstep(0.42, 0.02, sunDir.y) + g.uHorizonStar.w * 0.6);
    vec3 cLit = g.uCloudLitVol.rgb;
    vec3 cShade = g.uCloudShadeSpd.rgb;

    float muSun = dot(rd, sunDir);
    float muMoon = dot(rd, moonDir);
    float phaseSun = mix(hgPhase(muSun, -0.22), hgPhase(muSun, 0.68), 0.72) * 2.3 + 0.55;
    float phaseMoon = mix(hgPhase(muMoon, -0.15), hgPhase(muMoon, 0.62), 0.68) * 1.45 + 0.25;

    float trans = 1.0;
    vec3 lightAccum = vec3(0.0);
    float avgDist = 0.0, wDist = 0.0;

    for (int i = 0; i < 40; ++i) {
        if (i >= steps || trans < 0.025) break;
        float t = tMin + (float(i) + jitter) * dt;
        vec3 p = ro + rd * t;
        float dens = cloudDensity(p, time, cov);
        if (dens > 0.004) {
            float opt = 0.0;
            for (int li = 0; li < 4; ++li) {
                if (li >= lSteps) break;
                opt += cloudDensity(p + lightDir * (float(li) * 46.0 + 30.0), time, cov) * 46.0;
            }
            float beer = exp(-opt * 0.026);
            float powder = 1.0 - exp(-dens * 2.0);
            float hSun = clamp((p.y - 250.0) / 430.0, 0.0, 1.0);
            float sunL = mix(0.26, 1.42, beer * (0.62 + 0.38 * powder)) * phaseSun * sunVis;
            float moonL = mix(0.10, 0.68, beer) * phaseMoon * moonVis;
            vec3 col = mix(cShade * (0.8 + 0.35 * hSun), cLit * sunCol * 1.28, clamp(sunL * 0.55, 0.0, 1.0));
            col += vec3(0.46, 0.60, 0.88) * moonL * 0.38;
            float stepT = exp(-dens * dt * 0.0112);
            float w = trans * (1.0 - stepT);
            lightAccum += w * col;
            avgDist += w * t;
            wDist += w;
            trans *= stepT;
        }
    }

    float alpha = 1.0 - trans;
    if (alpha < 0.004) { fragColor = vec4(0.0); return; }
    float distMean = wDist > 0.001 ? avgDist / wDist : tMax;
    float hFade = (ro.y >= 250.0 && ro.y <= 680.0) ? 1.0 : smoothstep(0.012, 0.14, abs(rd.y));
    float haze = smoothstep(1400.0, 4400.0, distMean);
    vec3 finalRgb = mix(lightAccum, g.uFogColorDens.rgb * alpha, haze * 0.58) * hFade;
    fragColor = vec4(max(finalRgb, 0.0), clamp(alpha * hFade, 0.0, 0.94));
}
