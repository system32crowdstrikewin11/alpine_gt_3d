#version 460
#ifdef USE_RAY_QUERY
#extension GL_EXT_ray_query : require
#endif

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
    vec4 uWaterWakePosStr; // xyz = car water wake pos, w = strength 0..1
    vec4 uRtParams;        // x = rtActive, y = ssrActive, z = rtQuality, w = carWaterDepth
    mat4 uPrevVP;
    vec4 uJitterParams;
    vec4 uFsrParams;
    vec4 uPrevCarPosWet;   // w = car.wetness
    vec4 uWakeNodes[6];    // xyz = world pos, w = strength 0..1
    vec4 uRtExtra;         // x = rtMode (0=OFF,1=HW,2=CS), y = fsrMode, z = frameIdxF, w = prevValid
    vec4 uWeatherParams;   // x = roadWetness, y = snowCover, z = weatherIdx (0..4), w = lightningFlash
    vec4 uVoxelOriginSz;
    vec4 uGradeVxParams;
    vec4 uMblurParams;
    vec4 uCustomGfxParams;
} g;

layout(push_constant) uniform DrawPush {
    mat4 uModel;
    vec4 uBaseMetal;
    vec4 uFlakeRough;
    vec4 uEmissiveCC;
    ivec4 uFlags; // x=matMode (0 road/std, 1 terrain, 2 car paint, 3 car solid, 4 water, 5 emissive, 6 city facade, 7 neon billboard), y=useTex
} pc;

layout(set = 1, binding = 0) uniform sampler2D uAlbedoTex;
layout(set = 1, binding = 1) uniform sampler2D uNormalTex;
layout(set = 1, binding = 2) uniform sampler2D uRoughTex;
layout(set = 1, binding = 3) uniform sampler2D uTerrainTex;
layout(set = 1, binding = 4) uniform sampler2D uRockTex;
layout(set = 1, binding = 5) uniform sampler2D uShadowMap;
layout(set = 1, binding = 6) uniform sampler2D uSSAOMap;
layout(set = 1, binding = 7) uniform samplerCube uEnvCube;
layout(set = 1, binding = 8) uniform sampler2D uRockNrmTex;
layout(set = 1, binding = 9) uniform sampler2D uPlanarRefl;
layout(set = 1, binding = 10) uniform sampler2D uNoiseTex;
layout(set = 1, binding = 11) uniform sampler2D uRtReflTex; // denoised HW-RT / CS-RT / PT specular reflection buffer!
layout(set = 1, binding = 12) uniform sampler2D uPtGiTex;   // denoised 2-bounce PT indirect diffuse GI buffer!
layout(set = 1, binding = 13) uniform sampler3D uVoxelTex;  // 32x16x32 VXGI 3D radiance clipmap!
layout(set = 1, binding = 14) uniform sampler2D uBakedLightmap; // 256x256 baked horizon AO (R), static sun vis (G), bounce (B)

#ifdef USE_RAY_QUERY
struct RtMat {
    vec4 baseKind;   // rgb=albedo, w=kind
    vec4 roughMetal; // x=rough, y=metal, z=emissive, w=matFlags
    uvec4 geomInfo;  // x=vertOff, y=idxOff, z=texId, w=0
};
layout(set = 2, binding = 0) uniform accelerationStructureEXT uTLAS;
layout(set = 2, binding = 1, std430) readonly buffer RtMatBuf {
    RtMat mats[];
} uRtMats;
layout(set = 2, binding = 2, std430) readonly buffer RtVertBuf { vec4 vdata[]; } uRtVerts;
layout(set = 2, binding = 3, std430) readonly buffer RtIdxBuf { uint idxs[]; } uRtIdx;
#endif

layout(location = 0) in vec3 vWPos;
layout(location = 1) in vec3 vWNorm;
layout(location = 2) in vec2 vUv;
layout(location = 3) in vec3 vCol;
layout(location = 4) in vec4 vReflClip;

layout(location = 0) out vec4 fragColor;

const float PI = 3.14159265359;

float hash21(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}
float ignHash(vec2 fc) {
    return fract(52.9829189 * fract(dot(fc, vec2(0.06711056, 0.00583715))));
}

float worleyCell(vec2 p) {
    vec2 n = floor(p), f = fract(p);
    float md = 1.0;
    for (int j = -1; j <= 1; ++j) {
        for (int i = -1; i <= 1; ++i) {
            vec2 gOff = vec2(float(i), float(j));
            float h = hash21(n + gOff);
            vec2 o = 0.5 + 0.42 * sin(vec2(h * 6.2831, h * 17.31));
            vec2 r = gOff + o - f;
            md = min(md, dot(r, r));
        }
    }
    return sqrt(md);
}
float evalCaustics(vec2 pos, float t) {
    mat2 rot = mat2(0.82, -0.57, 0.57, 0.82);
    float c1 = worleyCell(pos * 0.24 + vec2(t * 0.34, -t * 0.22));
    float c2 = worleyCell((rot * pos) * 0.31 + vec2(-t * 0.27, t * 0.31));
    float net = pow(clamp(c1 * 0.55 + c2 * 0.55, 0.0, 1.0), 3.4);
    return clamp(net * 2.8, 0.0, 1.8);
}

float D_GGX(float NdotH, float r) {
    float a = r * r;
    float a2 = a * a;
    float denom = NdotH * NdotH * (a2 - 1.0) + 1.0;
    return a2 / max(PI * denom * denom, 1e-5);
}
float G_SchlickGGX(float NdotV, float r) {
    float k = ((r + 1.0) * (r + 1.0)) * 0.125;
    return NdotV / max(NdotV * (1.0 - k) + k, 1e-5);
}
vec3 F_Schlick(float cosT, vec3 F0) {
    return F0 + (1.0 - F0) * pow(clamp(1.0 - cosT, 0.0, 1.0), 5.0);
}
vec3 F_SchlickRough(float cosT, vec3 F0, float r) {
    return F0 + (max(vec3(1.0 - r), F0) - F0) * pow(clamp(1.0 - cosT, 0.0, 1.0), 5.0);
}
vec3 sampleEnvLod(vec3 R, float rough, float isCubePass, vec3 zenith, vec3 horizon, vec3 ground) {
    if (isCubePass > 0.5) {
        float e = clamp(R.y, -1.0, 1.0);
        return e >= 0.0 ? mix(horizon, zenith, pow(max(e, 1e-6), 0.65)) : mix(horizon * 0.72, ground, smoothstep(0.0, -0.35, e));
    }
    return clamp(textureLod(uEnvCube, R, rough * 5.2).rgb, 0.0, 3.0);
}

vec3 applyAerialFog(vec3 col, vec3 wPos, vec3 camPos, vec3 sunDir, vec3 sunCol, vec3 fogCol, float fogDens) {
    vec3 toV = wPos - camPos;
    float d = length(toV);
    vec3 rd = toV / max(d, 1e-4);
    float hFactor = exp(-max(wPos.y + 8.0, 0.0) * 0.0085);
    float f = 1.0 - exp(-pow(max(d * fogDens * (0.68 + 0.55 * hFactor), 1e-6), 1.32));
    f = clamp(f, 0.0, 0.94);
    float sunScatter = pow(max(dot(rd, sunDir), 1e-6), 6.0) * 0.42;
    return mix(col, fogCol + sunCol * sunScatter, f);
}

vec3 sampleVoxelGI(vec3 wPos, vec3 N, vec3 R, out vec3 outSpec, out float outAO) {
    outSpec = vec3(0.0);
    outAO = 1.0;
    if (g.uGradeVxParams.z < 0.5) return vec3(0.0);
    float cell = max(g.uVoxelOriginSz.w, 1.0);
    vec3 ext = vec3(32.0, 16.0, 32.0) * cell;
    vec3 uvBase = (wPos - g.uVoxelOriginSz.xyz) / ext;
    if (any(lessThan(uvBase, vec3(0.01))) || any(greaterThan(uvBase, vec3(0.99)))) return vec3(0.0);
    float edge = min(min(min(uvBase.x, 1.0 - uvBase.x), min(uvBase.z, 1.0 - uvBase.z)), min(uvBase.y, 1.0 - uvBase.y));
    float fade = smoothstep(0.01, 0.16, edge);

    vec3 uv1 = clamp((wPos + N * (cell * 0.9) - g.uVoxelOriginSz.xyz) / ext, vec3(0.01), vec3(0.99));
    vec3 uv2 = clamp((wPos + N * (cell * 2.2) - g.uVoxelOriginSz.xyz) / ext, vec3(0.01), vec3(0.99));
    vec4 v1 = texture(uVoxelTex, uv1);
    vec4 v2 = texture(uVoxelTex, uv2);
    vec3 diff = (v1.rgb * 0.65 + v2.rgb * 0.55) * fade;
    outAO = mix(1.0, clamp(1.0 - (v1.a * 0.42 + v2.a * 0.24), 0.45, 1.0), fade);

    vec3 uvr1 = clamp((wPos + R * (cell * 1.4) - g.uVoxelOriginSz.xyz) / ext, vec3(0.01), vec3(0.99));
    vec3 uvr2 = clamp((wPos + R * (cell * 3.4) - g.uVoxelOriginSz.xyz) / ext, vec3(0.01), vec3(0.99));
    vec3 uvr3 = clamp((wPos + R * (cell * 6.0) - g.uVoxelOriginSz.xyz) / ext, vec3(0.01), vec3(0.99));
    outSpec = (texture(uVoxelTex, uvr1).rgb * 0.48 + texture(uVoxelTex, uvr2).rgb * 0.36 + texture(uVoxelTex, uvr3).rgb * 0.26) * fade;
    return diff;
}

