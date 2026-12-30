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
    vec4 uSunColorExp; // w = exposure
    vec4 uZenithCov;
    vec4 uHorizonStar;
    vec4 uGroundLamp;
    vec4 uSkyAmbBoost;
    vec4 uFogColorDens;
    vec4 uCloudLitVol;
    vec4 uCloudShadeSpd; // w = speedFx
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
    vec4 uGradeVxParams; // x = gradeMode (0=CINEMA,1=VIVID,2=NOIR,3=CLEAN), y = todIdx, z = vxgiActive, w = bloomBoost
    vec4 uMblurParams;   // x = motionBlur (0..1), y = speedBlur, z = isOnFoot, w = clearcoatBoost
    vec4 uCustomGfxParams; // x = waterDetail, y = shadowEnabled, z = bloomEnabled, w = exposureMul
} g;

layout(set = 1, binding = 0) uniform sampler2D uScene;
layout(set = 1, binding = 1) uniform sampler2D uBloom;
layout(set = 1, binding = 2) uniform sampler2D uBloomWide;
layout(set = 1, binding = 3) uniform sampler2D uDepth;

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 fragColor;

float ignHash(vec2 fc) {
    return fract(52.9829189 * fract(dot(fc, vec2(0.06711056, 0.00583715))));
}

vec3 agxDefaultContrastApprox(vec3 x) {
    vec3 x2 = x * x;
    vec3 x4 = x2 * x2;
    return + 15.5     * x4 * x2
           - 40.14    * x4 * x
           + 31.96    * x4
           - 6.868    * x2 * x
           + 0.4298   * x2
           + 0.1191   * x
           - 0.00232;
}

// True LUT-free AgX Filmic Tone Mapper (graceful cinematic highlight roll-off without neon yellow/red clipping!)
vec3 acesToneMap(vec3 val) {
    const mat3 agx_mat = mat3(
        0.842479062253094, 0.0423282422610123, 0.0423756549057051,
        0.0784335999999992, 0.878468636469772, 0.0784336,
        0.0792237451477643, 0.0791661274605434, 0.879142973793104);
    const mat3 agx_mat_inv = mat3(
        1.19687900512017, -0.0528968517574562, -0.0529716355144438,
        -0.0980208811401368, 1.15190312990417, -0.0980434501171241,
        -0.0990297440797205, -0.0989611768448433, 1.15107367264116);
    const float min_ev = -12.47393;
    const float max_ev =  4.026069;
    vec3 v = max(agx_mat * max(val, vec3(0.0)), vec3(1e-10));
    v = clamp((log2(v) - min_ev) / (max_ev - min_ev), 0.0, 1.0);
    v = agxDefaultContrastApprox(v);
    v = clamp(agx_mat_inv * v, 0.0, 1.0);
    // Punchy photographic look in AgX display space, then decode back to linear for downstream grade + sRGB out
    float luma = dot(v, vec3(0.2126, 0.7152, 0.0722));
    v = pow(max(v, vec3(1e-6)), vec3(1.10));
    v = clamp(mix(vec3(luma), v, 1.12), 0.0, 1.0);
    return pow(max(v, vec3(1e-6)), vec3(2.2));
}

