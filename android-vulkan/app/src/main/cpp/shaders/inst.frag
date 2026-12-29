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
layout(set = 1, binding = 6) uniform sampler3D uVoxelTex;
layout(set = 1, binding = 7) uniform sampler2D uBakedLightmap;
layout(set = 1, binding = 8) uniform sampler2D uLeafTex;

#ifdef USE_RAY_QUERY
layout(set = 2, binding = 0) uniform accelerationStructureEXT uTLAS;
#endif

layout(location = 0) in vec3 vWPos;
layout(location = 1) in vec3 vWNorm;
layout(location = 2) in vec2 vUv;
layout(location = 3) in vec3 vCol;
layout(location = 4) in float vTint;
layout(location = 5) in float vGrassH;

layout(location = 0) out vec4 fragColor;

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
    for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) {
        vec2 gOff = vec2(float(i), float(j));
        float h = hash21(n + gOff);
        vec2 r = gOff + (0.5 + 0.42 * sin(vec2(h * 6.2831, h * 17.31))) - f;
        md = min(md, dot(r, r));
    }
    return sqrt(md);
}
float evalCaustics(vec2 pos, float t) {
    mat2 rot = mat2(0.82, -0.57, 0.57, 0.82);
    float c1 = worleyCell(pos * 0.24 + vec2(t * 0.34, -t * 0.22));
    float c2 = worleyCell((rot * pos) * 0.31 + vec2(-t * 0.27, t * 0.31));
    return clamp(pow(clamp(c1 * 0.55 + c2 * 0.55, 0.0, 1.0), 3.4) * 2.8, 0.0, 1.8);
}

vec3 applyAerialFog(vec3 col, vec3 wPos, vec3 camPos, vec3 sunDir, vec3 sunCol, vec3 fogCol, float fogDens) {
    vec3 toV = wPos - camPos;
    float d = length(toV);
    vec3 rd = toV / max(d, 1e-4);
    float hFactor = exp(-max(wPos.y + 8.0, 0.0) * 0.0085);
    float f = clamp(1.0 - exp(-pow(max(d * fogDens * (0.68 + 0.55 * hFactor), 1e-6), 1.32)), 0.0, 0.94);
    float sunScatter = pow(max(dot(rd, sunDir), 1e-6), 6.0) * 0.42;
    return mix(col, fogCol + sunCol * sunScatter, f);
}

float computeShadowPCF(vec3 wPos, vec3 N, vec3 sunDir, float NdotL, float distCam, float isCubePass, float shadowTexel) {
    if (isCubePass > 0.5 || distCam > 72.0) return 1.0;
    float clampedNdotL = clamp(NdotL, (sunDir.y < 0.25) ? 0.35 : 0.0, 1.0);
    vec3 biasedPos = wPos + N * mix(0.08, 0.35, 1.0 - clampedNdotL);
    vec4 lp = g.uLightVP * vec4(biasedPos, 1.0);
    vec3 p = lp.xyz / max(lp.w, 1e-4);
    p.xy = p.xy * 0.5 + 0.5;
    if (p.x < 0.0 || p.x > 1.0 || p.y < 0.0 || p.y > 1.0 || p.z < 0.0 || p.z > 1.0) return 1.0;
    float bias = (sunDir.y < 0.25) ? 0.00055 : 0.00030;
    float ang = ignHash(gl_FragCoord.xy) * 6.2831853;
    mat2 rot = mat2(cos(ang), -sin(ang), sin(ang), cos(ang));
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
        sh += (p.z - bias > texture(uShadowMap, p.xy + (rot * taps[i]) * ts).r) ? 0.0 : 1.0;
    }
    return mix(sh / float(nTaps), 1.0, smoothstep(38.0, 64.0, distCam));
}