#ifdef USE_RAY_QUERY
float rtTraceShadow(vec3 origin, vec3 dir, float tMin, float tMax, uint mask) {
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, uTLAS, gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsOpaqueEXT, mask, origin, tMin, dir, tMax);
    while (rayQueryProceedEXT(rq)) {}
    return (rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionNoneEXT) ? 1.0 : 0.0;
}

float rtTraceSoftSunShadow(vec3 wPos, vec3 N, vec3 sunDir, bool selfIgnoreCar) {
    float ndl = dot(N, sunDir);
    if (ndl <= 0.0 || g.uCustomGfxParams.y < 0.5) return 0.0;
    uint mask = selfIgnoreCar ? 0xFDu : 0xFFu;
    vec3 orig = wPos + N * 0.18;
    vec3 up = abs(sunDir.y) < 0.92 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 T = normalize(cross(up, sunDir));
    vec3 B = cross(sunDir, T);
    float sunDiskR = mix(0.020, 0.036, smoothstep(0.45, 0.08, sunDir.y));
    int samples = (g.uRtParams.z > 1.5) ? 6 : ((g.uRtParams.z > 0.5) ? 4 : 2);
    float sum = 0.0;
    const float kGolden = 2.39996323;
    float rot = ignHash(gl_FragCoord.xy) * 6.2831853;
    for (int i = 0; i < 6; ++i) {
        if (i >= samples) break;
        float r = sqrt((float(i) + 0.5) / float(samples)) * sunDiskR;
        float a = rot + float(i) * kGolden;
        vec3 jDir = normalize(sunDir + (T * cos(a) + B * sin(a)) * r);
        sum += rtTraceShadow(orig, jDir, 0.08, 220.0, mask);
    }
    return smoothstep(0.0, 1.0, sum / float(samples));
}

float rtTraceAO(vec3 wPos, vec3 N, bool selfIgnoreCar) {
    if (g.uRtParams.z < 0.5) return 1.0; // Balanced uses crisp bilateral SSAO
    uint mask = selfIgnoreCar ? 0xFDu : 0xFFu;
    vec3 up = abs(N.y) < 0.92 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 T = normalize(cross(up, N));
    vec3 B = cross(N, T);
    // Optimized: 2 rays on High, 3 rays on Ultra (down from 4 full-res rays!)
    int nRays = (g.uRtParams.z > 1.5) ? 3 : 2;
    float baseAng = ignHash(gl_FragCoord.xy + vec2(17.3, 41.9)) * 6.2831853;
    float occ = 0.0;
    for (int i = 0; i < 3; ++i) {
        if (i >= nRays) break;
        float a = baseAng + float(i) * (6.2831853 / float(nRays));
        float r = sqrt(0.35 + 0.55 * float(i) / max(float(nRays), 1.0));
        float z = sqrt(max(1.0 - r * r, 0.05));
        vec3 d = normalize(T * (cos(a) * r) + B * (sin(a) * r) + N * z);
        if (rtTraceShadow(wPos + N * 0.06, d, 0.06, 3.0, mask) < 0.5) occ += 1.0;
    }
    return 1.0 - (occ / float(nRays)) * 0.24;
}

vec3 rtTraceReflection(vec3 origin, vec3 dir, float rough, bool includePlayerCar,
                       vec3 sunDir, vec3 sunCol, float sunInt, vec3 zenith, vec3 horizon, vec3 ground,
                       vec3 skyAmb, vec3 fogCol, float fogDens, float isCubePass) {
    uint mask = includePlayerCar ? 0xFFu : 0xFDu;
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, uTLAS, gl_RayFlagsOpaqueEXT, mask, origin, 0.10, dir, 360.0);
    while (rayQueryProceedEXT(rq)) {}
    if (rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionNoneEXT) {
        return sampleEnvLod(dir, rough, isCubePass, zenith, horizon, ground);
    }
    float hitT = rayQueryGetIntersectionTEXT(rq, true);
    int id = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, true);
    int primId = rayQueryGetIntersectionPrimitiveIndexEXT(rq, true);
    vec2 bary = rayQueryGetIntersectionBarycentricsEXT(rq, true);
    mat4x3 w2o = rayQueryGetIntersectionWorldToObjectEXT(rq, true);
    RtMat m = uRtMats.mats[clamp(id, 0, 415)];
    uint i0 = uRtIdx.idxs[m.geomInfo.y + uint(primId) * 3u + 0u] + m.geomInfo.x;
    uint i1 = uRtIdx.idxs[m.geomInfo.y + uint(primId) * 3u + 1u] + m.geomInfo.x;
    uint i2 = uRtIdx.idxs[m.geomInfo.y + uint(primId) * 3u + 2u] + m.geomInfo.x;
    float w0 = 1.0 - bary.x - bary.y;
    vec3 objN = normalize(uRtVerts.vdata[i0*3u+1u].xyz * w0 + uRtVerts.vdata[i1*3u+1u].xyz * bary.x + uRtVerts.vdata[i2*3u+1u].xyz * bary.y);
    vec3 vcol = uRtVerts.vdata[i0*3u+2u].rgb * w0 + uRtVerts.vdata[i1*3u+2u].rgb * bary.x + uRtVerts.vdata[i2*3u+2u].rgb * bary.y;
    vec3 hitN = normalize(transpose(mat3(w2o)) * objN);
    if (dot(hitN, dir) > 0.0) hitN = -hitN;

    vec3 hitPos = origin + dir * hitT;
    float NdotL = max(dot(hitN, sunDir), 0.0);
    float lit = 0.0;
    if (NdotL > 0.01 && hitT < 130.0) {
        vec3 upS = abs(sunDir.y) < 0.92 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
        vec3 Ts = normalize(cross(upS, sunDir));
        vec3 Bs = cross(sunDir, Ts);
        float aS = ignHash(gl_FragCoord.xy + hitPos.xz) * 6.2831853;
        float rS = mix(0.022, 0.042, smoothstep(0.45, 0.08, sunDir.y));
        lit = 0.5 * (rtTraceShadow(hitPos + hitN * 0.09, normalize(sunDir + (Ts * cos(aS) + Bs * sin(aS)) * rS), 0.08, 180.0, mask)
                   + rtTraceShadow(hitPos + hitN * 0.09, normalize(sunDir - (Ts * cos(aS) + Bs * sin(aS)) * rS), 0.08, 180.0, mask));
    }
    float kind = m.baseKind.w;
    vec3 base = (kind == 4.0) ? vcol : m.baseKind.rgb * (0.35 + 0.65 * vcol);
    if (kind == 1.0) {
        float slope = clamp(1.0 - max(hitN.y, 0.0), 0.0, 1.0);
        base = mix(vec3(0.14, 0.28, 0.09), vec3(0.40, 0.38, 0.35), smoothstep(0.18, 0.48, slope));
        float wSnow = g.uWeatherParams.y;
        base = mix(base, vec3(0.92, 0.95, 0.99), smoothstep(72.0 - wSnow * 78.0, 118.0 - wSnow * 72.0, hitPos.y) * smoothstep(0.32, 0.76, hitN.y));
    }
    float ambBoost = max(g.uSkyAmbBoost.w, 0.85);
    vec3 amb = mix(ground, skyAmb, hitN.y * 0.5 + 0.5) * ambBoost * (kind == 4.0 ? 1.18 : 0.98);
    float sss = (kind == 4.0) ? (0.14 + pow(max(dot(-dir, -sunDir), 0.0), 2.5) * 0.36) : 0.0;
    vec3 sun = sunCol * sunInt * (NdotL * lit * ((kind == 6.0 || kind == 7.0) ? 0.82 : 0.72) + sss);
    vec3 col = base * (amb + sun);
    if (kind == 6.0 || kind == 7.0 || m.roughMetal.w >= 1.0) {
        vec3 R2 = reflect(dir, hitN);
        col += sampleEnvLod(R2, m.roughMetal.x, isCubePass, zenith, horizon, ground) * 0.72;
    }
    return applyAerialFog(col, hitPos, origin, sunDir, sunCol, fogCol, fogDens);
}
#endif

float computeShadowPCF(vec3 wPos, vec3 N, vec3 sunDir, float NdotL, float distCam, float isCubePass, float shadowTexel) {
    if (isCubePass > 0.5 || distCam > 78.0) return 1.0;
    float clampedNdotL = clamp(NdotL, (sunDir.y < 0.25) ? 0.35 : 0.0, 1.0);
    vec3 biasedPos = wPos + N * mix(0.08, 0.35, 1.0 - clampedNdotL);
    vec4 lightPos = g.uLightVP * vec4(biasedPos, 1.0);
    vec3 p = lightPos.xyz / max(lightPos.w, 1e-4);
    p.xy = p.xy * 0.5 + 0.5;
    if (p.x < 0.0 || p.x > 1.0 || p.y < 0.0 || p.y > 1.0 || p.z < 0.0 || p.z > 1.0) return 1.0;
    float bias = (sunDir.y < 0.25) ? 0.00055 : 0.00030;
    float ang = ignHash(gl_FragCoord.xy) * 6.2831853;
    float ca = cos(ang), sa = sin(ang);
    mat2 rot = mat2(ca, -sa, sa, ca);
    vec2 ts = vec2(2.3 * shadowTexel);
    const vec2 taps[9] = vec2[9](
        vec2(0.0, 0.0), vec2(0.95, 0.31), vec2(-0.81, 0.58),
        vec2(-0.31, -0.95), vec2(0.59, -0.81), vec2(1.75, -0.45),
        vec2(-1.62, -0.78), vec2(0.45, 1.75), vec2(-0.92, 1.54)
    );
    int nTaps = (g.uRtParams.z > 1.5) ? 9 : 4;
    float sh = 0.0;
    for (int i = 0; i < 9; ++i) {
        if (i >= nTaps) break;
        float d = texture(uShadowMap, p.xy + (rot * taps[i]) * ts).r;
        sh += (p.z - bias > d) ? 0.0 : 1.0;
    }
    return mix(sh / float(nTaps), 1.0, smoothstep(44.0, 72.0, distCam));
}

