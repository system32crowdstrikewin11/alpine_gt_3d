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
} g;

layout(push_constant) uniform DrawPush {
    mat4 uModel;
    vec4 uBaseMetal;  // xyz = charForwardXZ, w = outlineScale
    vec4 uFlakeRough; // xyz = charRightXZ,   w = unused
    vec4 uEmissiveCC; // rgb = rimTint, w = rimStrength
    ivec4 uFlags;     // x = partId (0=Body, 1=Hair, 2=Face)
} pc;

// [0]BodyDiff [1]BodyLM [2]BodyRamp [3]HairDiff [4]HairLM [5]HairRamp [6]FaceDiff [7]FaceSDF [8]MetalMap
layout(set = 1, binding = 0) uniform sampler2D uToonTex[9];
layout(set = 1, binding = 1) uniform sampler2D uShadowMap;

layout(location = 0) in vec3 vWPos;
layout(location = 1) in vec3 vWNorm;
layout(location = 2) in vec2 vUv;
layout(location = 3) in vec3 vCol;

layout(location = 0) out vec4 fragColor;

float sampleSoftShadow(vec3 wPos, vec3 N) {
    vec4 lp = g.uLightVP * vec4(wPos + N * 0.06, 1.0);
    vec3 p = lp.xyz / max(lp.w, 1e-4);
    p.xy = p.xy * 0.5 + 0.5;
    if (p.x < 0.0 || p.x > 1.0 || p.y < 0.0 || p.y > 1.0 || p.z < 0.0 || p.z > 1.0) return 1.0;
    float d = texture(uShadowMap, p.xy).r;
    return (p.z - 0.0012 > d) ? 0.55 : 1.0;
}

float rampRowV(float matIdAlpha, float nightT) {
    float row = 4.0;
    if (matIdAlpha < 0.15)      row = 0.0;
    else if (matIdAlpha < 0.40) row = 1.0;
    else if (matIdAlpha < 0.65) row = 2.0;
    else if (matIdAlpha < 0.85) row = 3.0;
    else                        row = 4.0;
    float baseRow = (nightT > 0.5) ? (5.0 + row) : row;
    return clamp((baseRow + 0.5) / 10.0, 0.05, 0.95);
}

