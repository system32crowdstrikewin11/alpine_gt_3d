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
layout(set = 1, binding = 1) uniform sampler2D uShadowMap;
layout(set = 1, binding = 2) uniform sampler2D uNoiseTex;

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 fragColor;

float ignHash(vec2 fc) {
    return fract(52.9829189 * fract(dot(fc, vec2(0.06711056, 0.00583715))));
}

float hgPhase(float cosTheta, float gv) {
    float g2 = gv * gv;
    return (1.0 - g2) / max(4.0 * 3.14159265 * pow(max(1.0 + g2 - 2.0 * gv * cosTheta, 0.001), 1.5), 1e-4);
}

void main() {
    float d = texture(uDepth, vUv).r;
    vec4 clip = vec4(vUv * 2.0 - 1.0, min(d, 0.9999), 1.0);
    vec4 wp = g.uInvVP * clip;
    vec3 endPos = wp.xyz / max(wp.w, 1e-4);
    vec3 ro = g.uCamPosTime.xyz;
    vec3 ray = endPos - ro;
    float rayLen = length(ray);
    float maxDist = min(rayLen, 240.0);
    vec3 rd = ray / max(rayLen, 1e-4);
    vec3 sunDir = normalize(g.uSunDirInt.xyz);
    float time = g.uCamPosTime.w;
    float lampPower = g.uGroundLamp.w;
    float wWet = g.uWeatherParams.x;
    float wFogBoost = (g.uWeatherParams.z > 2.5 && g.uWeatherParams.z < 3.5) ? 1.85 : (1.0 + wWet * 0.45);

    float ign = ignHash(gl_FragCoord.xy);
    int steps = max(int(g.uQualityParams.z), 8);
    float stepLen = maxDist / float(steps);
    float mu = dot(rd, sunDir);
    float phase = hgPhase(mu, 0.76); // crisp forward crepuscular sunbeams!
    float sunVis = smoothstep(-0.04, 0.09, sunDir.y);

    vec3 hl0 = g.uHlPos0HalfL.xyz;
    vec3 hl1 = g.uHlPos1Boost.xyz;
    vec3 hlDir = g.uHlDirSkipCum.xyz;
    float hlActive = smoothstep(0.20, 0.85, max(lampPower, wWet * 1.1));
    float nightFactor = smoothstep(0.32, -0.05, sunDir.y);

    vec3 accum = vec3(0.0);
    for (int i = 0; i < 24; ++i) {
        if (i >= steps) break;
        float dist = (float(i) + ign) * stepLen;
        vec3 p = ro + rd * dist;
        float hDens = exp(-max(p.y - 6.0, 0.0) * 0.020);
        float mist = 0.56 + 0.44 * texture(uNoiseTex, p.xz * 0.0034 + vec2(time * 0.014, -time * 0.008)).g;
        float dens = hDens * mist * 0.0062 * wFogBoost; float nearFade = smoothstep(6.0, 70.0, dist);

        // 1) Shadow-aware 3D crepuscular sun shafts (carved by viaduct, trees, buildings, car!)
        vec4 lp = g.uLightVP * vec4(p, 1.0);
        vec3 sp = lp.xyz / max(lp.w, 1e-4);
        vec2 suv = sp.xy * 0.5 + 0.5;
        float lit = 1.0;
        if (suv.x > 0.0 && suv.x < 1.0 && suv.y > 0.0 && suv.y < 1.0 && sp.z > 0.0 && sp.z < 1.0) {
            float sd = texture(uShadowMap, suv).r;
            lit = (sp.z - 0.0022 > sd) ? 0.04 : 1.0;
        }
        vec3 scatCol = mix(g.uFogColorDens.rgb, g.uSunColorExp.rgb * 1.24, 0.68);
        accum += scatCol * lit * dens * stepLen * (0.04 + phase * 0.80) * sunVis * nearFade * 0.45;

        // 2) Volumetric Car Headlight Shafts (visible in Sunset, Blue Hour, Rain, Storm, Fog!)
        if (hlActive > 0.02 && dist < 44.0) {
            for (int hi = 0; hi < 2; ++hi) {
                vec3 hp = (hi == 0) ? hl0 : hl1;
                vec3 toP = p - hp;
                float d2 = dot(toP, toP);
                if (d2 < 900.0 && d2 > 0.3) {
                    float dH = sqrt(d2);
                    float cone = smoothstep(0.86, 0.985, dot(toP / dH, hlDir));
                    float att = cone * exp(-dH * 0.11) * dens * stepLen * 4.4;
                    accum += vec3(1.0, 0.92, 0.72) * att * hlActive;
                }
            }
        }

        // 3) Volumetric Apex City neon haze halos (sunset/blue hour/rain!)
        if ((nightFactor > 0.05 || wWet > 0.3) && p.x < -280.0 && p.x > -520.0 && p.z > -420.0 && p.z < 30.0) {
            float cityBand = exp(-max(p.y - 34.0, 0.0) * 0.042);
            float sway = 0.5 + 0.5 * sin(p.z * 0.04 + time * 0.85);
            vec3 neonCol = mix(vec3(0.14, 0.68, 1.0), vec3(1.0, 0.32, 0.58), sway);
            accum += neonCol * cityBand * dens * stepLen * (0.10 + nightFactor * 0.34);
        }
    }

    // 4) Screen-Space Radial Occlusion-Aware Crepuscular Godrays (piercing peaks, forests & skyscrapers!)
    if (sunVis > 0.02 && mu > -0.10) {
        vec4 sunClip = g.uViewProj * vec4(ro + sunDir * 900.0, 1.0);
        if (sunClip.w > 0.1) {
            vec2 sunUv = (sunClip.xy / sunClip.w) * 0.5 + 0.5;
            vec2 delta = (sunUv - vUv);
            float raySpan = length(delta);
            // Clamp step vector cleanly so rays stay coherent even when sun is just off-screen
            vec2 stepUv = (delta / float(16)) * min(1.0, 0.95 / max(raySpan, 0.001));
            vec2 sUv = vUv + stepUv * ign;
            float illum = 0.0;
            float decay = 1.0;
            for (int ri = 0; ri < 16; ++ri) {
                vec2 cl = clamp(sUv, vec2(0.002), vec2(0.998));
                float inBounds = step(0.0, sUv.x) * step(sUv.x, 1.0) * step(0.0, sUv.y) * step(sUv.y, 1.0);
                float zS = texture(uDepth, cl).r;
                float skyOpen = smoothstep(0.9986, 0.9997, zS) * inBounds;
                // Modulate subtly with drifting atmospheric cloud streaks for realistic shafts
                float cloudBreak = 0.68 + 0.32 * texture(uNoiseTex, cl * 2.2 + vec2(time * 0.007, 0.0)).r;
                illum += skyOpen * cloudBreak * decay;
                decay *= 0.90;
                sUv += stepUv;
            }
            illum /= 10.5;
            float facingSun = smoothstep(0.06, 0.72, mu);
            float goldenBoost = 1.0 + 0.55 * smoothstep(0.45, 0.08, sunDir.y);
            // Stronger against occluded silhouettes/mountains, gentle on pure open sky so clouds stay crisp!
            float fgMask = mix(1.0, 0.28, smoothstep(0.9985, 0.9998, d));
            vec3 rayCol = mix(g.uSunColorExp.rgb, g.uCloudLitVol.rgb, 0.25);
            accum += rayCol * illum * facingSun * goldenBoost * fgMask * sunVis * 0.07 * wFogBoost;
        }
    }

    // Boost plasma atmospheric rear haze
    float bo = g.uHlPos1Boost.w;
    if (bo > 0.05 && maxDist > 2.0) {
        vec3 ex = g.uCarPosWaterY.xyz - g.uCarFwdClipY.xyz * 3.0 + vec3(0.0, 0.35, 0.0);
        float tC = clamp(dot(ex - ro, rd), 0.0, maxDist);
        float dEx = length(ro + rd * tC - ex);
        accum += mix(vec3(0.24, 0.76, 1.0), vec3(1.0, 0.42, 0.14), clamp(dEx * 0.18, 0.0, 1.0)) * exp(-dEx * 0.55) * bo * 0.22;
    }
    fragColor = vec4(clamp(accum * clamp(g.uCloudLitVol.w, 0.18, 0.55), 0.0, 0.24), 1.0);
}