// Exact port of WebGL2 INST_FS (alpine_gt_3d_v2.html:2017-2154)
void main() {
    if (g.uRenderFlags.z > 0.5 && vWPos.y < g.uCarFwdClipY.w) discard;

    int isGrass = pc.uFlags.z;
    int useAlphaTex = pc.uFlags.w;
    vec3 camPos = g.uCamPosTime.xyz;
    vec3 V = normalize(camPos - vWPos);
    vec3 N = normalize(gl_FrontFacing ? vWNorm : -vWNorm);
    float distCam = length(camPos - vWPos);
    vec3 sunDir = normalize(g.uSunDirInt.xyz);
    vec3 sunColor = g.uSunColorExp.rgb;
    float sunInt = g.uSunDirInt.w;
    vec3 horizon = g.uHorizonStar.rgb;
    vec3 ground = g.uGroundLamp.rgb;
    vec3 skyAmb = g.uSkyAmbBoost.rgb;
    float ambBoost = g.uSkyAmbBoost.w;
    vec3 fogColor = g.uFogColorDens.rgb;
    float fogDens = g.uFogColorDens.w;
    float waterY = g.uCarPosWaterY.w;
    float time = g.uCamPosTime.w;
    float isCubePass = g.uRenderFlags.x;

    vec3 baseCol = vCol;
    float ao = 1.0;

    if (isGrass == 1) {
        vec3 rootCol = vec3(0.06, 0.13, 0.04);
        vec3 tipCol  = mix(vec3(0.22, 0.44, 0.10), vec3(0.46, 0.54, 0.15), vTint);
        baseCol = pow(max(mix(rootCol, tipCol, vGrassH), vec3(1e-6)), vec3(1.40)) * (0.84 + 0.30 * vTint);
        if (vGrassH > 0.72) {
            if (vTint > 0.94) baseCol = mix(baseCol, vec3(0.98, 0.90, 0.36), 0.80);      // golden buttercups
            else if (vTint > 0.89) baseCol = mix(baseCol, vec3(0.95, 0.96, 0.98), 0.76); // white alpine daisies
            else if (vTint > 0.85 && vTint <= 0.89) baseCol = mix(baseCol, vec3(0.62, 0.48, 0.96), 0.72); // violet lupines
        }
        ao = mix(0.26, 1.0, vGrassH);
        N = normalize(mix(vec3(0.0, 1.0, 0.0), N, 0.45));
    } else {
        if (useAlphaTex == 1) {
            baseCol *= pow(max(texture(uBarkTex, vUv).rgb, vec3(1e-6)), vec3(1.75)) * 1.05;
            vec3 ns = texture(uBarkNrmTex, vUv).xyz * 2.0 - 1.0;
            vec3 dPdx = dFdx(vWPos), dPdy = dFdy(vWPos);
            vec2 dUdx = dFdx(vUv), dUdy = dFdy(vUv);
            vec3 T = normalize(dPdx * dUdy.y - dPdy * dUdx.y + 1e-6);
            vec3 B = normalize(cross(N, T) + 1e-6);
            T = normalize(cross(B, N) + 1e-6);
            float nFade = mix(0.82, 0.15, smoothstep(20.0, 110.0, distCam));
            N = normalize(N + (T * ns.x + B * ns.y) * nFade);
        } else if (useAlphaTex == 2) {
            vec3 blend = pow(abs(N), vec3(4.0));
            blend /= max(blend.x + blend.y + blend.z, 1e-4);
            vec3 nrx = texture(uRockNrmTex, vWPos.zy * 0.25).xyz * 2.0 - 1.0;
            vec3 nry = texture(uRockNrmTex, vWPos.xz * 0.25).xyz * 2.0 - 1.0;
            vec3 nrz = texture(uRockNrmTex, vWPos.xy * 0.25).xyz * 2.0 - 1.0;
            vec3 rBump = vec3(0.0, nrx.y, nrx.x) * blend.x + vec3(nry.x, 0.0, nry.y) * blend.y + vec3(nrz.x, nrz.y, 0.0) * blend.z;
            float rFade = mix(0.9, 0.18, smoothstep(25.0, 140.0, distCam));
            N = normalize(N + rBump * rFade * 0.72);
        } else if (useAlphaTex == 3) {
            vec4 lf = texture(uLeafTex, vUv);
            if (lf.a < 0.36) discard;
            baseCol = pow(max(lf.rgb, vec3(1e-6)), vec3(2.1)) * vCol * mix(vec3(0.76, 0.94, 0.72), vec3(1.06, 0.94, 0.64), vTint);
        } else {
            baseCol = pow(max(baseCol, vec3(1e-6)), vec3(1.55)) * mix(vec3(0.68, 0.88, 0.66), vec3(0.95, 0.90, 0.62), vTint);
        }
        if (g.uInvScreenFlags.w > 0.5 && isCubePass < 0.5) {
            ao = mix(1.0, texture(uSSAOMap, gl_FragCoord.xy * g.uInvScreenFlags.xy).r, 0.65);
        }
    }

    float NdotL = max(dot(N, sunDir), 0.0);
    float NdotV = max(dot(N, V), 0.001);
    float shadow = 1.0;
    if (g.uCustomGfxParams.y > 0.5) {
#ifdef USE_RAY_QUERY
        if (g.uRtParams.x > 0.5 && g.uRtParams.z > 0.5 && isCubePass < 0.5 && distCam < 95.0) {
            vec3 upS = abs(sunDir.y) < 0.92 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
            vec3 Ts = normalize(cross(upS, sunDir));
            vec3 Bs = cross(sunDir, Ts);
            float diskR = mix(0.022, 0.038, smoothstep(0.45, 0.08, sunDir.y));
            float sumSh = 0.0;
            int nTaps = (g.uRtParams.z > 1.5) ? 6 : 4;
            for (int ti = 0; ti < 6; ++ti) {
                if (ti >= nTaps) break;
                float r = sqrt((float(ti) + 0.5) / float(nTaps)) * diskR;
                float a = float(ti) * 2.39996323;
                vec3 jDir = normalize(sunDir + (Ts * cos(a) + Bs * sin(a)) * r);
                rayQueryEXT rq;
                rayQueryInitializeEXT(rq, uTLAS, gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsOpaqueEXT, 0xFFu, vWPos + N * 0.22, 0.08, jDir, 160.0);
                while (rayQueryProceedEXT(rq)) {}
                sumSh += (rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionNoneEXT) ? 1.0 : 0.0;
            }
            shadow = smoothstep(0.0, 1.0, sumSh / float(nTaps));
        } else {
            shadow = computeShadowPCF(vWPos, N, sunDir, NdotL, distCam, isCubePass, g.uInvScreenFlags.z);
        }
#else
        shadow = computeShadowPCF(vWPos, N, sunDir, NdotL, distCam, isCubePass, g.uInvScreenFlags.z);
#endif
    }
    vec3 sunRad = sunColor * sunInt * smoothstep(-0.04, 0.06, sunDir.y);

    float wrapNdotL = clamp((dot(N, sunDir) + 0.42) / 1.42, 0.0, 1.0);
    float crownLum = clamp(dot(vCol, vec3(0.35, 0.55, 0.10)) * 2.2, 0.18, 1.0);
    float thinness = (isGrass == 1) ? mix(0.20, 1.0, vGrassH * vGrassH) : ((useAlphaTex == 0) ? mix(0.24, 1.0, crownLum) : 0.0);
    float backGlow = pow(max(dot(V, -sunDir), 1e-6), 2.8);
    float sssAmt = backGlow * thinness * (isGrass == 1 ? 1.05 : 0.62) * mix(0.38, 1.0, shadow) * ao;
    vec3 sssTint = vec3(0.58, 0.90, 0.24) * sunColor;

    // 3D Voxel GI bounce on foliage/boulders near city neon, headlights, and sunlit walls!
    vec3 vxBounce = vec3(0.0);
    if (g.uGradeVxParams.z > 0.5 && isCubePass < 0.5) {
        vec3 vxExt = vec3(32.0, 16.0, 32.0) * max(g.uVoxelOriginSz.w, 1.0);
        vec3 vxUv = (vWPos + N * 2.2 - g.uVoxelOriginSz.xyz) / vxExt;
        if (all(greaterThan(vxUv, vec3(0.02))) && all(lessThan(vxUv, vec3(0.98)))) {
            float fade = min(min(min(vxUv.x, 1.0 - vxUv.x), min(vxUv.z, 1.0 - vxUv.z)), min(vxUv.y, 1.0 - vxUv.y));
            float w = smoothstep(0.02, 0.18, fade);
            vxBounce = texture(uVoxelTex, vxUv).rgb * w * 0.58;
        }
    }

    vec2 lmUv = clamp((vWPos.xz + 1180.0) / 2360.0, vec2(0.002), vec2(0.998));
    vec3 lm = texture(uBakedLightmap, lmUv).rgb;
    float bakedAO = mix(0.68, 1.04, lm.r);
    vec3 amb = (mix(ground, skyAmb, N.y * 0.5 + 0.5) * ambBoost + mix(horizon, sunColor, 0.4) * (lm.b * 0.14) + vxBounce)
             * (ao * bakedAO) * (isGrass == 0 && useAlphaTex == 0 ? 0.72 : 1.0);
    vec3 direct = sunRad * (wrapNdotL * 0.85 * mix(0.42, 1.0, shadow));
    if (g.uCustomGfxParams.y < 0.5) {
        direct *= mix(0.55, 1.0, lm.g);
    }
    if (useAlphaTex == 2 && vWPos.y < waterY + 0.18) {
        float depth = clamp(waterY - vWPos.y, 0.0, 8.0);
        float cMask = smoothstep(-0.18, 0.25, depth) * exp(-depth * 0.16);
        direct += sunColor * vec3(0.65, 0.95, 0.90) * evalCaustics(vWPos.xz, time) * cMask * max(N.y, 0.25) * 0.65;
    }
    // Rain-wet foliage sheen
    if (g.uWeatherParams.x > 0.2 && useAlphaTex != 1) {
        vec3 H = normalize(V + sunDir);
        float wSpec = pow(max(dot(N, H), 0.0), 22.0) * g.uWeatherParams.x * 0.35 * shadow;
        direct += sunRad * wSpec;
    }
    // Frosted winter snow caps on pine/broadleaf trees & boulders in SNOW weather mode
    if (isGrass == 0 && useAlphaTex != 1 && g.uWeatherParams.y > 0.05) {
        float snCap = smoothstep(0.32, 0.72, N.y) * g.uWeatherParams.y;
        baseCol = mix(baseCol, vec3(0.86, 0.90, 0.96), snCap * 0.85);
    }

    vec3 col = baseCol * (direct + amb) + sssTint * sunInt * smoothstep(-0.04, 0.06, sunDir.y) * sssAmt * 0.54;

    // Wet shoreline & riverbed boulder Fresnel water sheen
    if (useAlphaTex == 2 && vWPos.y < waterY + 1.15) {
        float wetB = smoothstep(1.15, 0.0, vWPos.y - waterY);
        col *= mix(1.0, 0.62, wetB);
        float fresW = pow(max(1.0 - NdotV, 1e-6), 4.0) * wetB;
        col += mix(horizon, sunColor, 0.35) * fresW * 0.45;
    }

    if (isGrass == 0 && useAlphaTex != 1) {
        float fresRim = pow(max(1.0 - NdotV, 1e-6), 3.4);
        float rimMask = smoothstep(-0.1, 0.58, N.y) * 0.6 + smoothstep(-0.1, 0.72, dot(N, sunDir)) * 0.4;
        col += mix(horizon, sunColor, 0.55) * fresRim * rimMask * ao * (useAlphaTex == 2 ? 0.32 : 0.28) * (0.4 + 0.6 * sunInt * 0.28);
    }

    if (isCubePass < 0.5) {
        col = applyAerialFog(col, vWPos, camPos, sunDir, sunColor, fogColor, fogDens);
    }
    fragColor = vec4(max(col, 0.0), 1.0);
}