layout(constant_id = 0) const int kSpecMatMode = -1;

void main() {
    float time = g.uCamPosTime.w;
    vec3 camPos = g.uCamPosTime.xyz;
    vec3 sunDir = normalize(g.uSunDirInt.xyz);
    vec3 sunColor = g.uSunColorExp.rgb;
    float sunInt = g.uSunDirInt.w;
    vec3 zenith = g.uZenithCov.rgb;
    vec3 horizon = g.uHorizonStar.rgb;
    vec3 ground = g.uGroundLamp.rgb;
    vec3 skyAmb = g.uSkyAmbBoost.rgb;
    float ambBoost = g.uSkyAmbBoost.w;
    vec3 fogColor = g.uFogColorDens.rgb;
    float fogDens = g.uFogColorDens.w;
    float lampPower = g.uGroundLamp.w;
    float waterY = g.uCarPosWaterY.w;
    float isCubePass = g.uRenderFlags.x;
    float usePlanar = g.uRenderFlags.y;
    float clipEnabled = g.uRenderFlags.z;
    float aoEnabled = g.uInvScreenFlags.w;
    float shadowTexel = g.uInvScreenFlags.z;
    float rtActive = g.uRtParams.x;
    float ssrActive = g.uRtParams.y;

    if (clipEnabled > 0.5 && vWPos.y < g.uCarFwdClipY.w) discard;

    int matMode = (kSpecMatMode >= 0) ? kSpecMatMode : pc.uFlags.x;
    int useTex = pc.uFlags.y;

    vec3 N = normalize(vWNorm);
    vec3 V = normalize(camPos - vWPos);
    float distCam = length(camPos - vWPos);

    vec3 albedo = vCol;
    float rough = pc.uFlakeRough.w;
    float metal = pc.uBaseMetal.w;
    float clearcoat = pc.uEmissiveCC.w;
    float vAo = 1.0;
    float snowMaskOut = 0.0;
    vec3 emissive = pc.uEmissiveCC.rgb;

    vec2 suv = gl_FragCoord.xy * g.uInvScreenFlags.xy;
    float ssao = 1.0;
    if (aoEnabled > 0.5 && isCubePass < 0.5) {
        ssao = texture(uSSAOMap, suv).r;
    }

    // Deep grounded underbody contact shadow + sun-projected car footprint shadow
    float contactAO = 1.0;
    if (matMode == 0 || matMode == 1) {
        vec3 rel = vWPos - g.uCarPosWaterY.xyz;
        if (abs(rel.y) < 1.8) {
            float lx = dot(rel, g.uCarRightHalfW.xyz);
            float lz = dot(rel, g.uCarFwdClipY.xyz);
            float bx = max(abs(lx) - g.uCarRightHalfW.w * 0.95, 0.0);
            float bz = max(abs(lz) - g.uHlPos0HalfL.w * 0.96, 0.0);
            float bd = length(vec2(bx * 1.32, bz * 1.06));
            float hfade = smoothstep(1.25, 0.04, abs(rel.y));
            float coreDark = exp(-bd * bd * 3.8);
            vec2 sunXZ = normalize(sunDir.xz + vec2(1e-4));
            vec3 sRel = rel + vec3(sunXZ.x * 0.44, 0.0, sunXZ.y * 0.44);
            float slx = max(abs(dot(sRel, g.uCarRightHalfW.xyz)) - g.uCarRightHalfW.w * 1.04, 0.0);
            float slz = max(abs(dot(sRel, g.uCarFwdClipY.xyz))   - g.uHlPos0HalfL.w * 1.04, 0.0);
            float castSoft = exp(-(slx * slx * 2.4 + slz * slz * 1.9)) * 0.74 * smoothstep(0.05, 0.25, sunDir.y);
            contactAO *= mix(1.0, 0.04, clamp(max(coreDark, castSoft), 0.0, 1.0) * hfade);
        }
    }

    if (matMode == 0) {
        vec4 tCol = texture(uAlbedoTex, vUv);
        // Decode sRGB real asphalt/concrete photos into linear HDR space for rich dark contrast
        albedo = pow(max(tCol.rgb, vec3(1e-6)), vec3(1.92)) * 0.88 * vCol;
        float rm = texture(uRoughTex, vUv).r;
        rough = clamp(rm * pc.uFlakeRough.w * 0.86, 0.24, 0.94);
        vec3 nSample = texture(uNormalTex, vUv).xyz * 2.0 - 1.0;
        vec3 dPdx = dFdx(vWPos), dPdy = dFdy(vWPos);
        vec2 dUdx = dFdx(vUv), dUdy = dFdy(vUv);
        vec3 tRaw = dPdx * dUdy.y - dPdy * dUdx.y;
        float tLen2 = dot(tRaw, tRaw);
        if (tLen2 > 1e-8) {
            vec3 T = tRaw * inversesqrt(tLen2);
            vec3 B = normalize(cross(N, T) + vec3(0.0, 1e-6, 0.0));
            T = normalize(cross(B, N) + vec3(1e-6, 0.0, 0.0));
            float nStr = mix(0.95, 0.22, smoothstep(22.0, 150.0, distCam));
            N = normalize(N + (T * nSample.x + B * nSample.y) * nStr * 0.72);
        }
        // Dynamic Weather: Wet highway puddles + raindrop ripples (RAIN/STORM) OR shoulder snow slush (SNOW)!
        float wWet = g.uWeatherParams.x;
        float wSnow = g.uWeatherParams.y;
        float wMode = g.uWeatherParams.z;
        if (wWet > 0.05 && N.y > 0.65) {
            float pn1 = texture(uNoiseTex, vWPos.xz * 0.015).r;
            float pn2 = texture(uNoiseTex, vWPos.xz * 0.049 + vec2(3.1, 7.4)).g;
            float puddle = smoothstep(0.54 - wWet * 0.25, 0.70 - wWet * 0.23, pn1 * 0.68 + pn2 * 0.32);
            float wetFilm = clamp(wWet * 0.62 + puddle * 0.90, 0.0, 1.0);
            albedo *= mix(1.0, 0.36, wetFilm);
            rough = mix(rough, mix(0.22, 0.022, puddle), wetFilm);
            // Flatten asphalt micro-bumps inside standing mirror puddles!
            N = normalize(mix(N, vec3(0.0, 1.0, 0.0), puddle * wetFilm * 0.72));
            // Dual-frequency overlapping raindrop ripple rings inside puddles
            if ((wMode > 0.5 && wMode < 2.5) && puddle > 0.22 && distCam < 72.0) {
                float rFade = smoothstep(72.0, 16.0, distCam) * puddle;
                vec2 rp1 = vWPos.xz * 1.55;
                vec2 ri1 = floor(rp1); vec2 rf1 = fract(rp1) - 0.5;
                float rt1 = fract(time * 1.65 + hash21(ri1) * 6.0);
                float d1 = length(rf1) - rt1 * 0.48;
                float ring1 = sin(d1 * 38.0) * smoothstep(0.15, 0.0, abs(d1)) * (1.0 - rt1);
                vec2 rp2 = vWPos.xz * 2.45 + vec2(11.3, 4.7);
                vec2 ri2 = floor(rp2); vec2 rf2 = fract(rp2) - 0.5;
                float rt2 = fract(time * 2.10 + hash21(ri2) * 6.0);
                float d2 = length(rf2) - rt2 * 0.46;
                float ring2 = sin(d2 * 42.0) * smoothstep(0.14, 0.0, abs(d2)) * (1.0 - rt2);
                vec2 rGrad = rf1 * ring1 * 0.52 + rf2 * ring2 * 0.38;
                N = normalize(N + vec3(rGrad.x, 0.0, rGrad.y) * rFade);
            }
        }
        if (wSnow > 0.05 && N.y > 0.65) {
            float edgeSlush = smoothstep(0.32, 0.05, vUv.x) + smoothstep(0.68, 0.95, vUv.x);
            float sn = clamp(edgeSlush * (0.45 + 0.55 * texture(uNoiseTex, vWPos.xz * 0.09).r), 0.0, 1.0) * wSnow;
            albedo = mix(albedo, vec3(0.84, 0.88, 0.94), sn * 0.88);
            rough = mix(rough, 0.62, sn);
        }
        // Wet asphalt sheen inside & just exiting the Alpine River Ford + damp tire-wetness trail!
        if (vWPos.y < waterY + 0.45 && vWPos.x > 110.0 && vWPos.x < 760.0) {
            float wetF = smoothstep(0.45, -0.02, vWPos.y - waterY);
            albedo *= mix(1.0, 0.56, wetF);
            rough = mix(rough, 0.14, wetF);
        } else if (g.uPrevCarPosWet.w > 0.08) {
            vec2 dp = vWPos.xz - g.uCarPosWaterY.xz;
            if (dot(dp, dp) < 28.0) {
                float trackTrail = exp(-dot(dp, dp) * 0.12) * g.uPrevCarPosWet.w;
                albedo *= mix(1.0, 0.72, trackTrail * 0.65);
                rough = mix(rough, 0.22, trackTrail * 0.72);
            }
        }
        clearcoat = 0.0;
    } else if (matMode == 1) {
        // Height-Blended Slope + World-Space Triplanar Cliff Mapping (with dynamic branch skip on flat grass!)
        vec3 geoN = N;
        float slope = clamp(geoN.y, 0.0, 1.0);
        float h = vWPos.y;
        vec4 nMacro = texture(uNoiseTex, vWPos.xz * 0.0018);
        float macro = nMacro.r;
        float meadowVar = texture(uNoiseTex, vWPos.xz * 0.0085).g;
        float detailN = texture(uNoiseTex, vWPos.xz * 0.028).b;

        // Anti-tiled rotated dual-scale meadow grass
        vec2 uvG1 = vWPos.xz * 0.056;
        vec2 uvG2 = (mat2(0.80, -0.60, 0.60, 0.80) * vWPos.xz) * 0.020 + vec2(3.1, 7.4);
        vec3 gTex1 = pow(max(texture(uTerrainTex, uvG1).rgb, vec3(1e-6)), vec3(2.2));
        vec3 gTex2 = pow(max(texture(uTerrainTex, uvG2).rgb, vec3(1e-6)), vec3(2.2));
        vec3 grassCol = mix(gTex1, gTex2, 0.48) * mix(vec3(0.64, 0.80, 0.56), vec3(0.92, 0.86, 0.62), macro);
        grassCol *= mix(0.72, 1.14, meadowVar) * mix(1.0, 0.62, g.uWeatherParams.x * 0.75);

        float jungleMask = smoothstep(210.0, 320.0, vWPos.x) * smoothstep(320.0, 180.0, vWPos.z) * smoothstep(-320.0, -140.0, vWPos.z);
        if (jungleMask > 0.01) {
            vec3 jFloor = mix(gTex1, vec3(0.08, 0.20, 0.06), 0.52) * mix(vec3(0.72, 0.88, 0.58), vec3(0.45, 0.36, 0.24), smoothstep(0.55, 0.82, meadowVar));
            grassCol = mix(grassCol, jFloor, jungleMask * 0.72);
        }

        // Slope-based cliff threshold + high-altitude granite + snow mask
        float baseRockSlope = smoothstep(0.84, 0.52, slope);
        float snowElev = smoothstep(126.0, 195.0, h + (macro - 0.5) * 52.0 + (detailN - 0.5) * 24.0);
        float shoreMask = smoothstep(5.2, 0.5, h);
        float wetMask = smoothstep(2.1, 0.1, h);
        float detFade = mix(1.0, 0.30, smoothstep(55.0, 380.0, distCam));

        vec3 rockCol = vec3(0.24, 0.23, 0.22);
        vec3 triNormal = geoN;
        float rockMask = baseRockSlope;
        float strata = 1.0;

        // ZERO-QUALITY-LOSS OPT: Skip all 6 triplanar cliff texture fetches on flat green meadows!
        if (baseRockSlope > 0.01 || snowElev > 0.01 || shoreMask > 0.15) {
            vec3 blend = pow(max(abs(geoN) - 0.18, vec3(1e-4)), vec3(4.5));
            blend /= max(blend.x + blend.y + blend.z, 1e-4);
            vec2 uvX = vWPos.zy * 0.048;
            vec2 uvY = vWPos.xz * 0.048;
            vec2 uvZ = vWPos.xy * 0.048;
            vec3 rx = pow(max(texture(uRockTex, uvX).rgb, vec3(1e-6)), vec3(2.2));
            vec3 ry = pow(max(texture(uRockTex, uvY).rgb, vec3(1e-6)), vec3(2.2));
            vec3 rz = pow(max(texture(uRockTex, uvZ).rgb, vec3(1e-6)), vec3(2.2));
            vec3 triRock = rx * blend.x + ry * blend.y + rz * blend.z;

            // Height-modulated sharp rock-through-grass blending (crevices & rock ribs poke through!)
            float rockHeight = dot(triRock, vec3(0.333));
            float grassHeight = dot(gTex1, vec3(0.333)) * 0.65 + 0.18;
            float slopeBias = clamp((0.86 - slope) * 3.1, 0.0, 1.0);
            rockMask = smoothstep(0.36, 0.60, slopeBias + (rockHeight - grassHeight) * 0.42);

            strata = 0.80 + 0.20 * sin(h * 0.30 + nMacro.a * 4.5 + sin(vWPos.x * 0.016) * 2.2);
            rockCol = triRock * strata * mix(vec3(0.62, 0.60, 0.57), vec3(0.50, 0.52, 0.56), nMacro.b);

            // World-space UDN/Whiteout triplanar normal perturbation (crisp cliffs from every angle!)
            vec3 tX = texture(uRockNrmTex, uvX).xyz * 2.0 - 1.0;
            vec3 tY = texture(uRockNrmTex, uvY).xyz * 2.0 - 1.0;
            vec3 tZ = texture(uRockNrmTex, uvZ).xyz * 2.0 - 1.0;
            vec3 nX = vec3(geoN.x, tX.y + geoN.y, tX.x * sign(geoN.x) + geoN.z);
            vec3 nY = vec3(tY.x + geoN.x, geoN.y, tY.y * sign(geoN.y) + geoN.z);
            vec3 nZ = vec3(tZ.x * sign(geoN.z) + geoN.x, tZ.y + geoN.y, geoN.z);
            triNormal = normalize(nX * blend.x + nY * blend.y + nZ * blend.z);
        }

        float snowSlope = smoothstep(0.62, 0.86, slope + (detailN - 0.5) * 0.18);
        float snowMask = clamp(snowElev * snowSlope, 0.0, 0.88);
        snowMask = max(snowMask, g.uWeatherParams.y * smoothstep(0.46, 0.76, slope));
        snowMaskOut = snowMask;

        // Apply blended triplanar cliff normal vs subtle meadow micro-normal
        vec3 meadowN = normalize(geoN + vec3((gTex1.g - 0.5) * 0.32, 0.0, (gTex2.g - 0.5) * 0.32) * detFade);
        float rockNWeight = clamp(max(rockMask, max(shoreMask * 0.55, snowElev * 0.65)) * (1.0 - snowMask * 0.28) * detFade, 0.0, 1.0);
        N = normalize(mix(meadowN, triNormal, rockNWeight));

        // ---- PHASE B BIOMES: Blooming Golden Mustard Fields, Terraced Paddy Fields & Sandy Beach ----
        float flatGround = smoothstep(0.82, 0.94, slope) * smoothstep(2.8, 7.5, h) * smoothstep(56.0, 32.0, h);
        // 1) Blooming Golden Mustard Flower Fields (sunlit eastern & northern valley meadows!)
        vec2 orgW = vWPos.xz + vec2(sin(vWPos.z * 0.015) * 48.0, cos(vWPos.x * 0.015) * 48.0);
        float mustardZone = smoothstep(10.0, 68.0, orgW.x) * smoothstep(290.0, 215.0, orgW.x)
                          * smoothstep(-215.0, -155.0, orgW.y) * smoothstep(140.0, 75.0, orgW.y);
        float mustardPatch = smoothstep(0.32, 0.62, macro * 0.65 + meadowVar * 0.35);
        float mustardMask = flatGround * mustardZone * mustardPatch * (1.0 - rockMask);
        if (mustardMask > 0.01) {
            float sway = sin(vWPos.x * 0.28 + vWPos.z * 0.19 + g.uCamPosTime.w * 2.4) * 0.5 + 0.5;
            float petalSparkle = smoothstep(0.30, 0.72, detailN * 0.65 + meadowVar * 0.35);
            vec3 mustardStem = vec3(0.14, 0.26, 0.05);
            vec3 mustardGold = mix(vec3(0.82, 0.60, 0.02), vec3(1.02, 0.82, 0.06), sway * 0.55 + petalSparkle * 0.45);
            grassCol = mix(grassCol, mix(mustardStem, mustardGold, 0.42 + 0.56 * petalSparkle), mustardMask * 0.92);
        }

        // 2) Water-Logged Green Terraced Paddy Fields (western valley & river flats!)
        float paddyZone = smoothstep(-255.0, -190.0, orgW.x) * smoothstep(38.0, -22.0, orgW.x)
                        * smoothstep(-160.0, -95.0, orgW.y) * smoothstep(200.0, 138.0, orgW.y);
        float paddyMask = flatGround * paddyZone * (1.0 - rockMask) * (1.0 - mustardMask);
        float paddyWet = 0.0;
        if (paddyMask > 0.01) {
            float stepPhase = fract(h * 0.42 + (macro - 0.5) * 0.35);
            float bund = smoothstep(0.86, 0.94, stepPhase) + smoothstep(0.10, 0.02, stepPhase);
            float rows = 0.5 + 0.5 * sin(vWPos.x * 2.6 + vWPos.z * 0.9);
            vec3 riceShoot = mix(vec3(0.09, 0.34, 0.06), vec3(0.24, 0.56, 0.10), rows * 0.65 + meadowVar * 0.35);
            vec3 mudBund   = vec3(0.20, 0.16, 0.11);
            grassCol = mix(grassCol, mix(riceShoot, mudBund, clamp(bund, 0.0, 0.85)), paddyMask * 0.92);
            paddyWet = paddyMask * (1.0 - clamp(bund, 0.0, 1.0)) * 0.78;
        }

        // 3) Golden Sandy Beach along the Alpine Lake bay shoreline!
        float lakeD = length((vWPos.xz - vec2(-135.0, 365.0)) / vec2(275.0, 220.0));
        float beachZone = smoothstep(1.32, 0.96, lakeD);
        vec3 beachSand = vec3(0.68, 0.58, 0.39) * (0.84 + 0.28 * gTex1.r) * mix(1.0, 0.52, wetMask);
        vec3 gravel = mix(vec3(0.38, 0.36, 0.31) * (0.72 + 0.42 * gTex1.r) * mix(1.0, 0.55, wetMask), beachSand, beachZone);
        vec3 alpineSnow = vec3(0.84, 0.88, 0.94) * (0.86 + 0.18 * detailN);

        albedo = mix(grassCol, gravel, shoreMask * 0.82);
        albedo = mix(albedo, rockCol, max(rockMask, snowElev * 0.78 * (1.0 - snowMask)));
        albedo = mix(albedo, alpineSnow, snowMask);
        albedo *= vCol;

        rough = mix(mix(0.94, 0.80, meadowVar), 0.74, rockMask);
        rough = mix(rough, 0.16, max(wetMask * (1.0 - rockMask * 0.35), paddyWet));
        rough = mix(rough, 0.52, snowMask);
        metal = 0.0;
        clearcoat = 0.0;
        vAo = mix(0.60, 1.0, smoothstep(-2.0, 14.0, h + slope * 12.0)) * mix(1.0, 0.82, rockMask * (1.0 - strata));
    } else if (matMode == 6) {
        // City Glass-Curtain Skyscraper Facade — 3D Interior Room Parallax + Alive Animated Office Lights!
        vec3 dPdx = dFdx(vWPos), dPdy = dFdy(vWPos);
        vec2 dUdx = dFdx(vUv), dUdy = dFdy(vUv);
        vec3 T = vec3(1.0, 0.0, 0.0), B = vec3(0.0, 1.0, 0.0);
        vec3 tRaw = dPdx * dUdy.y - dPdy * dUdx.y;
        float tLen2 = dot(tRaw, tRaw);
        if (tLen2 > 1e-8) {
            T = tRaw * inversesqrt(tLen2);
            B = normalize(cross(N, T) + vec3(0.0, 1e-6, 0.0));
            T = normalize(cross(B, N) + vec3(1e-6, 0.0, 0.0));
        }
        // Subtle 1-step interior parallax offset so window rooms feel recessed behind the glass!
        vec3 vTan = vec3(dot(V, T), dot(V, B), max(dot(V, N), 0.25));
        vec2 parUv = vUv - (vTan.xy / vTan.z) * 0.014;
        vec4 fAlb = texture(uAlbedoTex, vUv);
        float fRgh = texture(uRoughTex, vUv).r;
        vec2 nXY = texture(uNormalTex, vUv).xy * 2.0 - 1.0;
        if (tLen2 > 1e-8) {
            N = normalize(N + (T * nXY.x + B * nXY.y) * 0.52);
        }
        albedo = pow(max(fAlb.rgb, vec3(0.0)), vec3(1.42)) * vCol;
        rough = clamp(fRgh, 0.04, 0.65);
        bool isGlass = (rough < 0.20);
        metal = isGlass ? 0.92 : 0.14;
        clearcoat = isGlass ? 0.95 : 0.0;
        float nightGlow = smoothstep(0.38, -0.04, sunDir.y) * 1.45 + 0.14;
        if (isGlass) {
            // Animate individual office cells gently toggling & warm/cyan/magenta nightlife accents!
            vec2 roomCell = floor(vUv * vec2(16.0, 12.2)) + floor(vWPos.xz * 0.05);
            float cellH = hash21(roomCell);
            float lifeSwitch = smoothstep(0.18, 0.35, sin(time * (0.28 + cellH * 0.42) + cellH * 28.0) * 0.5 + 0.5);
            float breath = 0.86 + 0.14 * sin(time * 1.4 + cellH * 19.0);
            float blind = 0.72 + 0.28 * sin(parUv.y * 42.0);
            float luma = dot(fAlb.rgb, vec3(0.30, 0.59, 0.11));
            float warmBias = fAlb.r - fAlb.b;
            if (warmBias > 0.12 && luma > 0.22) {
                emissive += vec3(1.0, 0.68, 0.30) * luma * nightGlow * (1.05 * breath * blind);
            } else if (warmBias < -0.15 && luma > 0.20) {
                emissive += vec3(0.20, 0.78, 1.0) * luma * nightGlow * (0.95 * breath * blind);
            } else if (cellH > 0.84) {
                // Live animated rooms turning on/off smoothly in dark glass panes
                vec3 dynCol = (cellH > 0.93) ? vec3(1.0, 0.34, 0.66) : vec3(1.0, 0.76, 0.40);
                emissive += dynCol * lifeSwitch * nightGlow * 0.68 * blind;
            }
            // Subtle scrolling floor ticker light ribbon every 6th floor
            float floorBand = fract(vWPos.y * 0.068);
            if (floorBand < 0.065) {
                float chase = smoothstep(0.4, 0.95, sin(vWPos.x * 0.25 + vWPos.z * 0.25 - time * 2.8));
                emissive += mix(vec3(0.18, 0.85, 1.0), vec3(1.0, 0.55, 0.18), step(0.5, cellH)) * chase * nightGlow * 0.52;
            }
        }
    } else if (matMode == 7) {
        // Alive Animated Neon Video Billboard / Vertical Blade Sign (crisp HDR equalizer bars & chevrons!)
        float nightG = smoothstep(0.42, -0.04, sunDir.y) * 0.95 + 0.45;
        vec2 buv = fract(vUv);
        float scan = 0.84 + 0.16 * sin(buv.y * 92.0 - time * 14.0);
        float eqCol = floor(buv.x * 10.0);
        float eqH = 0.28 + 0.58 * (0.5 + 0.5 * sin(time * (3.2 + eqCol * 0.45) + eqCol * 1.7 + vWPos.z * 0.08));
        float bars = smoothstep(eqH + 0.06, eqH - 0.04, buv.y) * step(0.18, fract(buv.x * 10.0));
        float chev = smoothstep(0.76, 0.96, sin((buv.y + abs(buv.x - 0.5) * 1.4) * 18.0 - time * 5.2));
        float border = smoothstep(0.08, 0.02, min(min(buv.x, 1.0 - buv.x), min(buv.y, 1.0 - buv.y)));
        vec3 baseNeon = max(vCol, vec3(0.12, 0.82, 1.0));
        vec3 altNeon = vec3(1.0 - baseNeon.r * 0.35, 0.28 + 0.48 * (0.5 + 0.5 * sin(time * 1.8 + vWPos.x * 0.05)), 0.95);
        vec3 screen = mix(vec3(0.04, 0.05, 0.10), altNeon * 1.05, bars * 0.88) + baseNeon * (chev * 0.55 + border * 1.15);
        albedo = screen * 0.22;
        rough = 0.12; metal = 0.12; clearcoat = 0.80;
        emissive = screen * scan * nightG * 0.85;
    } else if (matMode == 2) {
        // Pushed Automotive Metallic Clearcoat Paint (dual-lobe flake sparkle + orange-peel micro-normal + raindrop sheen + pearlescent flop!)
        float NdotV = max(dot(N, V), 0.0);
        vec3 flakeCoord = vWPos * 260.0;
        float flake1 = hash21(floor(flakeCoord.xz + flakeCoord.y * 1.37));
        float flake2 = hash21(floor(flakeCoord.xy * 1.13 - flakeCoord.z));
        float glint = pow(max(flake1 * flake2, 1e-6), 1.65) * mix(1.0, 0.0, smoothstep(5.0, 20.0, distCam));
        if (distCam < 12.0) {
            vec2 peel = texture(uNoiseTex, vWPos.xz * 2.8 + vWPos.y * 2.8).rg * 2.0 - 1.0;
            float wetDrops = (g.uWeatherParams.x > 0.15) ? g.uWeatherParams.x : 0.0;
            if (wetDrops > 0.01 && N.y > 0.25) {
                vec2 dp = texture(uNoiseTex, vWPos.xz * 14.0).ba * 2.0 - 1.0;
                peel = mix(peel, dp * 2.2, wetDrops * 0.65);
            }
            N = normalize(N + vec3(peel.x, 0.0, peel.y) * 0.019 * (1.0 - distCam / 12.0));
        }
        float flop = pow(max(1.0 - NdotV, 1e-6), 2.0);
        albedo = mix(pc.uBaseMetal.rgb, pc.uFlakeRough.rgb, flop * 0.52 + glint * 0.34) * vCol;
        if (useTex > 0) {
            albedo *= pow(max(texture(uAlbedoTex, vUv).rgb, 0.0), vec3(2.2));
        }
        float ccBoost = clamp(g.uMblurParams.w, 0.0, 1.8);
        rough = max(pc.uFlakeRough.w * mix(1.0, 0.78, clamp(ccBoost * 0.7, 0.0, 1.0)), 0.10);
        metal = min(pc.uBaseMetal.w + 0.15, 0.96);
        clearcoat = clamp(ccBoost, 0.0, 1.5);
        metal = min(metal, 0.24); // SU7_PHOTOREAL_COAT: automotive basecoat (not chrome plastic)
        rough = max(rough, 0.26);
        clearcoat *= 0.85;
        if (isCubePass < 0.5 && distCam < 22.0) {
            // Subtle high-frequency pearl/metallic micro-flake shimmer under clearcoat
            vec3 fN = texture(uNoiseTex, vWPos.xz * 26.0 + vWPos.yy * 18.0).xyz * 2.0 - 1.0;
            float flakeFade = smoothstep(22.0, 4.0, distCam) * 0.032;
            N = normalize(N + fN * flakeFade);
        }
    } else if (matMode == 3) {
        albedo = pc.uBaseMetal.rgb * vCol;
        if (useTex > 0) {
            albedo *= pow(max(texture(uAlbedoTex, vUv).rgb, 0.0), vec3(2.2));
        }
        rough = pc.uFlakeRough.w;
        metal = pc.uBaseMetal.w;
        clearcoat = pc.uEmissiveCC.w;
    } else if (matMode == 8) {
        // 512x512 8-Band PBR Architectural Trim Sheet (uAlbedoTex=trimSheet, uNormalTex=trimNrm, uRoughTex=concreteRgh)
        // Selects trim bands cleanly by surface orientation, height & color tint (zero extra vertex attributes!)
        float bandIdx = 1.0; // Default: ribbed concrete coping
        if (abs(N.y) > 0.72) {
            bandIdx = (vWPos.y > 22.0) ? 4.0 : 3.0; // Roof louvers vs beveled concrete curb/sidewalk
        } else if (vCol.b > vCol.r + 0.025) {
            bandIdx = 5.0; // Brushed chrome molding
        } else if (vWPos.y < 1.8 && vWPos.x > -240.0 && vWPos.x < 680.0) {
            bandIdx = 2.0; // Industrial hazard stripe near low abutments/bases
        } else if (vWPos.y > 5.8 && vWPos.y < 7.2 && vWPos.x < -120.0) {
            bandIdx = 6.0; // City podium cyan LED bezel accent band
        } else if (vWPos.y < 16.0 && vWPos.z > 240.0 && vWPos.x < -80.0) {
            bandIdx = 0.0; // Riveted steel viaduct girder
        } else if (vWPos.y > 24.0) {
            bandIdx = 4.0; // High rooftop HVAC louver band
        } else {
            bandIdx = 7.0; // Fluted limestone / granite plinth
        }
        vec2 triUv = (abs(N.y) > 0.72) ? (vWPos.xz * 0.14) : vec2((vWPos.x + vWPos.z) * 0.16, vWPos.y * 0.24);
        float uTrim = fract(triUv.x);
        float vLocal = clamp(fract(triUv.y), 0.06, 0.94);
        vec2 trimUv = vec2(uTrim, (bandIdx + vLocal) * 0.125);
        vec3 tCol = texture(uAlbedoTex, trimUv).rgb;
        vec3 nSample = texture(uNormalTex, trimUv).xyz * 2.0 - 1.0;
        vec3 dPdx = dFdx(vWPos), dPdy = dFdy(vWPos);
        vec2 dUdx = dFdx(triUv), dUdy = dFdy(triUv);
        vec3 tRaw = dPdx * dUdy.y - dPdy * dUdx.y;
        float tLen2 = dot(tRaw, tRaw);
        if (tLen2 > 1e-8) {
            vec3 T = tRaw * inversesqrt(tLen2);
            vec3 B = normalize(cross(N, T) + vec3(0.0, 1e-6, 0.0));
            T = normalize(cross(B, N) + vec3(1e-6, 0.0, 0.0));
            float nStr = mix(0.85, 0.18, smoothstep(25.0, 180.0, distCam));
            N = normalize(N + (T * nSample.x + B * nSample.y) * nStr * 0.70);
        }
        albedo = tCol * mix(vCol, vec3(1.0), 0.35);
        rough = clamp(texture(uRoughTex, triUv).r * pc.uFlakeRough.w, 0.18, 0.96);
        metal = (bandIdx == 0.0 || bandIdx == 4.0) ? 0.55 : ((bandIdx == 5.0) ? 0.88 : 0.08);
        clearcoat = (bandIdx == 5.0) ? 0.65 : 0.0;
        if (bandIdx == 6.0 && tCol.g > 0.65 && tCol.b > 0.75) {
            emissive += tCol * (0.45 + 1.15 * smoothstep(0.35, -0.04, sunDir.y));
        }
    } else if (matMode == 4) {
        // Realistic Beer-Lambert Alpine Lake & Shallow River Ford Water (Planar + HW-RT + Caustics + Multi-Octave Ripples + Foam + 6-Node Kelvin V-Wake!)
        float wDet = clamp(g.uCustomGfxParams.x, 0.0, 1.6);
        float riverBand = smoothstep(140.0, 310.0, vWPos.x);
        vec2 flowVel = mix(vec2(0.022, 0.014), vec2(-0.235, 0.028), riverBand);
        vec2 p1 = vWPos.xz * mix(0.0068, 0.025, riverBand) + flowVel * time;
        vec2 p2 = vWPos.xz * mix(0.0150, 0.056, riverBand) - flowVel * time * 0.74 + vec2(3.7, -1.9);
        vec4 wn1 = texture(uNoiseTex, p1);
        vec4 wn2 = texture(uNoiseTex, p2);
        float h1 = wn1.r * 0.65 + wn1.b * 0.35;
        float h2 = wn2.g * 0.65 + wn2.a * 0.35;
        vec2 nGrad = vec2((h1 - 0.5) * 0.25 + (h2 - 0.5) * 0.17, (h2 - 0.5) * 0.25 - (h1 - 0.5) * 0.17);
        float h3 = 0.5;
        if (wDet > 0.55) {
            // High-frequency capillary wave octave for shimmering close-up water
            vec2 p3 = vWPos.xz * mix(0.048, 0.14, riverBand) + vec2(flowVel.y, -flowVel.x) * time * 1.9 + vec2(-2.3, 5.1);
            vec4 wn3 = texture(uNoiseTex, p3);
            h3 = wn3.r * 0.5 + wn3.g * 0.5;
            float amp3 = 0.13 * smoothstep(0.55, 1.15, wDet) * (1.0 - smoothstep(40.0, 220.0, distCam));
            nGrad += vec2((wn3.r - 0.5), (wn3.g - 0.5)) * amp3;
        }

        // Multi-node Kelvin V-wake + organic concentric ripples across car & oncoming traffic!
        float wakeFoam = 0.0;
        float turb = 0.48 + 0.52 * wn1.b;
        for (int ni = 0; ni < 6; ++ni) {
            float str = g.uWakeNodes[ni].w;
            if (str < 0.02) continue;
            vec2 wd = vWPos.xz - g.uWakeNodes[ni].xz;
            float wDist = length(wd);
            if (wDist < 19.0) {
                float ringWave = sin(wDist * 3.2 - time * 11.8 + wn2.r * 2.4 + float(ni));
                float env = exp(-wDist * 0.21) * str;
                nGrad += normalize(wd + vec2(1e-4)) * ringWave * env * 0.26 * turb;
                float crest = pow(max(ringWave, 0.0), 3.6);
                wakeFoam += crest * exp(-wDist * 0.26) * str * turb * 0.44;
            }
        }
        // Instant sharp bow V-wave directly flanking the live car hull
        if (g.uWaterWakePosStr.w > 0.01) {
            vec3 relC = vWPos - g.uCarPosWaterY.xyz;
            float lz = dot(relC.xz, g.uCarFwdClipY.xz);
            float lx = abs(dot(relC.xz, g.uCarRightHalfW.xz));
            if (lz < 3.8 && lz > -16.0 && lx < 14.0) {
                float vTarget = max(0.95, 1.05 + max(2.2 - lz, 0.0) * 0.48);
                float vBand = exp(-pow((lx - vTarget) * 1.4, 2.0)) * smoothstep(3.4, 1.1, lz) * smoothstep(-15.5, -2.5, lz);
                wakeFoam += vBand * g.uWaterWakePosStr.w * turb * 0.72;
                nGrad += normalize(relC.xz + vec2(1e-4)) * vBand * g.uWaterWakePosStr.w * 0.34;
            }
        }
        wakeFoam = clamp(wakeFoam, 0.0, 0.94);

        vec3 nW = normalize(vec3(nGrad.x, 1.0, nGrad.y));
        float NdotV = max(dot(nW, V), 0.0);
        vec3 R = reflect(-V, nW);
        R.y = max(R.y, 0.015);
        vec3 envRefl = sampleEnvLod(R, 0.025, isCubePass, zenith, horizon, ground);
        vec3 refl = envRefl;

        // 1) Half-res planar reflection (reflects terrain, sky, viaduct, trees, car!)
        if (usePlanar > 0.5 && isCubePass < 0.5) {
            vec4 rp = vReflClip;
            vec2 ruv = (rp.xy / max(rp.w, 0.001)) * 0.5 + 0.5 + nW.xz * 0.046;
            float edge = smoothstep(0.0, 0.08, ruv.x) * smoothstep(1.0, 0.92, ruv.x)
                       * smoothstep(0.0, 0.08, ruv.y) * smoothstep(1.0, 0.92, ruv.y) * step(0.0, rp.w);
            refl = mix(refl, texture(uPlanarRefl, clamp(ruv, 0.002, 0.998)).rgb, edge);
        }
        // 2) Hardware Ray Query RT reflection across trees, viaduct, Mirror Plaza, car & moving traffic!
        // Water uses half-res planar reflections + envCube; keep heavy HW-RT reflection traversal in compute (rt_refl_hw.comp)

        // Beer-Lambert optical absorption (shallow turquoise -> glacial sapphire deep!)
        vec2 lakeRel = (vWPos.xz - vec2(-135.0, 365.0)) / vec2(250.0, 195.0);
        float lakeNorm = length(lakeRel);
        float estDepth = mix(clamp((1.02 - lakeNorm) * 11.5, 0.25, 9.5), 0.72, riverBand);
        vec3 absorb = exp(-estDepth * vec3(0.58, 0.20, 0.11));
        vec3 deepCol = vec3(0.012, 0.068, 0.135);
        vec3 caustCol = vec3(0.0);
        if (wDet > 0.25) {
            float caust = evalCaustics(vWPos.xz + nW.xz * 3.8 - vec2(time * 0.9 * riverBand, 0.0), time);
            caustCol = sunColor * vec3(0.45, 0.90, 0.78) * caust * 0.34 * smoothstep(-0.02, 0.12, sunDir.y) * exp(-estDepth * 0.28);
        }
        vec3 shallowBed = vec3(0.11, 0.36, 0.32) + caustCol;
        vec3 baseWater = mix(deepCol, shallowBed, clamp(absorb.g * 0.85, 0.0, 1.0));

        float fres = 0.05 + 0.95 * pow(max(1.0 - NdotV, 1e-6), 4.0);
        vec3 H = normalize(V + sunDir);
        float NdotH = max(dot(nW, H), 0.0);
        float specTight = D_GGX(NdotH, 0.024) * 0.85;
        float specGlint = D_GGX(NdotH, 0.085) * 0.22 * (0.5 + 0.5 * h3);
        vec3 col = mix(baseWater, refl * 1.06, clamp(fres * 1.15, 0.20, 0.95));
        col += sunColor * sunInt * (specTight + specGlint) * smoothstep(-0.01, 0.08, sunDir.y);

        // Lacy shoreline white foam + rushing river streaks + multi-node Kelvin V-wake froth!
        float shoreEdge = smoothstep(1.25, 0.35, estDepth) * smoothstep(0.48, 0.72, h1 * 0.55 + h3 * 0.45) * (0.45 * smoothstep(0.3, 1.0, wDet));
        float foam = smoothstep(0.67, 0.84, h1 * 0.52 + h2 * 0.34 + h3 * 0.14) * (0.10 + 0.28 * riverBand) + wakeFoam + shoreEdge;
        col = mix(col, vec3(0.88, 0.96, 1.0), clamp(foam, 0.0, 0.94));
        col = applyAerialFog(col, vWPos, camPos, sunDir, sunColor, fogColor, fogDens);

        float fordSpot = smoothstep(465.0, 492.0, vWPos.x) * smoothstep(545.0, 518.0, vWPos.x)
                       * smoothstep(395.0, 362.0, vWPos.z) * smoothstep(275.0, 308.0, vWPos.z);
        float waterAlpha = mix(mix(0.80, 0.95, clamp(estDepth * 0.22, 0.0, 1.0)), 0.52 + clamp(fres * 0.34 + wakeFoam * 0.35, 0.0, 0.42), fordSpot);
        fragColor = vec4(max(col, 0.0), waterAlpha);
        return;
    } else if (matMode == 5) {
        vec3 col = (pc.uBaseMetal.rgb + pc.uEmissiveCC.rgb) * vCol;
        col = applyAerialFog(col, vWPos, camPos, sunDir, sunColor, fogColor, fogDens);
        fragColor = vec4(max(col, 0.0), 1.0);
        return;
    }

    // ---- Main PBR Lighting Equation (GGX Direct Sun + RT/PCF Shadows + IBL + Clearcoat + SSR + SSAO/RT-AO) ----
    if (isCubePass < 0.5) {
        // Geometric Specular AA: eliminates sub-pixel aliasing shimmer on wet road & curved car body panels!
        vec3 dNdx = dFdx(N);
        vec3 dNdy = dFdy(N);
        float nVar = min(max(dot(dNdx, dNdx), dot(dNdy, dNdy)) * 0.42, 0.14);
        rough = sqrt(clamp(rough * rough + nVar, 0.0016, 0.96));
    }
    float NdotV = max(dot(N, V), 0.001);
    float NdotL = max(dot(N, sunDir), 0.0);
    vec3 F0 = mix(vec3(0.04), albedo, metal);
    float shadow = 1.0;
    if (g.uCustomGfxParams.y > 0.5) {
        shadow = 0.0;
        if (NdotL > 0.0) {
#ifdef USE_RAY_QUERY
            // Coherent 1-ray HW-RT sun shadow (sharp, noise-free, zero multi-ray Mali register spill)
            float rtShMaxD = (matMode == 1) ? 28.0 : 62.0;
            if (rtActive > 0.5 && isCubePass < 0.5 && distCam < rtShMaxD) {
                uint shMask = (matMode == 2 || matMode == 3) ? 0xFDu : 0xFFu;
                float rtSh = rtTraceShadow(vWPos + N * 0.16, sunDir, 0.06, 75.0, shMask);
                float fadeStart = rtShMaxD - 14.0;
                if (distCam > fadeStart) {
                    float pcfSh = computeShadowPCF(vWPos, N, sunDir, NdotL, distCam, isCubePass, shadowTexel);
                    shadow = mix(rtSh, pcfSh, smoothstep(fadeStart, rtShMaxD, distCam));
                } else {
                    shadow = rtSh;
                }
            } else {
                shadow = computeShadowPCF(vWPos, N, sunDir, NdotL, distCam, isCubePass, shadowTexel);
            }
#else
            shadow = computeShadowPCF(vWPos, N, sunDir, NdotL, distCam, isCubePass, shadowTexel);
#endif
        }
        // Subtle canopy dapple ONLY on non-RT path so RT soft shadows stay 100% artifact-free
        if (rtActive < 0.5 && isCubePass < 0.5 && matMode == 0 && vWPos.y > waterY + 3.0) {
            float sunVisC = smoothstep(0.08, 0.22, sunDir.y);
            vec2 canP = vWPos.xz - sunDir.xz * (9.0 / max(sunDir.y, 0.25));
            float groveMask = smoothstep(0.42, 0.68, texture(uNoiseTex, canP * 0.0026).r);
            float leaf = texture(uNoiseTex, canP * 0.042).g;
            shadow *= mix(1.0, 0.45, groveMask * smoothstep(0.42, 0.72, leaf) * sunVisC * (1.0 - smoothstep(120.0, 260.0, distCam)));
        }
    }

    vec3 H = normalize(V + sunDir);
    float NdotH = max(dot(N, H), 0.0);
    float VdotH = max(dot(V, H), 0.0);
    float D = D_GGX(NdotH, max(rough, 0.04));
    // Anisotropic brushed-metal specular streak on chrome, rims, exhausts & guardrails
    if ((matMode == 3 || matMode == 0) && metal > 0.65 && rough > 0.08) {
        vec3 aT = normalize(cross(N, vec3(0.0, 1.0, 0.0)) + vec3(1e-4, 0.0, 0.0));
        float th = dot(aT, H);
        float aniso = exp(-th * th * 18.0) * 0.45 * metal;
        D *= (0.85 + aniso);
    }
    float G = G_SchlickGGX(NdotV, rough) * G_SchlickGGX(NdotL, rough);
    vec3 F = F_Schlick(VdotH, F0);
    // Fdez-Aguera / Turquin multi-scattering GGX energy compensation (eliminates dark rough metals!)
    float ess = clamp(1.0 - rough * 0.42 * (1.0 - NdotV * 0.55), 0.25, 1.0);
    vec3 msComp = 1.0 + F0 * ((1.0 / ess) - 1.0) * 0.65;
    vec3 kD = (1.0 - F) * (1.0 - metal);
    vec3 sunRad = sunColor * sunInt * smoothstep(-0.04, 0.06, sunDir.y);
    vec3 specDirect = ((D * G * F) / max(4.0 * NdotV * NdotL, 0.001)) * msComp;
    vec3 direct = (kD * albedo / PI + specDirect) * sunRad * NdotL * shadow;

    // Animated water caustics projected onto submerged road ford, piers, and shoreline terrain!
    if ((matMode == 0 || matMode == 1) && vWPos.y < waterY + 0.15) {
        float depth = clamp(waterY - vWPos.y, 0.0, 12.0);
        float cMask = smoothstep(-0.15, 0.35, depth) * exp(-depth * 0.14);
        float caust = evalCaustics(vWPos.xz, time);
        vec3 cLight = sunColor * vec3(0.65, 0.95, 0.90) * caust * cMask * (0.35 + 0.65 * max(N.y, 0.0)) * smoothstep(-0.04, 0.08, sunDir.y) * 0.72;
        direct += cLight;
        albedo *= mix(1.0, 0.62, smoothstep(0.0, 2.5, depth));
    }

    // Alpine peak snow SSS
    if (snowMaskOut > 0.01) {
        float snowWrap = clamp((dot(N, sunDir) + 0.45) / 1.45, 0.0, 1.0);
        float snowBack = pow(max(dot(V, -sunDir), 1e-6), 2.5);
        vec3 coolScatter = vec3(0.42, 0.64, 0.96) * (1.0 - NdotL) * 0.16;
        vec3 warmScatter = sunColor * (0.28 * snowBack + 0.12 * snowWrap) * smoothstep(-0.04, 0.06, sunDir.y);
        direct += (coolScatter * skyAmb + warmScatter * sunInt * 0.42) * snowMaskOut * (0.4 + 0.6 * shadow);
    }

    // Dual-lobe automotive clearcoat specular (sharp wet lobe + soft orange-peel shoulder)
    if (clearcoat > 0.01) {
        float ccD = D_GGX(NdotH, 0.028) * 0.78 + D_GGX(NdotH, 0.13) * 0.22;
        float ccF = 0.04 + 0.96 * pow(max(1.0 - VdotH, 1e-6), 4.8);
        direct += sunRad * ccD * ccF * clearcoat * 0.42 * NdotL * shadow;
    }

    // Dynamic headlights + Nitro exhaust bounce on asphalt
    vec3 hlLight = vec3(0.0);
    if (lampPower > 0.15 && (matMode == 0 || matMode == 1)) {
        for (int i = 0; i < 2; ++i) {
            vec3 hp = (i == 0) ? g.uHlPos0HalfL.xyz : g.uHlPos1Boost.xyz;
            vec3 toL = hp - vWPos;
            float d2 = dot(toL, toL);
            if (d2 < 3600.0) {
                float d = sqrt(d2);
                vec3 L = toL / max(d, 0.01);
                float cone = smoothstep(0.76, 0.96, dot(-L, g.uHlDirSkipCum.xyz));
                float att = cone * max(dot(N, L), 0.0) / (1.0 + d2 * 0.0045);
                hlLight += albedo * vec3(1.0, 0.94, 0.80) * att * lampPower * 2.1;
            }
        }
    }
    float boostGlow = g.uHlPos1Boost.w;
    if (boostGlow > 0.01 && matMode == 0) {
        vec3 exOrigin = g.uCarPosWaterY.xyz - g.uCarFwdClipY.xyz * 2.6 + vec3(0.0, 0.28, 0.0);
        vec3 dEx = vWPos - exOrigin;
        float d2 = dot(dEx, dEx);
        if (d2 < 38.0) {
            float backMask = smoothstep(-0.3, 1.5, dot(vWPos - (g.uCarPosWaterY.xyz - g.uCarFwdClipY.xyz * 1.9), -g.uCarFwdClipY.xyz));
            float att = exp(-d2 * 0.22) * backMask * max(N.y, 0.0);
            vec3 glowCol = mix(vec3(0.28, 0.72, 1.0), vec3(1.0, 0.45, 0.14), clamp(length(dEx) * 0.32, 0.0, 1.0));
            hlLight += albedo * glowCol * att * boostGlow * 4.2;
        }
    }

    // IBL + HW-RT / CS-RT / 2-Bounce PT + 3D VXGI Radiance Clipmap!
    vec3 R = reflect(-V, N);
    vec3 envDiff = mix(ground, skyAmb, N.y * 0.5 + 0.5) * ambBoost;
    vec3 envSpec = sampleEnvLod(R, rough, isCubePass, zenith, horizon, ground);
    vec3 ccEnv = envSpec;
    if (clearcoat > 0.01) {
        ccEnv = sampleEnvLod(R, 0.03, isCubePass, zenith, horizon, ground);
    }

    vec3 vxSpec = vec3(0.0);
    float vxAO = 1.0;
    if (isCubePass < 0.5) {
        vec3 vxDiff = sampleVoxelGI(vWPos, N, R, vxSpec, vxAO);
        envDiff += vxDiff * (matMode == 1 ? 0.48 : 0.72);
        envSpec += vxSpec * ((matMode == 2 || matMode == 3 || matMode == 6) ? 0.42 : 0.18);
        if (clearcoat > 0.01) ccEnv += vxSpec * 0.36;
    }

    float rtAo = 1.0;
    // AO handled by SSAO + VXGI + baked lightmap + contact AO (avoids divergent inline RT-AO rays on Mali)
    // Single-tap denoised full-coverage true world-space HW-RT / CS-RT / 2-Bounce PT reflections + PT indirect diffuse GI!
    if (g.uRtExtra.x > 0.5 && isCubePass < 0.5 && matMode != 1) {
        vec4 rtR = texture(uRtReflTex, suv);
        if (rtR.a > 0.03) {
            vec3 rtRgb = rtR.rgb / max(rtR.a, 0.04);
            float isCarOrMetal = (matMode == 2 || matMode == 3 || matMode == 6 || metal > 0.45) ? 1.0 : 0.0;
            float wetBoost = (matMode == 0) ? clamp(g.uWeatherParams.x * 0.90, 0.0, 0.90) : 0.0;
            float roadW = max(smoothstep(0.45, 0.10, rough) * 0.35, wetBoost * smoothstep(0.55, 0.08, rough));
            float reflWeight = mix(roadW, 0.96, isCarOrMetal) * smoothstep(0.03, 0.25, rtR.a);
            envSpec = mix(envSpec, rtRgb, reflWeight);
            if (clearcoat > 0.01) ccEnv = mix(ccEnv, rtRgb, clamp(smoothstep(0.03, 0.25, rtR.a) * 0.98, 0.0, 0.98));
        }
    }
    if (g.uRtExtra.x > 2.5 && isCubePass < 0.5) {
        vec4 gi = texture(uPtGiTex, suv);
        if (gi.a > 0.03) {
            vec3 giRgb = gi.rgb / max(gi.a, 0.03);
            envDiff = mix(envDiff, giRgb * 0.95 + vxSpec * 0.18, clamp(gi.a * 0.80, 0.0, 0.80));
        }
    }

    vec3 Fenv = F_SchlickRough(NdotV, F0, rough) * msComp;
    vec3 kDenv = (1.0 - min(Fenv, vec3(1.0))) * (1.0 - metal);

    // 1-tap baked world lightmap (256x256 across kTerrainSpan=2360m): horizon AO (R), static sun vis (G), warm bounce (B)
    float bakedAO = 1.0;
    if (matMode == 0 || matMode == 1 || matMode == 6 || matMode == 8) {
        vec2 lmUv = clamp((vWPos.xz + 1180.0) / 2360.0, vec2(0.002), vec2(0.998));
        vec3 lm = texture(uBakedLightmap, lmUv).rgb;
        bakedAO = mix(0.62, 1.05, lm.r);
        float bakedBounce = lm.b * (matMode == 1 ? 0.24 : 0.16);
        envDiff += mix(horizon, sunColor, 0.45) * bakedBounce;
        if (g.uCustomGfxParams.y < 0.5) {
            // In POTATO/shadow-off mode, use baked directional valley sun shadow!
            direct *= mix(0.45, 1.0, lm.g);
        }
    }

    float totalAO = clamp(ssao * rtAo * contactAO * vAo * vxAO * bakedAO, 0.04, 1.0);
    float specAO = clamp(pow(max(totalAO + NdotV, 1e-5), exp2(-16.0 * rough - 1.0)) - 1.0 + totalAO, 0.06, 1.0);

    bool isPureMirror = (matMode == 3 && metal > 0.85 && rough < 0.09);
    float specScale = isPureMirror ? 1.08 : (matMode == 2 ? 0.88 : 0.80);
    vec3 ambient = kDenv * albedo * envDiff * totalAO + envSpec * min(Fenv, vec3(1.0)) * specAO * specScale;
    if (clearcoat > 0.01) {
        float ccFres = isPureMirror ? (0.45 + 0.55 * pow(max(1.0 - NdotV, 1e-6), 3.2))
                                    : (0.04 + 0.90 * pow(max(1.0 - NdotV, 1e-6), 3.8));
        float rimGlow = mix(0.68 + 0.32 * smoothstep(-0.2, 0.5, R.y), 1.0, step(0.65, metal));
        float ccAtten = clamp(ccFres * clearcoat * (isPureMirror ? 0.16 : 0.36), 0.0, 0.85);
        ambient = ambient * (1.0 - ccAtten)
                + ccEnv * min(ccFres * clearcoat, 1.35) * specAO * (isPureMirror ? 1.04 : 1.06) * rimGlow;
    }

    // Atmospheric grazing-angle Fresnel rim light
    vec3 rimLight = vec3(0.0);
    if (matMode == 2 || matMode == 3) {
        float fresRim = pow(max(1.0 - NdotV, 1e-6), 3.4);
        float rimMask = smoothstep(-0.15, 0.55, N.y) * 0.6 + smoothstep(-0.1, 0.75, dot(N, sunDir)) * 0.4;
        vec3 rimTint = mix(horizon, sunColor, 0.55);
        rimLight = rimTint * fresRim * rimMask * totalAO * (matMode == 2 ? 0.42 : 0.18) * (0.45 + 0.55 * sunInt * 0.3);
    }

    vec3 color = direct + ambient + hlLight + emissive + rimLight;
    float contactContrast = mix(1.0, totalAO, 0.26 * (1.0 - clearcoat * 0.5));
    color *= contactContrast;

    if (isCubePass < 0.5) {
        color = applyAerialFog(color, vWPos, camPos, sunDir, sunColor, fogColor, fogDens);
    }
    if (any(isnan(color)) || any(isinf(color))) color = fogColor;
    float outAlpha = 1.0;
    if (pc.uFlags.z == 1) {
        // SEETHROUGH_AUTO_GLASS: Front windshield & front side glass = clear smoked Fresnel;
        // rear quarter & fastback rear glass = deep black privacy tint (matches real SU7 Ultra!)
        float gFres = pow(clamp(1.0 - max(dot(N, V), 0.0), 0.0, 1.0), 3.4);
        float frontAlpha = clamp(0.24 + gFres * 0.58, 0.24, 0.84);
        float carLocalZ = dot(vWPos - g.uCarPosWaterY.xyz, g.uCarFwdClipY.xyz);
        float rearTint = smoothstep(0.02, -0.42, carLocalZ);
        outAlpha = mix(frontAlpha, 0.94, rearTint);
        color *= mix(1.0, 0.62, rearTint);
    }
    fragColor = vec4(clamp(color, 0.0, 32.0), outAlpha);
}