vec3 applyColorGrade(vec3 col, int gradeMode, int todIdx, float wWet) {
    float lum = dot(col, vec3(0.2126, 0.7152, 0.0722));
    float shMask = 1.0 - smoothstep(0.05, 0.45, lum);
    float hiMask = smoothstep(0.45, 0.96, lum);

    if (gradeMode == 3) {
        // CLEAN neutral ACES look
        col = mix(vec3(lum), col, 1.04);
        return clamp(col, 0.0, 1.0);
    }

    // Per-ToD cinematic Lift / Gamma / Gain + split toning
    vec3 lift = vec3(0.0);
    vec3 gain = vec3(1.0);
    vec3 shTint = vec3(0.95, 0.98, 1.06);
    vec3 hiTint = vec3(1.05, 1.01, 0.94);
    float sat = 1.14;
    float sCurve = 0.24;

    if (todIdx == 0) {         // GOLDEN: natural golden-hour warmth without clipping bright paint/walls
        shTint = vec3(0.92, 0.97, 1.06); hiTint = vec3(1.04, 1.01, 0.94); sat = 1.10; lift = vec3(-0.005, -0.004, -0.002);
    } else if (todIdx == 1) {  // ALPINE DAY: crisp cobalt sky, clean alpine punch
        shTint = vec3(0.94, 0.98, 1.06); hiTint = vec3(1.03, 1.02, 0.98); sat = 1.12;
    } else if (todIdx == 2) {  // SUNSET: fiery coral-gold highs, indigo-violet shadows
        shTint = vec3(0.94, 0.90, 1.12); hiTint = vec3(1.10, 0.97, 0.88); sat = 1.20;
    } else {                   // BLUE HOUR: deep electric cyan-indigo, warm tungsten highlights
        shTint = vec3(0.84, 0.96, 1.14); hiTint = vec3(1.09, 0.98, 0.92); sat = 1.22;
        lift = vec3(-0.008, -0.004, 0.010);
    }
    if (wWet > 0.5) {
        shTint = mix(shTint, vec3(0.88, 0.96, 1.08), 0.45);
        sat += 0.04;
    }

    if (gradeMode == 1) {      // VIVID: vibrant motorsport broadcast punch
        sat *= 1.40; sCurve = 0.36;
        gain = vec3(1.06, 1.05, 1.08);
        lift = vec3(-0.012, -0.008, -0.004);
    } else if (gradeMode == 2) { // NOIR: moody cyan-steel neo-noir
        sat = 0.32; sCurve = 0.44;
        shTint = vec3(0.84, 0.94, 1.14);
        hiTint = vec3(1.08, 1.00, 0.92);
    }

    col = max(col + lift * shMask, vec3(0.0)) * gain;
    col *= mix(vec3(1.0), shTint, shMask * 0.55);
    col *= mix(vec3(1.0), hiTint, hiMask * 0.45);
    lum = dot(col, vec3(0.2126, 0.7152, 0.0722));
    col = clamp(mix(vec3(lum), col, sat), 0.0, 1.0);
    col = mix(col, col * col * (3.0 - 2.0 * col), sCurve);
    return clamp(col, 0.0, 1.0);
}

