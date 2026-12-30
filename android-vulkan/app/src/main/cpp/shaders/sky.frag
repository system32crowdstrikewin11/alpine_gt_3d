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

layout(set = 1, binding = 0) uniform sampler2D uNoiseTex;
layout(set = 1, binding = 1) uniform sampler2D uSkyHdri;

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 fragColor;

float hash21(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

vec3 auroraCurtain(vec3 rd, float t) {
    float el = degrees(asin(clamp(rd.y, 0.0, 1.0)));
    if (el < 5.0) return vec3(0.0);
    float az = atan(rd.x, rd.z) / 6.2831853;
    vec3 acc = vec3(0.0);
    for (int k = 0; k < 2; ++k) {
        float fk = float(k);
        float n1 = texture(uNoiseTex, vec2(az + t * 0.0012 + fk * 0.19, 0.13 + fk * 0.31)).r;
        float n2 = texture(uNoiseTex, vec2(az * 2.1 + t * 0.0020, 0.39 + fk * 0.22)).g;
        float low = 14.0 + fk * 16.0 + (n1 - 0.5) * 30.0 + (n2 - 0.5) * 6.0;
        float d = el - low;
        float ray = texture(uNoiseTex, vec2(az * 10.0 + t * 0.004, 0.25 + el * 0.0012 + fk * 0.4)).b * 0.6
                  + texture(uNoiseTex, vec2(az * 28.0 - t * 0.005, 0.77 + fk * 0.17)).a * 0.4;
        float body = smoothstep(-5.0, 3.0, d) * exp(-max(d, 0.0) / (12.0 * (0.45 + 0.9 * ray)));
        float on = smoothstep(0.40, 0.62, texture(uNoiseTex, vec2(az * 2.0 + t * 0.0008, 0.52 + fk * 0.2)).r);
        vec3 tone = mix(vec3(0.10, 0.96, 0.76), vec3(0.18, 0.50, 0.98), smoothstep(2.0, 18.0, d));
        tone = mix(tone, vec3(0.64, 0.28, 0.96), smoothstep(14.0, 32.0, d) * 0.7);
        acc += tone * body * (0.28 + 0.95 * ray * ray) * on * (k == 0 ? 0.85 : 0.60);
    }
    return acc * smoothstep(5.0, 13.0, el);
}

void main() {
    vec2 ndc = vUv * 2.0 - 1.0;
    vec4 pFar = g.uInvVP * vec4(ndc, 1.0, 1.0);
    vec4 pNear = g.uInvVP * vec4(ndc, 0.0, 1.0);
    vec3 rd = normalize(pFar.xyz / pFar.w - pNear.xyz / pNear.w);

    vec3 sunDir = normalize(g.uSunDirInt.xyz);
    vec3 sunColor = g.uSunColorExp.rgb;
    float sunVis = smoothstep(-0.08, 0.05, sunDir.y);
    vec3 zenith = g.uZenithCov.rgb;
    vec3 horizon = g.uHorizonStar.rgb;
    vec3 ground = g.uGroundLamp.rgb;
    float time = g.uCamPosTime.w;
    float starAlpha = g.uHorizonStar.w;
    float skipCumulus = g.uHlDirSkipCum.w;
    float wWet = clamp(g.uWeatherParams.x, 0.0, 1.0);
    float cloudCover = clamp(g.uZenithCov.w, 0.0, 1.0);

    // Opposite elevated lunar direction (visible prominently in Sunset / Blue Hour / Night, subtle in Day!)
    vec3 moonDir = normalize(vec3(-sunDir.x * 0.82 + 0.18, max(-sunDir.y * 0.70 + 0.34, 0.28), -sunDir.z * 0.82 + 0.12));

    // Real Daytime HDRI Sky Dome (citrus_orchard_road_puresky) physically re-graded per Time of Day!
    float h = clamp(rd.y, 0.0, 1.0);
    float todF = g.uGradeVxParams.y;
    vec3 procSky = mix(horizon, zenith, pow(max(h, 1e-6), 0.48));

    // Rotate HDRI azimuth gently per ToD so sun & bright clouds sit naturally
    float azOff = (todF < 0.5) ? 0.12 : ((todF < 1.5) ? 0.0 : ((todF < 2.5) ? 0.55 : 0.78));
    float uH = fract(atan(rd.z, rd.x) / 6.2831853 + 0.5 + azOff);
    // Clamp lower V slightly above horizon trees in the EXR so only pure sky/clouds show
    float vH = clamp(acos(clamp(rd.y, -0.05, 1.0)) / 3.14159265, 0.002, 0.485);
    vec3 hdri = pow(max(texture(uSkyHdri, vec2(uH, vH)).rgb, vec3(1e-6)), vec3(2.2));
    // Re-expand highlight dynamic range from tonemapped sky JPG
    float hdriLum = dot(hdri, vec3(0.2126, 0.7152, 0.0722));
    hdri *= (1.0 + smoothstep(0.42, 0.96, hdriLum) * 1.15);

    vec3 gradedHdri = hdri;
    if (todF < 0.5) {
        // GOLDEN HOUR: warm amber-peach horizon & golden cloud tops (matches 91751.png!)
        vec3 warmSky = hdri * vec3(1.22, 0.94, 0.70);
        gradedHdri = mix(warmSky, mix(horizon * 1.05, warmSky * 1.12, smoothstep(0.0, 0.36, h)), 0.52);
    } else if (todF < 1.5) {
        // ALPINE DAY: crisp natural blue daytime HDRI sky
        gradedHdri = hdri * vec3(0.98, 1.02, 1.08);
    } else if (todF < 2.5) {
        // SUNSET: rose-amber horizon, coral-gold clouds, violet zenith (matches 91751.png!)
        vec3 sunTone = mix(vec3(1.38, 0.62, 0.46), vec3(0.42, 0.36, 0.72), smoothstep(0.04, 0.58, h));
        gradedHdri = mix(procSky * 0.92, hdri * sunTone * 1.18, 0.68);
    } else {
        // BLUE HOUR: deep cobalt-indigo twilight sky preserving subtle HDRI cloud silhouettes
        gradedHdri = mix(procSky, hdri * vec3(0.18, 0.28, 0.58), 0.42);
    }

    // Weather state masks: 0=CLEAR, 1=RAIN, 2=STORM, 3=FOG, 4=SNOW
    float wIdx   = g.uWeatherParams.z;
    float lFlash = clamp(g.uWeatherParams.w, 0.0, 1.5);
    float isRain  = smoothstep(0.5, 1.0, wIdx) * (1.0 - smoothstep(2.5, 3.0, wIdx));
    float isStorm = smoothstep(1.5, 2.0, wIdx) * (1.0 - smoothstep(2.5, 3.0, wIdx));
    float isFog   = smoothstep(2.5, 3.0, wIdx) * (1.0 - smoothstep(3.5, 4.0, wIdx));
    float isSnow  = smoothstep(3.5, 4.0, wIdx);
    float overcast = clamp(isRain * 0.90 + isStorm * 0.10 + isFog * 0.72 + isSnow * 0.78, 0.0, 1.0);

    vec3 col = mix(procSky, gradedHdri, smoothstep(-0.02, 0.14, rd.y) * (1.0 - overcast * 0.92));

    // Synthesize a photorealistic multi-layer Overcast / Storm HDRI Dome when raining, storming, foggy or snowing!
    float mu = max(dot(rd, sunDir), 0.0);
    if (overcast > 0.01) {
        float dayLum = (todF > 2.5) ? 0.24 : ((todF > 1.5) ? 0.52 : ((todF < 0.5) ? 0.74 : 0.95));
        // Borrow real photographic cloud detail from desaturated HDRI + drifting dual-layer nimbostratus
        float hdriStruct = dot(hdri, vec3(0.299, 0.587, 0.114));
        vec2 suv1 = rd.xz / (max(rd.y, 0.035) + 0.22) * 0.34 + vec2(time * 0.014, time * 0.006);
        vec2 suv2 = rd.xz / (max(rd.y, 0.035) + 0.16) * 0.78 - vec2(time * 0.022, -time * 0.009);
        float st1 = texture(uNoiseTex, suv1).r;
        float st2 = texture(uNoiseTex, suv2).g;
        float st3 = texture(uNoiseTex, suv1 * 2.4 + vec2(st2 * 0.25)).b;
        float stratus = clamp(st1 * 0.50 + st2 * 0.32 + st3 * 0.18, 0.0, 1.0);
        float cloudBreak = clamp(mix(stratus, hdriStruct * 0.85, 0.32), 0.0, 1.0);

        vec3 ovZenith  = mix(vec3(0.11, 0.14, 0.19), vec3(0.055, 0.070, 0.105), isStorm) * dayLum;
        vec3 ovHorizon = mix(vec3(0.36, 0.41, 0.47), vec3(0.20, 0.24, 0.30), isStorm) * dayLum;
        if (isSnow > 0.5) {
            ovZenith  = vec3(0.32, 0.37, 0.45) * dayLum;
            ovHorizon = vec3(0.64, 0.69, 0.76) * dayLum;
        }
        vec3 ovBase = mix(ovHorizon, ovZenith, pow(max(h, 1e-6), 0.42));
        // Dark rain-heavy cloud bellies + soft silver-grey cloud breaks (classic rainy HDRI lighting!)
        vec3 rainBelly = ovZenith * mix(0.68, 0.42, isStorm);
        vec3 rainSilver = mix(ovHorizon * 1.38, vec3(0.72, 0.78, 0.86) * dayLum, 0.45);
        vec3 ovDome = mix(rainBelly, rainSilver, smoothstep(0.24, 0.82, cloudBreak));
        ovDome = mix(ovBase, ovDome, smoothstep(0.0, 0.16, h));
        // Soft diffuse solar glow behind overcast clouds (no hard clear-sky disc!)
        ovDome += mix(vec3(0.82, 0.86, 0.92), sunColor, 0.32) * pow(max(mu, 1e-6), 2.8) * 0.32 * sunVis * dayLum * (1.0 - isStorm * 0.55);
        // Dramatic in-cloud lightning sheet illumination during STORM
        if (lFlash > 0.01) {
            float sheet = smoothstep(0.35, 0.88, st1 * 0.6 + st2 * 0.4) * smoothstep(0.04, 0.45, h);
            ovDome += vec3(0.55, 0.72, 1.05) * lFlash * (0.45 + 1.85 * sheet);
        }
        col = mix(col, ovDome, overcast);
    }

    if (rd.y < 0.0) {
        vec3 gndMix = mix(horizon * 0.92, ground, smoothstep(0.0, -0.35, rd.y));
        col = mix(gndMix, col * 0.45 + ground * 0.35, overcast * 0.65);
    }
    // Warm sunlit horizon glow band (fades out completely under overcast rain/storm)
    float sunsetBand = smoothstep(0.48, 0.04, sunDir.y) * exp(-abs(rd.y) * 8.0) * (1.0 - overcast * 0.92);
    col += mix(horizon, sunColor, 0.58) * sunsetBand * (0.28 + 0.34 * mu);

    // Physical Sun: Mie forward scatter + glowing corona + limb-darkened solar disk (hidden behind storm deck!)
    float stormDim = mix(1.0, 0.04, overcast);
    col += sunColor * pow(max(mu, 1e-6), 6.0) * 0.28 * stormDim * (0.4 + 0.6 * sunVis);
    col += sunColor * pow(max(mu, 1e-6), 56.0) * 0.92 * stormDim * sunVis;
    col += sunColor * pow(max(mu, 1e-6), 420.0) * 2.4 * stormDim * sunVis;
    float sunDiscEdge = smoothstep(0.9986, 0.99945, mu);
    if (sunDiscEdge > 0.001 && sunVis > 0.01 && stormDim > 0.08) {
        float cosAng = clamp((mu - 0.9986) / (1.0 - 0.9986), 0.0, 1.0);
        float limb = mix(0.62, 1.0, sqrt(cosAng));
        col += sunColor * sunDiscEdge * limb * 16.5 * sunVis * stormDim;
    }

    // Procedural Moon: maria plains, highlands, subtle craters, solar phase illumination & Earthshine!
    float muMoon = dot(rd, moonDir);
    float moonNightBoost = mix(0.28, 1.0, smoothstep(0.45, 0.05, sunDir.y) + starAlpha * 0.65);
    // Cool lunar atmospheric aureole
    col += vec3(0.46, 0.58, 0.86) * pow(max(muMoon, 0.0), 18.0) * 0.09 * moonNightBoost * stormDim;
    col += vec3(0.66, 0.78, 1.00) * pow(max(muMoon, 0.0), 220.0) * 0.24 * moonNightBoost * stormDim;
    float moonR = 0.044; // generous crisp angular radius (~2.5 deg) so clearly visible & reflected in water/car!
    float moonCosEdge = cos(moonR);
    if (muMoon > moonCosEdge && rd.y > 0.01) {
        vec3 mRight = normalize(cross(vec3(0.0, 1.0, 0.0), moonDir));
        vec3 mUp = cross(moonDir, mRight);
        vec3 rel = rd - moonDir;
        vec2 mUv = vec2(dot(rel, mRight), dot(rel, mUp)) / sin(moonR);
        float r2 = dot(mUv, mUv);
        if (r2 < 1.0) {
            float z = sqrt(max(1.0 - r2, 0.0));
            vec3 mN = normalize(mRight * mUv.x + mUp * mUv.y + moonDir * z);
            // Lunar surface albedo via noise256: dark basaltic maria + cratered bright highlands
            vec2 sUv = mUv * 0.32 + vec2(0.42, 0.19);
            float maria = texture(uNoiseTex, sUv).r;
            float detail = texture(uNoiseTex, sUv * 3.1 + 0.27).g;
            float crater = smoothstep(0.62, 0.86, texture(uNoiseTex, sUv * 6.3 + 0.71).b);
            vec3 mAlb = mix(vec3(0.44, 0.46, 0.50), vec3(0.92, 0.94, 0.98), smoothstep(0.32, 0.74, maria));
            mAlb *= mix(0.84, 1.12, detail) * mix(1.0, 0.78, crater * 0.65);
            // Realistic soft phase terminator (slightly gibbous toward sun) + Earthshine on dark limb
            vec3 phaseLight = normalize(sunDir * 0.65 + vec3(0.35, 0.25, 0.25));
            float phase = smoothstep(-0.18, 0.24, dot(mN, phaseLight));
            float limbAA = smoothstep(1.0, 0.90, sqrt(r2));
            vec3 moonLit = mAlb * (mix(0.14, 1.42, phase) + 0.14 * smoothstep(0.2, 0.8, z));
            float dayBlend = mix(0.32, 1.0, clamp(moonNightBoost, 0.0, 1.0));
            col = mix(col, moonLit * vec3(0.92, 0.95, 1.04) * dayBlend + col * (1.0 - dayBlend) * 0.55, limbAA * (0.45 + 0.55 * moonNightBoost) * stormDim);
        }
    }

    // Night/Blue-hour starfield + soft Milky Way band
    if (starAlpha > 0.01 && rd.y > 0.04) {
        float mw = smoothstep(0.32, 0.0, abs(rd.x * 0.65 - rd.y * 0.55 + 0.22));
        float mwN = texture(uNoiseTex, rd.xz * 1.4 + 0.15).r;
        col += vec3(0.28, 0.36, 0.62) * mw * mwN * starAlpha * 0.22 * smoothstep(0.04, 0.25, rd.y);
        vec2 suv = floor(rd.xz / max(rd.y, 0.08) * 145.0);
        float st = hash21(suv);
        if (st > 0.9925) {
            float tw = 0.6 + 0.4 * sin(time * 2.8 + st * 900.0);
            vec3 stCol = st > 0.997 ? vec3(1.0, 0.90, 0.78) : vec3(0.84, 0.92, 1.0);
            col += stCol * starAlpha * tw * smoothstep(0.04, 0.28, rd.y) * 1.65;
        }
    }

    // Subtle high-altitude wispy cirrus & cubemap cloud layer (fast noise256 lookup!)
    if (rd.y > 0.025) {
        vec2 cuv = rd.xz / (rd.y + 0.18) * 0.40 + vec2(time * 0.004, time * 0.002);
        float c1 = texture(uNoiseTex, cuv).r;
        float c2 = texture(uNoiseTex, cuv * 2.3 + 0.41).g;
        float c3 = texture(uNoiseTex, cuv * 4.8 + 0.17).b;
        float cloud = smoothstep(0.62 - cloudCover * 0.28, 0.88, c1 * 0.58 + c2 * 0.30 + c3 * 0.12);
        if (skipCumulus > 0.5) cloud *= 0.30;
        float sunGlow = pow(max(mu, 1e-6), 4.0) * sunVis;
        float moonGlow = pow(max(muMoon, 0.0), 6.0) * moonNightBoost;
        vec3 cCol = mix(g.uCloudShadeSpd.rgb, g.uCloudLitVol.rgb, smoothstep(0.35, 0.85, c1) * 0.6 + sunGlow * 0.45);
        cCol += vec3(0.45, 0.58, 0.85) * moonGlow * 0.28;
        col = mix(col, cCol, cloud * smoothstep(0.025, 0.20, rd.y) * 0.76);
    }

    if (g.uGradeVxParams.y > 2.5) col += auroraCurtain(rd, g.uCamPosTime.w) * 0.55 * (1.0 - overcast * 0.90);
    fragColor = vec4(max(col, 0.0), 1.0);
}