void main() {
    int partId = pc.uFlags.x;
    vec3 N = normalize(vWNorm);
    vec3 V = normalize(g.uCamPosTime.xyz - vWPos);
    vec3 L = normalize(g.uSunDirInt.xyz);
    vec3 H = normalize(V + L);
    float NdotV = max(dot(N, V), 0.001);
    float NdotH = max(dot(N, H), 0.0);
    float nightT = smoothstep(0.18, 0.03, L.y);

    vec3 sunCol = mix(vec3(1.0), g.uSunColorExp.rgb, 0.45);
    float envLum = clamp(mix(0.95, 0.48, nightT) * g.uSkyAmbBoost.w, 0.35, 1.25);

    vec3 outCol = vec3(1.0);

    // UNIVERSAL_ANIME_EYE: Shade bone-12 pupils cleanly regardless of whether iris lives in Body, Hair or Face texture!
    if (vCol.r > 0.72 && partId != 3) {
        vec3 eyeAlb;
        if (partId == 2)      eyeAlb = pow(max(texture(uToonTex[6], vUv).rgb, vec3(1e-6)), vec3(2.2));
        else if (partId == 1) eyeAlb = pow(max(texture(uToonTex[3], vUv).rgb, vec3(1e-6)), vec3(2.2));
        else                  eyeAlb = pow(max(texture(uToonTex[0], vUv).rgb, vec3(1e-6)), vec3(2.2));

        // Soft anime upper-eyelid shadow gradient + luminous Sora-Drift dual eye catchlights!
        float upperLid = smoothstep(-0.08, 0.52, vWNorm.y);
        eyeAlb *= mix(vec3(1.06), vec3(0.56, 0.54, 0.68), upperLid * 0.68);
        vec3 viewR = normalize(cross(vec3(0.0, 1.0, 0.0), V));
        vec3 hDir1 = normalize(V + vec3(0.0, 0.24, 0.0) + viewR * 0.22);
        vec3 hDir2 = normalize(V - vec3(0.0, 0.20, 0.0) - viewR * 0.18);
        float glint1 = smoothstep(0.968, 0.986, dot(N, hDir1));
        float glint2 = smoothstep(0.984, 0.994, dot(N, hDir2)) * 0.65;
        vec3 eyeOut = eyeAlb * sunCol * envLum * 1.12 + vec3(1.0, 1.02, 1.08) * (glint1 + glint2) * 0.95;

        // Smooth top-to-bottom natural anime eyelid blink wipe!
        float blink = clamp(pc.uBaseMetal.y, 0.0, 1.0);
        if (blink > 0.02) {
            float lidDrop = smoothstep(1.0 - blink * 1.25, 0.85 - blink * 1.25, vWNorm.y * 0.5 + 0.5);
            vec3 skinLid = vec3(0.84, 0.68, 0.62) * sunCol * envLum;
            float lashEdge = smoothstep(0.0, 0.18, lidDrop) * smoothstep(0.45, 0.18, lidDrop);
            eyeOut = mix(eyeOut, mix(skinLid, vec3(0.04, 0.03, 0.06), lashEdge * 0.85), clamp(lidDrop * blink * 1.4, 0.0, 1.0));
        }
        fragColor = vec4(eyeOut, 1.0);
        return;
    }

    if (partId == 2) {
        vec4 faceS = texture(uToonTex[6], vUv);
        vec3 alb = pow(max(faceS.rgb, vec3(1e-6)), vec3(2.2));
        // Face SDF shadow lookup (smooth anime nose/cheek shadow from Genshin FaceLightmap)
        vec2 fFwd = normalize(vec2(pc.uBaseMetal.x, pc.uBaseMetal.z) + vec2(1e-5, 0.0));
        vec2 fRgt = normalize(vec2(pc.uFlakeRough.x, pc.uFlakeRough.z) + vec2(1e-5, 0.0));
        vec2 lDir2 = normalize(vec2(L.x, L.z) + vec2(1e-5, 0.0));
        float fDotL = dot(fFwd, lDir2);
        float rDotL = dot(fRgt, lDir2);
        vec2 sdfUv = (rDotL < 0.0) ? vec2(1.0 - vUv.x, vUv.y) : vUv;
        float sdf = texture(uToonTex[7], sdfUv).r;
        float faceThresh = 1.0 - (fDotL * 0.5 + 0.5);
        float faceLit = smoothstep(faceThresh - 0.055, faceThresh + 0.055, sdf);
        // Keep faces warmly lit even in shadow & add Sora Drift subsurface skin scatter!
        vec3 warmSkinShade = mix(vec3(0.86, 0.69, 0.73), vec3(0.62, 0.64, 0.82), nightT);
        float sssEdge = smoothstep(0.0, 0.45, faceLit) * smoothstep(1.0, 0.45, faceLit);
        vec3 sssGlow = alb * vec3(0.36, 0.10, 0.08) * sssEdge * (1.0 - nightT * 0.6);
        outCol = (alb * mix(warmSkinShade, vec3(1.06, 1.03, 1.00), faceLit) + sssGlow) * sunCol * envLum;
    } else if (partId == 3) {
        // Genshin Cutscene Realistic Fluffy Coat Fur (Anastasya shell fur: fine strand cutout + velvet rim!)
        vec2 fp = vUv * 240.0;
        vec2 fi = floor(fp), ff = fract(fp);
        float h1 = fract(sin(dot(fi, vec2(127.1, 311.7))) * 43758.5453);
        float h2 = fract(sin(dot(floor(vUv * 520.0), vec2(269.5, 183.3))) * 43758.5453);
        float strand = h1 * 0.62 + h2 * 0.38;
        float rimView = 1.0 - NdotV;
        // Feathered silhouette fur tips (inspired by Sora Drift FUR strand cards!)
        if (strand < mix(0.18, 0.56, smoothstep(0.35, 0.92, rimView))) discard;
        vec3 alb = pow(max(texture(uToonTex[0], vUv).rgb, vec3(1e-6)), vec3(2.2));
        float wrapL = clamp(dot(N, L) * 0.55 + 0.55, 0.18, 1.0);
        float sh = sampleSoftShadow(vWPos, N);
        float furRootAO = mix(0.74, 1.12, strand);
        float sheen = pow(rimView, 2.2) * (0.45 + 0.55 * wrapL);
        vec3 fuzzTint = mix(alb * vec3(1.08, 1.06, 1.12), vec3(1.0), 0.35);
        outCol = (alb * furRootAO * mix(0.62, 1.08, wrapL * sh) + fuzzTint * sheen * 0.62) * sunCol * envLum;
    } else {
        // Genshin Body (0) & Hair (1) Ramp LUT + Metal MatCap + Hair Angel-Ring
        vec4 diffS = (partId == 0) ? texture(uToonTex[0], vUv) : texture(uToonTex[3], vUv);
        vec4 lm    = (partId == 0) ? texture(uToonTex[1], vUv) : texture(uToonTex[4], vUv);
        vec3 alb   = pow(max(diffS.rgb, vec3(1e-6)), vec3(2.2));

        float halfL = dot(N, L) * 0.5 + 0.5;
        float bakedAO = smoothstep(0.04, 0.52, lm.g);
        float sh = sampleSoftShadow(vWPos, N);
        float rampU = clamp(halfL * mix(0.45, 1.0, bakedAO) * sh, 0.02, 0.98);
        float rampV = rampRowV(lm.a, nightT);
        vec3 rampCol = (partId == 0) ? texture(uToonTex[2], vec2(rampU, rampV)).rgb
                                     : texture(uToonTex[5], vec2(rampU, rampV)).rgb;
        rampCol = pow(max(rampCol, vec3(1e-6)), vec3(2.2));
        float litMask = smoothstep(0.44, 0.54, rampU);
        outCol = alb * mix(rampCol * 0.92, vec3(1.04), litMask) * sunCol * envLum;

        if (lm.r > 0.85) {
            vec3 viewN = normalize(mat3(g.uView) * N);
            vec2 matUv = clamp(viewN.xy * 0.48 + 0.5, vec2(0.02), vec2(0.98));
            vec3 mc = pow(max(texture(uToonTex[8], matUv).rgb, vec3(1e-6)), vec3(2.0));
            outCol = mix(outCol, alb * mc * 2.15 * sunCol * envLum, smoothstep(0.85, 0.95, lm.r));
        } else {
            float specPow = mix(6.0, 48.0, lm.r);
            float specStep = smoothstep(0.55, 0.72, pow(max(NdotH, 1e-6), specPow));
            outCol += alb * sunCol * specStep * lm.b * 0.65 * litMask * envLum;
        }

        if (partId == 1) {
            vec3 viewN = normalize(mat3(g.uView) * N);
            float ring = smoothstep(0.76, 0.92, 1.0 - abs(viewN.y - 0.28)) * lm.b * litMask;
            outCol += mix(alb, vec3(1.0), 0.55) * ring * 0.48 * envLum;
        }
    }

    float rim = smoothstep(0.58, 0.86, 1.0 - NdotV) * clamp(dot(N, L) * 0.5 + 0.65, 0.25, 1.0);
    vec3 rimCol = mix(g.uHorizonStar.rgb, vec3(0.82, 0.92, 1.0), 0.45);
    outCol += rimCol * rim * 0.34 * envLum;

    float dCam = length(vWPos - g.uCamPosTime.xyz);
    float fogF = clamp(1.0 - exp(-dCam * g.uFogColorDens.w * 0.65), 0.0, 0.75);
    outCol = mix(outCol, g.uFogColorDens.rgb, fogF);

    if (any(isnan(outCol)) || any(isinf(outCol))) outCol = vec3(0.8);
    fragColor = vec4(clamp(outCol, 0.0, 12.0), 1.0);
}