void main() {
    vec2 cen = vUv - 0.5;
    float d = length(cen);
    float sfx = g.uCloudShadeSpd.w;
    float bo = g.uHlPos1Boost.w;
    vec3 scene;
    float caAmt = max(sfx, bo * 0.45);
    if (caAmt > 0.01) {
        vec2 ch = cen * d * 0.0085 * caAmt;
        scene.r = texture(uScene, vUv + ch).r;
        scene.g = texture(uScene, vUv).g;
        scene.b = texture(uScene, vUv - ch).b;
    } else {
        scene = texture(uScene, vUv).rgb;
    }

    // Per-pixel GPU velocity motion blur via depth reprojection (uPrevVP * uInvVP) + boost radial streak
    float mbStr = clamp(g.uMblurParams.x, 0.0, 1.0);
    float radStr = clamp(g.uMblurParams.y, 0.0, 1.0);
    if (mbStr > 0.01 && g.uRtExtra.w > 0.5) {
        float dz = texture(uDepth, vUv).r;
        vec2 vel = vec2(0.0);
        if (dz < 0.99995) {
            vec4 clip = vec4(vUv * 2.0 - 1.0, min(dz, 0.9999), 1.0);
            vec4 wp = g.uInvVP * clip;
            wp.xyz /= (abs(wp.w) > 1e-4 ? wp.w : 1e-4);
            vec4 pclip = g.uPrevVP * vec4(wp.xyz, 1.0);
            if (pclip.w > 1e-3) {
                vec2 pUv = (pclip.xy / pclip.w) * 0.5 + 0.5;
                vel = (vUv - pUv) * mbStr * 0.58;
            }
            // Keep player vehicle sharp in chase camera while streaking background/road/foliage
            if (g.uMblurParams.z < 0.5) {
                float carDist = length(wp.xyz - g.uCarPosWaterY.xyz);
                float isCar = 1.0 - smoothstep(2.05, 3.35, carDist);
                vel *= mix(1.0, 0.08, isCar);
            }
            if (dz > 0.9997) vel *= 0.28;
        }
        // Drift & speed radial edge streak (keeps center car sharp, streaks asphalt & trees!)
        vel += cen * (radStr * 0.025 + bo * 0.012) * mbStr * smoothstep(0.16, 0.70, d);
        float vLen = length(vel);
        if (vLen > 0.044) vel *= (0.044 / vLen);
        if (vLen > 0.0012) {
            float jit = ignHash(gl_FragCoord.xy) - 0.5;
            vec3 acc = scene;
            float wSum = 1.0;
            const int kTaps = 5;
            for (int i = 0; i < kTaps; ++i) {
                float t = ((float(i) + 0.5 + jit * 0.75) / float(kTaps)) * 2.0 - 1.0;
                vec2 suv = clamp(vUv + vel * t, vec2(0.001), vec2(0.999));
                float w = 1.0 - abs(t) * 0.42;
                acc += clamp(texture(uScene, suv).rgb, 0.0, 16.0) * w;
                wSum += w;
            }
            scene = acc / wSum;
        }
    }

    vec3 bloom = vec3(0.0);
    if (g.uCustomGfxParams.z > 0.5) {
        vec3 bloomTight = texture(uBloom, vUv).rgb;
        vec3 bloomWide  = texture(uBloomWide, vUv).rgb;
        if (!(bloomTight.r >= 0.0 && bloomTight.r < 64.0)) bloomTight.r = 0.0;
        if (!(bloomTight.g >= 0.0 && bloomTight.g < 64.0)) bloomTight.g = 0.0;
        if (!(bloomTight.b >= 0.0 && bloomTight.b < 64.0)) bloomTight.b = 0.0;
        if (!(bloomWide.r >= 0.0 && bloomWide.r < 64.0)) bloomWide.r = 0.0;
        if (!(bloomWide.g >= 0.0 && bloomWide.g < 64.0)) bloomWide.g = 0.0;
        if (!(bloomWide.b >= 0.0 && bloomWide.b < 64.0)) bloomWide.b = 0.0;
        float bMul = clamp(g.uGradeVxParams.w, 0.0, 1.4);
        bloom = (clamp(bloomTight, 0.0, 8.0) * 0.34 + clamp(bloomWide, 0.0, 8.0) * 0.22) * bMul;
    }

    if (!(scene.r >= 0.0 && scene.r < 128.0)) scene.r = 0.0;
    if (!(scene.g >= 0.0 && scene.g < 128.0)) scene.g = 0.0;
    if (!(scene.b >= 0.0 && scene.b < 128.0)) scene.b = 0.0;
    float expMul = clamp(g.uCustomGfxParams.w, 0.35, 2.5);
    vec3 hdr = (clamp(scene, 0.0, 24.0) + bloom) * g.uSunColorExp.w * expMul;
    vec3 col = acesToneMap(hdr);

    int gradeMode = int(g.uGradeVxParams.x + 0.5);
    int todIdx    = int(g.uGradeVxParams.y + 0.5);
    col = applyColorGrade(col, gradeMode, todIdx, g.uWeatherParams.x);

    // Subtle filmic lens vignette + speed focus darkening
    float rainMist = smoothstep(0.5, 1.0, g.uWeatherParams.z) * (1.0 - smoothstep(2.5, 3.0, g.uWeatherParams.z));
    if (rainMist > 0.01) {
        // Subtle cool misty cinema veil + gentle raindrop moisture contrast on lens
        col = mix(col, mix(col, vec3(0.18, 0.22, 0.28), 0.12), rainMist * smoothstep(0.22, 0.85, d));
    }
    float vig = smoothstep(1.02, 0.30, d * (0.94 + sfx * 0.36 + bo * 0.12 + rainMist * 0.08));
    col *= mix(0.79, 1.0, vig);
    // Encode sRGB manually for UNORM swapchain / PNG dump consistency
    col = pow(max(col, vec3(1e-6)), vec3(1.0 / 2.2));
    fragColor = vec4(col, 1.0);
}
