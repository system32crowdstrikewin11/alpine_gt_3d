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
    ivec4 uFlags; // z=isGrass, w=useAlphaTex (0 crown/shrub, 1 bark, 2 boulder)
} pc;

layout(set = 1, binding = 0) uniform sampler2D uBarkTex;
layout(set = 1, binding = 1) uniform sampler2D uBarkNrmTex;
layout(set = 1, binding = 2) uniform sampler2D uRockNrmTex;
layout(set = 1, binding = 3) uniform sampler2D uShadowMap;
layout(set = 1, binding = 4) uniform sampler2D uSSAOMap;
layout(set = 1, binding = 5) uniform sampler2D uNoiseTex;

layout(location = 0) in vec3 vWPos;
layout(location = 1) in vec3 vWNorm;
layout(location = 2) in vec2 vUv;
layout(location = 3) in vec3 vCol;
layout(location = 4) in float vHue;
layout(location = 5) in float vGrassH;

layout(location = 0) out vec4 fragColor;

float ignHash(vec2 p) {
    return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

float computeShadow(vec3 wpos, vec3 N, vec3 sunDir) {
    float rawNdotL = dot(N, sunDir);
    if (rawNdotL <= 0.0) return 0.0;
    float slopeBias = mix(0.08, 0.34, 1.0 - clamp(rawNdotL, 0.0, 1.0));
    vec3 biasedPos = wpos + N * slopeBias;
    vec4 ls = g.uLightVP * vec4(biasedPos, 1.0);
    vec3 proj = ls.xyz / max(ls.w, 1e-5);
    vec2 uv = proj.xy * 0.5 + 0.5;
    float z = proj.z;
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0 || z < 0.0 || z > 1.0) return 1.0;
    float texel = g.uInvScreenFlags.z;
    float bias = 0.001 + 0.0012 * (1.0 - clamp(rawNdotL, 0.0, 1.0));
    float ang = ignHash(gl_FragCoord.xy) * 6.2831853;
    mat2 rot = mat2(cos(ang), -sin(ang), sin(ang), cos(ang));
    float sum = 0.0;
    for (int i = 0; i < 12; ++i) {
        float r = sqrt((float(i) + 0.5) / 12.0) * texel * 2.5;
        float th = float(i) * 2.3999632;
        vec2 off = rot * (vec2(cos(th), sin(th)) * r);
        sum += (z - bias <= texture(uShadowMap, uv + off).r) ? 1.0 : 0.0;
    }
    return sum / 12.0;
}

vec3 perturbNormal(vec3 N, vec3 p, vec2 uv, vec3 mapN, float strength) {
    vec3 dp1 = dFdx(p);
    vec3 dp2 = dFdy(p);
    vec2 duv1 = dFdx(uv);
    vec2 duv2 = dFdy(uv);
    vec3 T = cross(dp2, N) * duv1.x + cross(N, dp1) * duv2.x;
    vec3 B = cross(dp2, N) * duv1.y + cross(N, dp1) * duv2.y;
    float invmax = inversesqrt(max(dot(T, T), dot(B, B)) + 1e-8);
    mat3 TBN = mat3(T * invmax, B * invmax, N);
    return normalize(TBN * vec3((mapN.xy * 2.0 - 1.0) * strength, mapN.z * 2.0 - 1.0));
}

void main() {
    if (g.uRenderFlags.z > 0.5 && vWPos.y < g.uCarFwdClipY.w) discard;

    vec3 N = normalize(vWNorm);
    vec3 V = normalize(g.uCamPosTime.xyz - vWPos);
    vec3 sunDir = normalize(g.uSunDirInt.xyz);
    vec3 sunColor = g.uSunColorExp.rgb;
    float sunInt = g.uSunDirInt.w;
    vec3 horizon = g.uHorizonStar.rgb;
    vec3 skyAmb = g.uSkyAmbBoost.rgb;
    vec3 ground = g.uGroundLamp.rgb;
    float ambBoost = g.uSkyAmbBoost.w;
    vec3 fogColor = g.uFogColorDens.rgb;
    float fogDens = g.uFogColorDens.w;
    float dist = length(g.uCamPosTime.xyz - vWPos);

    int matKind = pc.uFlags.w; // 0 foliage/grass, 1 bark, 2 boulder
    vec3 albedo = vCol;
    if (matKind == 1) {
        albedo = texture(uBarkTex, vUv).rgb * vCol;
        N = perturbNormal(N, vWPos, vUv, texture(uBarkNrmTex, vUv).rgb, 1.05);
    } else if (matKind == 2) {
        N = perturbNormal(N, vWPos, vWPos.xz * 0.25, texture(uRockNrmTex, vWPos.xz * 0.25).rgb, 0.82);
        albedo *= 0.82 + 0.34 * texture(uNoiseTex, vWPos.xz * 0.14).r;
    } else {
        vec3 warm = vec3(1.0 + (vHue - 0.5) * 0.24, 1.0 + (vHue - 0.5) * 0.12, 1.0 - (vHue - 0.5) * 0.22);
        albedo *= warm;
    }

    float ssao = 1.0;
    if (g.uInvScreenFlags.w > 0.5 && g.uRenderFlags.x < 0.5) {
        ssao = texture(uSSAOMap, gl_FragCoord.xy * g.uInvScreenFlags.xy).r;
    }
    float totalAO = clamp(ssao * mix(0.58, 1.0, vGrassH), 0.20, 1.0);
    float shadow = (g.uRenderFlags.x > 0.5 || dist > 105.0) ? 1.0 : computeShadow(vWPos, N, sunDir);
    float NdotL = max(dot(N, sunDir), 0.0);
    float NdotV = max(dot(N, V), 0.001);

    vec3 amb = albedo * mix(ground, skyAmb, N.y * 0.5 + 0.5) * ambBoost * totalAO;
    vec3 diff = albedo * sunColor * sunInt * NdotL * shadow;

    // Thickness-modulated backlit foliage subsurface scattering
    vec3 sss = vec3(0.0);
    if (matKind == 0) {
        float back = pow(clamp(dot(V, -sunDir), 1e-6, 1.0), 2.5);
        float thick = mix(0.32, 1.0, vGrassH);
        sss = vec3(0.55, 0.88, 0.22) * sunColor * back * thick * (0.45 + 0.55 * shadow) * 0.52;
    }

    // Grazing-angle atmospheric Fresnel rim on canopies & boulders
    vec3 rim = vec3(0.0);
    if (matKind == 0 || matKind == 2) {
        float rAmt = pow(max(1.0 - NdotV, 1e-6), 3.4) * clamp(N.y * 0.5 + 0.5, 0.0, 1.0) * totalAO;
        rim = mix(horizon, sunColor, 0.58) * rAmt * (matKind == 0 ? 0.28 : 0.18);
    }

    vec3 col = amb + diff + sss + rim;
    float fogT = 1.0 - exp(-pow(max(dist * fogDens, 1e-6), 1.32));
    col = mix(col, fogColor, clamp(fogT, 0.0, 0.96));
    fragColor = vec4(max(col, 0.0), 1.0);
}
