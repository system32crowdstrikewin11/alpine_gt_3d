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
} g;

layout(push_constant) uniform DrawPush {
    mat4 uModel;
    vec4 uBaseMetal;
    vec4 uFlakeRough;
    vec4 uEmissiveCC;
    ivec4 uFlags; // x=matMode (0 road/std, 1 terrain, 2 car paint, 3 car solid, 4 water, 5 emissive), y=useTex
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

#ifdef USE_RAY_QUERY
float rtTraceShadow(vec3 origin, vec3 dir, float tMin, float tMax, uint mask) {
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, uTLAS, gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsOpaqueEXT, mask, origin, tMin, dir, tMax);
    while (rayQueryProceedEXT(rq)) {}
    return (rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionNoneEXT) ? 1.0 : 0.0;
}

float rtTraceSoftSunShadow(vec3 wPos, vec3 N, vec3 sunDir, bool selfIgnoreCar) {
    uint mask = selfIgnoreCar ? 0xFDu : 0xFFu;
    vec3 orig = wPos + N * 0.18;
    vec3 up = abs(sunDir.y) < 0.92 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 T = normalize(cross(up, sunDir));
    vec3 B = cross(sunDir, T);
    // Clean single ray on BAL/HIGH (zero screen-door ignHash hatching!), 2 soft rays on ULT
    int samples = (g.uRtParams.z > 1.5) ? 2 : 1;
    if (samples == 1) {
        return rtTraceShadow(orig, sunDir, 0.08, 200.0, mask);
    }
    float ang = ignHash(gl_FragCoord.xy) * 6.2831853;
    float sum = 0.0;
    for (int i = 0; i < 2; ++i) {
        float a = ang + float(i) * 3.14159;
        vec3 jDir = normalize(sunDir + (T * cos(a) + B * sin(a)) * 0.008);
        sum += rtTraceShadow(orig, jDir, 0.08, 200.0, mask);
    }
    return sum * 0.5;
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
    float lit = (NdotL > 0.01 && hitT < 130.0) ? rtTraceShadow(hitPos + hitN * 0.09, sunDir, 0.08, 180.0, mask) : 0.0;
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
    float sh = 0.0;
    for (int i = 0; i < 9; ++i) {
        float d = texture(uShadowMap, p.xy + (rot * taps[i]) * ts).r;
        sh += (p.z - bias > d) ? 0.0 : 1.0;
    }
    return mix(sh / 9.0, 1.0, smoothstep(46.0, 74.0, distCam));
}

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

    int matMode = pc.uFlags.x;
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

    // Analytic soft contact shadow under player car on road/ground
    float contactAO = 1.0;
    if (matMode == 0 || matMode == 1) {
        vec3 rel = vWPos - g.uCarPosWaterY.xyz;
        if (abs(rel.y) < 1.8) {
            float lx = dot(rel, g.uCarRightHalfW.xyz);
            float lz = dot(rel, g.uCarFwdClipY.xyz);
            float bx = max(abs(lx) - g.uCarRightHalfW.w, 0.0);
            float bz = max(abs(lz) - g.uHlPos0HalfL.w, 0.0);
            float bd = length(vec2(bx * 1.1, bz * 0.9));
            float hfade = smoothstep(1.3, 0.05, abs(rel.y));
            contactAO *= mix(1.0, 0.14, exp(-bd * bd * 2.1) * hfade);
        }
    }

    if (matMode == 0) {
        vec4 tCol = texture(uAlbedoTex, vUv);
        albedo = tCol.rgb * vCol;
        float rm = texture(uRoughTex, vUv).r;
        rough = clamp(rm * pc.uFlakeRough.w, 0.36, 0.98);
        vec3 nSample = texture(uNormalTex, vUv).xyz * 2.0 - 1.0;
        vec3 dPdx = dFdx(vWPos), dPdy = dFdy(vWPos);
        vec2 dUdx = dFdx(vUv), dUdy = dFdy(vUv);
        vec3 tRaw = dPdx * dUdy.y - dPdy * dUdx.y;
        float tLen2 = dot(tRaw, tRaw);
        if (tLen2 > 1e-8) {
            vec3 T = tRaw * inversesqrt(tLen2);
            vec3 B = normalize(cross(N, T) + vec3(0.0, 1e-6, 0.0));
            T = normalize(cross(B, N) + vec3(1e-6, 0.0, 0.0));
            float nStr = mix(0.75, 0.16, smoothstep(25.0, 140.0, distCam));
            N = normalize(N + (T * nSample.x + B * nSample.y) * nStr * 0.62);
        }
        // Dynamic Weather: Wet highway puddles + raindrop ripples (RAIN/STORM) OR shoulder snow slush (SNOW)!
        float wWet = g.uWeatherParams.x;
        float wSnow = g.uWeatherParams.y;
        float wMode = g.uWeatherParams.z;
        if (wWet > 0.05 && N.y > 0.65) {
            float pn1 = texture(uNoiseTex, vWPos.xz * 0.017).r;
            float pn2 = texture(uNoiseTex, vWPos.xz * 0.051 + vec2(3.1, 7.4)).g;
            float puddle = smoothstep(0.56 - wWet * 0.24, 0.78 - wWet * 0.22, pn1 * 0.7 + pn2 * 0.3);
            float wetFilm = clamp(wWet * 0.55 + puddle * 0.85, 0.0, 1.0);
            albedo *= mix(1.0, 0.46, wetFilm);
            rough = mix(rough, mix(0.24, 0.035, puddle), wetFilm);
            // Animated raindrop ripple rings inside highway puddles!
            if ((wMode > 0.5 && wMode < 2.5) && puddle > 0.28 && distCam < 68.0) {
                vec2 rp = vWPos.xz * 1.45;
                vec2 ri = floor(rp);
                vec2 rf = fract(rp) - 0.5;
                float rh = hash21(ri);
                float rt = fract(time * 1.45 + rh * 6.0);
                float ring = sin((length(rf) - rt * 0.52) * 34.0) * smoothstep(0.18, 0.0, abs(length(rf) - rt * 0.52)) * (1.0 - rt);
                float rFade = smoothstep(68.0, 18.0, distCam) * puddle;
                N = normalize(N + vec3(rf.x, 0.0, rf.y) * ring * rFade * 0.55);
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
        // Exact Web PBR_FS alpine terrain splatting!
        float slope = clamp(N.y, 0.0, 1.0);
        float h = vWPos.y;
        vec2 uvGrass = vWPos.xz * 0.065;
        vec4 nMacro = texture(uNoiseTex, vWPos.xz * 0.0018);
        float macro = nMacro.r;
        vec3 gTex1 = texture(uTerrainTex, uvGrass).rgb;
        vec3 gTex2 = texture(uTerrainTex, uvGrass * 0.27 + vec2(3.1, 7.4)).rgb;
        vec3 grassCol = mix(gTex1, gTex2, 0.45) * mix(vec3(0.46, 0.68, 0.26), vec3(0.76, 0.80, 0.34), macro);

        float meadowVar = texture(uNoiseTex, vWPos.xz * 0.0085).g;
        grassCol *= mix(0.84, 1.14, meadowVar);

        vec3 blend = pow(abs(N), vec3(4.0));
        blend /= max(blend.x + blend.y + blend.z, 1e-4);
        vec3 rx = texture(uRockTex, vWPos.zy * 0.032).rgb;
        vec3 ry = texture(uRockTex, vWPos.xz * 0.032).rgb;
        vec3 rz = texture(uRockTex, vWPos.xy * 0.032).rgb;
        vec3 rockCol = (rx * blend.x + ry * blend.y + rz * blend.z) * vec3(0.78, 0.77, 0.74);
        rockCol *= (0.93 + 0.07 * sin(vWPos.y * 0.22 + nMacro.a * 2.4));

        float rockMask = smoothstep(0.82, 0.54, slope);
        float talusMask = smoothstep(0.88, 0.72, slope) * smoothstep(26.0, 62.0, h) * (1.0 - rockMask);
        float shoreMask = smoothstep(5.5, 0.5, h);
        float wetMask = smoothstep(2.1, 0.1, h);
        vec3 gravel = vec3(0.46, 0.43, 0.37) * (0.75 + 0.4 * gTex1.r) * mix(1.0, 0.58, wetMask);
        // Geological horizontal strata bands & crevice darkening on alpine cliff faces
        float strata = 0.84 + 0.16 * sin(h * 0.28 + nMacro.a * 4.2 + sin(vWPos.x * 0.015) * 2.1);
        float strataTint = 0.5 + 0.5 * sin(h * 0.11 + nMacro.b * 3.0);
        rockCol *= strata * mix(vec3(0.88, 0.84, 0.78), vec3(0.76, 0.79, 0.84), strataTint);
        vec3 screeCol = vec3(0.44, 0.42, 0.39) * (0.70 + 0.50 * texture(uRockTex, vWPos.xz * 0.11).r);

        // Regional Jungle floor shift (rich emerald/mossy tropical soil around east jungle basin!)
        float jungleMask = smoothstep(210.0, 320.0, vWPos.x) * smoothstep(320.0, 180.0, vWPos.z) * smoothstep(-320.0, -140.0, vWPos.z) * (1.0 - rockMask);
        vec3 jungleFloor = mix(gTex1, vec3(0.10, 0.22, 0.07), 0.55) * mix(vec3(0.72, 0.88, 0.58), vec3(0.45, 0.36, 0.24), smoothstep(0.55, 0.82, meadowVar));
        grassCol = mix(grassCol, jungleFloor, jungleMask * 0.72);

        float snowMask = smoothstep(112.0, 162.0, h + (macro - 0.5) * 34.0) * smoothstep(0.44, 0.72, slope);
        snowMask = max(snowMask, g.uWeatherParams.y * smoothstep(0.42, 0.72, slope));
        snowMaskOut = snowMask;

        float detFade = mix(1.0, 0.22, smoothstep(45.0, 260.0, distCam));
        vec3 nrx = texture(uRockNrmTex, vWPos.zy * 0.045).xyz * 2.0 - 1.0;
        vec3 nry = texture(uRockNrmTex, vWPos.xz * 0.045).xyz * 2.0 - 1.0;
        vec3 nrz = texture(uRockNrmTex, vWPos.xy * 0.045).xyz * 2.0 - 1.0;
        vec3 rockBump = vec3(0.0, nrx.y, nrx.x) * blend.x
                      + vec3(nry.x, 0.0, nry.y) * blend.y
                      + vec3(nrz.x, nrz.y, 0.0) * blend.z;
        vec3 meadowBump = vec3((gTex1.g - 0.5) * 0.38, 0.0, (gTex2.g - 0.5) * 0.38);
        float bumpStr = mix(0.32, 0.96, rockMask) * (1.0 - snowMask * 0.65) * detFade;
        N = normalize(N + mix(meadowBump, rockBump, max(rockMask, max(shoreMask * 0.6, talusMask * 0.5))) * bumpStr);

        albedo = mix(grassCol, screeCol, talusMask * 0.68);
        albedo = mix(albedo, gravel, shoreMask * 0.85);
        albedo = mix(albedo, rockCol, rockMask);
        albedo = mix(albedo, vec3(0.89, 0.92, 0.96), snowMask);
        albedo *= vCol;
        float dryMeadowRough = mix(0.94, 0.80, meadowVar);
        rough = mix(dryMeadowRough, 0.78, max(rockMask, talusMask * 0.5));
        rough = mix(rough, 0.24, wetMask * (1.0 - rockMask * 0.35));
        rough = mix(rough, 0.52, snowMask);
        metal = 0.0;
        clearcoat = 0.0;
        vAo = mix(0.60, 1.0, smoothstep(-2.0, 14.0, h + slope * 12.0)) * mix(1.0, 0.86, rockMask * (1.0 - strata));
    } else if (matMode == 6) {
        // City Glass-Curtain Skyscraper Facade (lit office windows at sunset/night + reflective glass + crisp mullions!)
        vec4 fAlb = texture(uAlbedoTex, vUv);
        float fRgh = texture(uRoughTex, vUv).r;
        vec2 nXY = texture(uNormalTex, vUv).xy * 2.0 - 1.0;
        vec3 dPdx = dFdx(vWPos), dPdy = dFdy(vWPos);
        vec2 dUdx = dFdx(vUv), dUdy = dFdy(vUv);
        vec3 tRaw = dPdx * dUdy.y - dPdy * dUdx.y;
        float tLen2 = dot(tRaw, tRaw);
        if (tLen2 > 1e-8) {
            vec3 T = tRaw * inversesqrt(tLen2);
            vec3 B = normalize(cross(N, T) + vec3(0.0, 1e-6, 0.0));
            T = normalize(cross(B, N) + vec3(1e-6, 0.0, 0.0));
            N = normalize(N + (T * nXY.x + B * nXY.y) * 0.45);
        }
        albedo = pow(max(fAlb.rgb, vec3(0.0)), vec3(1.45)) * vCol;
        rough = clamp(fRgh, 0.05, 0.68);
        bool isGlass = (rough < 0.20);
        metal = isGlass ? 0.90 : 0.12;
        clearcoat = isGlass ? 0.90 : 0.0;
        float nightGlow = smoothstep(0.36, -0.04, sunDir.y) * 1.9 + 0.12;
        if (isGlass) {
            float luma = dot(fAlb.rgb, vec3(0.30, 0.59, 0.11));
            float warmBias = fAlb.r - fAlb.b;
            if (warmBias > 0.14 && luma > 0.25) emissive += vec3(1.0, 0.72, 0.36) * luma * nightGlow * 1.35;
            else if (warmBias < -0.18 && luma > 0.22) emissive += vec3(0.28, 0.80, 1.0) * luma * nightGlow * 1.10;
        }
    } else if (matMode == 2) {
        // Exact Web Automotive Metallic Clearcoat Paint (anti-aliased flake micro-shimmer)
        float NdotV = max(dot(N, V), 0.0);
        float flake = hash21(floor(vWPos.xz * 260.0 + vWPos.y * 180.0));
        float fAmt = mix(0.028, 0.0, smoothstep(5.0, 16.0, distCam)) * flake;
        albedo = mix(pc.uBaseMetal.rgb, pc.uFlakeRough.rgb, pow(max(1.0 - NdotV, 1e-6), 2.4) * 0.42 + fAmt) * vCol;
        if (useTex > 0) {
            albedo *= pow(max(texture(uAlbedoTex, vUv).rgb, 0.0), vec3(2.2));
        }
        rough = pc.uFlakeRough.w;
        metal = pc.uBaseMetal.w;
        clearcoat = 1.0;
    } else if (matMode == 3) {
        albedo = pc.uBaseMetal.rgb * vCol;
        if (useTex > 0) {
            albedo *= pow(max(texture(uAlbedoTex, vUv).rgb, 0.0), vec3(2.2));
        }
        rough = pc.uFlakeRough.w;
        metal = pc.uBaseMetal.w;
        clearcoat = pc.uEmissiveCC.w;
    } else if (matMode == 4) {
        // Crystal-Clear Flowing Alpine Lake & Shallow River Ford Water (Planar + HW-RT / CS-Proxy + Caustics + 6-Node Kelvin V-Wake!)
        float riverBand = smoothstep(140.0, 310.0, vWPos.x);
        vec2 flowVel = mix(vec2(0.020, 0.013), vec2(-0.220, 0.026), riverBand);
        vec2 p1 = vWPos.xz * mix(0.0068, 0.025, riverBand) + flowVel * time;
        vec2 p2 = vWPos.xz * mix(0.0138, 0.052, riverBand) - flowVel * time * 0.72 + vec2(3.7, -1.9);
        vec4 wn1 = texture(uNoiseTex, p1);
        vec4 wn2 = texture(uNoiseTex, p2);
        float h1 = wn1.r * 0.68 + wn1.b * 0.32;
        float h2 = wn2.g * 0.68 + wn2.a * 0.32;
        vec2 nGrad = vec2((h1 - 0.5) * 0.24 + (h2 - 0.5) * 0.16, (h2 - 0.5) * 0.24 - (h1 - 0.5) * 0.16);

        // Multi-node Kelvin V-wake + organic concentric ripples across car & oncoming traffic!
        float wakeFoam = 0.0;
        float turb = 0.48 + 0.52 * wn1.b;
        for (int ni = 0; ni < 6; ++ni) {
            float str = g.uWakeNodes[ni].w;
            if (str < 0.02) continue;
            vec2 wd = vWPos.xz - g.uWakeNodes[ni].xz;
            float wDist = length(wd);
            if (wDist < 16.0) {
                float ringWave = sin(wDist * 3.1 - time * 11.5 + wn2.r * 2.3 + float(ni));
                float env = exp(-wDist * 0.24) * str;
                nGrad += normalize(wd + vec2(1e-4)) * ringWave * env * 0.22 * turb;
                float crest = pow(max(ringWave, 0.0), 4.2);
                wakeFoam += crest * exp(-wDist * 0.30) * str * turb * 0.34;
            }
        }
        // Instant sharp bow V-wave directly flanking the live car hull
        if (g.uWaterWakePosStr.w > 0.01) {
            vec3 relC = vWPos - g.uCarPosWaterY.xyz;
            float lz = dot(relC.xz, g.uCarFwdClipY.xz);
            float lx = abs(dot(relC.xz, g.uCarRightHalfW.xz));
            if (lz < 3.5 && lz > -14.0 && lx < 12.0) {
                float vTarget = max(0.95, 1.05 + max(2.2 - lz, 0.0) * 0.46);
                float vBand = exp(-pow((lx - vTarget) * 1.45, 2.0)) * smoothstep(3.2, 1.2, lz) * smoothstep(-13.5, -2.5, lz);
                wakeFoam += vBand * g.uWaterWakePosStr.w * turb * 0.55;
                nGrad += normalize(relC.xz + vec2(1e-4)) * vBand * g.uWaterWakePosStr.w * 0.28;
            }
        }
        wakeFoam = clamp(wakeFoam, 0.0, 0.88);

        vec3 nW = normalize(vec3(nGrad.x, 1.0, nGrad.y));
        float NdotV = max(dot(nW, V), 0.0);
        vec3 R = reflect(-V, nW);
        R.y = max(R.y, 0.015);
        vec3 envRefl = sampleEnvLod(R, 0.03, isCubePass, zenith, horizon, ground);
        vec3 refl = envRefl;

        // 1) Half-res planar reflection (reflects terrain, sky, viaduct, trees, car!)
        if (usePlanar > 0.5 && isCubePass < 0.5) {
            vec4 rp = vReflClip;
            vec2 ruv = (rp.xy / max(rp.w, 0.001)) * 0.5 + 0.5 + nW.xz * 0.042;
            float edge = smoothstep(0.0, 0.08, ruv.x) * smoothstep(1.0, 0.92, ruv.x)
                       * smoothstep(0.0, 0.08, ruv.y) * smoothstep(1.0, 0.92, ruv.y) * step(0.0, rp.w);
            refl = mix(refl, texture(uPlanarRefl, clamp(ruv, 0.002, 0.998)).rgb, edge);
        }
        // 2) Hardware Ray Query RT reflection across trees, viaduct, Mirror Plaza, car & moving traffic!
#ifdef USE_RAY_QUERY
        if (rtActive > 0.5 && isCubePass < 0.5) {
            vec3 rtCol = rtTraceReflection(vWPos + vec3(0.0, 0.08, 0.0), R, 0.04, true,
                sunDir, sunColor, sunInt, zenith, horizon, ground, skyAmb, fogColor, fogDens, isCubePass);
            // When planar reflection is skipped/far, HW-RT carries 100% of world-space water reflections!
            float rtBlend = (usePlanar > 0.5) ? 0.55 : 0.92;
            refl = mix(refl, rtCol, rtBlend);
        }
#endif

        // Shallow riverbed refraction tint + animated dual-layer Worley caustics
        float caust = evalCaustics(vWPos.xz + nW.xz * 3.5 - vec2(time * 0.85 * riverBand, 0.0), time);
        vec3 deepCol = vec3(0.022, 0.095, 0.145);
        vec3 shallowTint = vec3(0.07, 0.28, 0.26) + sunColor * vec3(0.45, 0.85, 0.72) * caust * 0.26 * smoothstep(-0.02, 0.12, sunDir.y);
        vec3 baseWater = mix(deepCol, shallowTint, 0.25 + 0.65 * riverBand);

        float fres = 0.06 + 0.94 * pow(max(1.0 - NdotV, 1e-6), 3.8);
        vec3 H = normalize(V + sunDir);
        float spec = D_GGX(max(dot(nW, H), 0.0), 0.04) * 0.62;
        vec3 col = mix(baseWater, refl * 1.04, clamp(fres * 1.12, 0.22, 0.94));
        col += sunColor * sunInt * spec * smoothstep(-0.01, 0.08, sunDir.y);

        // Rushing river foam streaks + multi-node Kelvin V-wake froth!
        float foam = smoothstep(0.69, 0.85, h1 * 0.6 + h2 * 0.4) * (0.08 + 0.24 * riverBand) + wakeFoam;
        col = mix(col, vec3(0.86, 0.94, 0.98), clamp(foam, 0.0, 0.92));
        col = applyAerialFog(col, vWPos, camPos, sunDir, sunColor, fogColor, fogDens);

        float fordSpot = smoothstep(465.0, 492.0, vWPos.x) * smoothstep(545.0, 518.0, vWPos.x)
                       * smoothstep(395.0, 362.0, vWPos.z) * smoothstep(275.0, 308.0, vWPos.z);
        float waterAlpha = mix(0.92, 0.56 + clamp(fres * 0.30 + wakeFoam * 0.32, 0.0, 0.38), fordSpot);
        fragColor = vec4(max(col, 0.0), waterAlpha);
        return;
    } else if (matMode == 5) {
        vec3 col = (pc.uBaseMetal.rgb + pc.uEmissiveCC.rgb) * vCol;
        col = applyAerialFog(col, vWPos, camPos, sunDir, sunColor, fogColor, fogDens);
        fragColor = vec4(max(col, 0.0), 1.0);
        return;
    }

    // ---- Main PBR Lighting Equation (GGX Direct Sun + RT/PCF Shadows + IBL + Clearcoat + SSR + SSAO/RT-AO) ----
    float NdotV = max(dot(N, V), 0.001);
    float NdotL = max(dot(N, sunDir), 0.0);
    vec3 F0 = mix(vec3(0.04), albedo, metal);
    float shadow = 0.0;
    if (NdotL > 0.0) {
#ifdef USE_RAY_QUERY
        if (rtActive > 0.5 && isCubePass < 0.5 && distCam < 130.0) {
            float rtSh = rtTraceSoftSunShadow(vWPos, N, sunDir, matMode == 2 || matMode == 3);
            if (distCam > 96.0) {
                float pcfSh = computeShadowPCF(vWPos, N, sunDir, NdotL, distCam, isCubePass, shadowTexel);
                shadow = mix(rtSh, pcfSh, smoothstep(96.0, 130.0, distCam));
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

    vec3 H = normalize(V + sunDir);
    float NdotH = max(dot(N, H), 0.0);
    float VdotH = max(dot(V, H), 0.0);
    float D = D_GGX(NdotH, max(rough, 0.04));
    float G = G_SchlickGGX(NdotV, rough) * G_SchlickGGX(NdotL, rough);
    vec3 F = F_Schlick(VdotH, F0);
    vec3 kD = (1.0 - F) * (1.0 - metal);
    vec3 sunRad = sunColor * sunInt * smoothstep(-0.04, 0.06, sunDir.y);
    vec3 direct = (kD * albedo / PI + (D * G * F) / max(4.0 * NdotV * NdotL, 0.001)) * sunRad * NdotL * shadow;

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

    // Exact Web Clearcoat specular lobe (0.28 keeps Solaris Red deep & glossy — ZERO tan hood blowout!)
    if (clearcoat > 0.01) {
        float ccD = D_GGX(NdotH, 0.045);
        float ccF = 0.04 + 0.96 * pow(max(1.0 - VdotH, 1e-6), 5.0);
        direct += sunRad * ccD * ccF * clearcoat * 0.28 * NdotL * shadow;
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

    // IBL + SSR + Hardware Ray Query RT Reflections!
    vec3 R = reflect(-V, N);
    vec3 envDiff = mix(ground, skyAmb, N.y * 0.5 + 0.5) * ambBoost;
    vec3 envSpec = sampleEnvLod(R, rough, isCubePass, zenith, horizon, ground);
    vec3 ccEnv = envSpec;
    if (clearcoat > 0.01) {
        ccEnv = sampleEnvLod(R, 0.03, isCubePass, zenith, horizon, ground);
    }

    float rtAo = 1.0;
#ifdef USE_RAY_QUERY
    bool isMirrorSurf = (matMode == 3 && metal > 0.85 && rough < 0.09);
    if (rtActive > 0.5 && isCubePass < 0.5 && distCam < 34.0 && matMode != 2 && !isMirrorSurf) {
        rtAo = rtTraceAO(vWPos, N, matMode == 3);
    }
#endif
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
            envDiff = mix(envDiff, giRgb * 0.95, clamp(gi.a * 0.80, 0.0, 0.80));
        }
    }

    vec3 Fenv = F_SchlickRough(NdotV, F0, rough);
    vec3 kDenv = (1.0 - Fenv) * (1.0 - metal);

    float totalAO = clamp(ssao * rtAo * contactAO * vAo, 0.05, 1.0);
    float specAO = clamp(pow(max(totalAO + NdotV, 1e-5), exp2(-16.0 * rough - 1.0)) - 1.0 + totalAO, 0.08, 1.0);

    bool isPureMirror = (matMode == 3 && metal > 0.85 && rough < 0.09);
    float specScale = isPureMirror ? 1.06 : (matMode == 2 ? 0.78 : 0.76);
    vec3 ambient = kDenv * albedo * envDiff * totalAO + envSpec * Fenv * specAO * specScale;
    if (clearcoat > 0.01) {
        float ccFres = isPureMirror ? (0.45 + 0.55 * pow(max(1.0 - NdotV, 1e-6), 3.2))
                                    : (0.04 + 0.88 * pow(max(1.0 - NdotV, 1e-6), 4.2));
        // Do NOT crush horizontal reflections (R.y <= 0) on vertical Mirror Plaza walls & chrome!
        float rimGlow = mix(0.68 + 0.32 * smoothstep(-0.2, 0.5, R.y), 1.0, step(0.65, metal));
        ambient = ambient * (1.0 - ccFres * clearcoat * (isPureMirror ? 0.18 : 0.38))
                + ccEnv * ccFres * clearcoat * specAO * (isPureMirror ? 1.02 : 0.94) * rimGlow;
    }

    // Exact Web atmospheric grazing-angle Fresnel rim light
    vec3 rimLight = vec3(0.0);
    if (matMode == 2 || matMode == 3) {
        float fresRim = pow(max(1.0 - NdotV, 1e-6), 3.6);
        float rimMask = smoothstep(-0.15, 0.55, N.y) * 0.6 + smoothstep(-0.1, 0.75, dot(N, sunDir)) * 0.4;
        vec3 rimTint = mix(horizon, sunColor, 0.55);
        rimLight = rimTint * fresRim * rimMask * totalAO * (matMode == 2 ? 0.36 : 0.16) * (0.45 + 0.55 * sunInt * 0.3);
    }

    vec3 color = direct + ambient + hlLight + emissive + rimLight;
    float contactContrast = mix(1.0, totalAO, 0.24 * (1.0 - clearcoat * 0.5));
    color *= contactContrast;

    if (isCubePass < 0.5) {
        color = applyAerialFog(color, vWPos, camPos, sunDir, sunColor, fogColor, fogDens);
    }
    fragColor = vec4(max(color, 0.0), 1.0);
}
