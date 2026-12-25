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

layout(location = 0) in vec3 vWPos;
layout(location = 1) in vec3 vWNorm;
layout(location = 2) in vec2 vUv;
layout(location = 3) in vec3 vCol;
layout(location = 4) in vec4 vReflClip;

layout(location = 0) out vec4 fragColor;

const float PI = 3.14159265359;

float ignHash(vec2 p) {
    return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

vec2 worleyPair(vec2 p) {
    vec2 n = floor(p);
    vec2 f = fract(p);
    float d1 = 8.0;
    float d2 = 8.0;
    for (int j = -1; j <= 1; ++j) {
        for (int i = -1; i <= 1; ++i) {
            vec2 off = vec2(float(i), float(j));
            vec2 rnd = texture(uNoiseTex, (n + off) * 0.071 + 0.31).rg;
            vec2 r = off + rnd - f;
            float d = dot(r, r);
            if (d < d1) { d2 = d1; d1 = d; }
            else if (d < d2) { d2 = d; }
        }
    }
    return vec2(sqrt(d1), sqrt(d2));
}

float evalCaustics(vec2 pos, float time) {
    vec2 p1 = pos * 0.28 + vec2(time * 0.14, -time * 0.09);
    vec2 p2 = pos * 0.43 + vec2(-time * 0.11, time * 0.15);
    vec2 w1 = worleyPair(p1);
    vec2 w2 = worleyPair(p2);
    float c1 = smoothstep(0.24, 0.0, w1.y - w1.x);
    float c2 = smoothstep(0.28, 0.0, w2.y - w2.x);
    return clamp(pow(max(c1 * 0.6 + c2 * 0.55, 1e-6), 1.35) * 1.6, 0.0, 1.8);
}

vec3 fresnelSchlick(float cosT, vec3 F0) {
    return F0 + (1.0 - F0) * pow(clamp(1.0 - cosT, 1e-6, 1.0), 5.0);
}
vec3 fresnelSchlickRough(float cosT, vec3 F0, float r) {
    return F0 + (max(vec3(1.0 - r), F0) - F0) * pow(clamp(1.0 - cosT, 1e-6, 1.0), 5.0);
}
float distGGX(float NdotH, float r) {
    float a = r * r;
    float a2 = a * a;
    float d = NdotH * NdotH * (a2 - 1.0) + 1.0;
    return a2 / max(PI * d * d, 0.0001);
}
float geomSmith(float NdotV, float NdotL, float r) {
    float k = (r + 1.0) * (r + 1.0) * 0.125;
    float g1 = NdotV / max(NdotV * (1.0 - k) + k, 0.0001);
    float g2 = NdotL / max(NdotL * (1.0 - k) + k, 0.0001);
    return g1 * g2;
}

float computeShadow(vec3 wpos, vec3 N, vec3 sunDir) {
    float rawNdotL = dot(N, sunDir);
    if (rawNdotL <= 0.0) return 0.0;
    float slopeBias = mix(0.08, 0.36, 1.0 - clamp(rawNdotL, 0.0, 1.0));
    if (sunDir.y < 0.25) slopeBias *= 1.35;
    vec3 biasedPos = wpos + N * slopeBias;
    vec4 ls = g.uLightVP * vec4(biasedPos, 1.0);
    vec3 proj = ls.xyz / max(ls.w, 1e-5);
    vec2 uv = proj.xy * 0.5 + 0.5;
    float z = proj.z;
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0 || z < 0.0 || z > 1.0) return 1.0;

    float texel = g.uInvScreenFlags.z;
    float bias = 0.0009 + 0.0014 * (1.0 - clamp(rawNdotL, 0.0, 1.0));
    float ang = ignHash(gl_FragCoord.xy) * 6.2831853;
    float ca = cos(ang), sa = sin(ang);
    mat2 rot = mat2(ca, -sa, sa, ca);
    float sum = 0.0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            vec2 off = rot * vec2(float(x), float(y)) * texel * 1.35;
            float d = texture(uShadowMap, uv + off).r;
            sum += (z - bias <= d) ? 1.0 : 0.0;
        }
    }
    return sum / 9.0;
}

vec3 perturbNormal(vec3 N, vec3 p, vec2 uv, vec3 mapN, float strength) {
    vec3 dp1 = dFdx(p);
    vec3 dp2 = dFdy(p);
    vec2 duv1 = dFdx(uv);
    vec2 duv2 = dFdy(uv);
    vec3 dp2perp = cross(dp2, N);
    vec3 dp1perp = cross(N, dp1);
    vec3 T = dp2perp * duv1.x + dp1perp * duv2.x;
    vec3 B = dp2perp * duv1.y + dp1perp * duv2.y;
    float invmax = inversesqrt(max(dot(T, T), dot(B, B)) + 1e-8);
    mat3 TBN = mat3(T * invmax, B * invmax, N);
    vec3 ts = vec3((mapN.xy * 2.0 - 1.0) * strength, mapN.z * 2.0 - 1.0);
    return normalize(TBN * ts);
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

    if (clipEnabled > 0.5 && vWPos.y < g.uCarFwdClipY.w) discard;

    int matMode = pc.uFlags.x;
    int useTex = pc.uFlags.y;

    vec3 N = normalize(vWNorm);
    vec3 V = normalize(camPos - vWPos);
    float dist = length(camPos - vWPos);

    if (matMode == 5) {
        vec3 em = pc.uEmissiveCC.rgb;
        vec3 base = pc.uBaseMetal.rgb * 0.25 + em;
        float fogT = 1.0 - exp(-pow(max(dist * fogDens, 1e-6), 1.35));
        fragColor = vec4(mix(base, fogColor, clamp(fogT * 0.65, 0.0, 0.92)), 1.0);
        return;
    }

    vec3 albedo = pc.uBaseMetal.rgb * vCol;
    float metallic = pc.uBaseMetal.w;
    float roughness = pc.uFlakeRough.w;
    float clearcoat = pc.uEmissiveCC.w;
    float vertexAO = clamp(min(min(vCol.r, vCol.g), vCol.b) * 0.35 + 0.65, 0.45, 1.0);
    float snowMask = 0.0;

    if (matMode == 0) {
        // Road asphalt, concrete, guardrail, signs
        vec3 tx = texture(uAlbedoTex, vUv).rgb;
        albedo = tx * vCol;
        vec3 nMap = texture(uNormalTex, vUv).rgb;
        N = perturbNormal(N, vWPos, vUv, nMap, 0.36);
        roughness = clamp(texture(uRoughTex, vUv).r * roughness, 0.14, 0.98);
        vertexAO = 1.0;
    } else if (matMode == 1) {
        // Alpine Terrain: meadow grass, wet shoreline, granite cliff triplanar, snow peaks
        float h = vWPos.y;
        float slope = 1.0 - clamp(N.y, 0.0, 1.0);
        vec3 grassT = texture(uTerrainTex, vWPos.xz * 0.065).rgb;
        vec3 macro = texture(uNoiseTex, vWPos.xz * 0.008).rgb;
        grassT *= mix(0.84, 1.15, macro.r);

        // Soft triplanar granite rock
        vec3 bw = abs(N); bw = bw * bw * bw; bw /= (bw.x + bw.y + bw.z + 1e-4);
        vec3 rX = texture(uRockTex, vWPos.zy * 0.075).rgb;
        vec3 rY = texture(uRockTex, vWPos.xz * 0.075).rgb;
        vec3 rZ = texture(uRockTex, vWPos.xy * 0.075).rgb;
        vec3 rockT = rX * bw.x + rY * bw.y + rZ * bw.z;

        // Detail rock normal perturbation on slopes & alpine outcrops
        vec3 rn = texture(uRockNrmTex, vWPos.xz * 0.11 + vWPos.xy * 0.04).rgb;
        N = perturbNormal(N, vWPos, vWPos.xz * 0.11, rn, mix(0.22, 0.72, smoothstep(0.12, 0.45, slope)));

        float rockMask = smoothstep(0.18, 0.42, slope + (macro.g - 0.5) * 0.14);
        float shoreWet = 1.0 - smoothstep(waterY - 0.5, waterY + 2.2, h);
        snowMask = smoothstep(78.0, 126.0, h + (macro.b - 0.5) * 18.0) * (1.0 - smoothstep(0.32, 0.62, slope));

        albedo = mix(grassT * vec3(0.95, 1.04, 0.86), rockT * vec3(0.88, 0.87, 0.85), rockMask);
        vec3 shoreCol = mix(vec3(0.28, 0.25, 0.20), rockT * 0.62, 0.55);
        albedo = mix(albedo, shoreCol, shoreWet * 0.88);
        albedo = mix(albedo, vec3(0.90, 0.94, 0.99), snowMask);

        roughness = mix(0.88, 0.95, rockMask);
        roughness = mix(roughness, 0.30, shoreWet * 0.78);
        roughness = mix(roughness, 0.42, snowMask * 0.75);
        albedo *= vCol;
    } else if (matMode == 2 || matMode == 3) {
        if (useTex == 1) {
            albedo = texture(uAlbedoTex, vUv).rgb * pc.uBaseMetal.rgb;
        } else {
            albedo = pc.uBaseMetal.rgb;
        }
        vertexAO = 1.0;
    } else if (matMode == 4) {
        // Alpine Lake & River Water: Gerstner-like wave normals + Planar Reflection + CubeMap + Caustics
        vec2 wp = vWPos.xz;
        vec2 n1 = texture(uNoiseTex, wp * 0.032 + vec2(time * 0.025, time * 0.018)).rg * 2.0 - 1.0;
        vec2 n2 = texture(uNoiseTex, wp * 0.075 + vec2(-time * 0.031, time * 0.027)).rg * 2.0 - 1.0;
        vec2 wave = (n1 * 0.6 + n2 * 0.4) * 0.14;
        N = normalize(vec3(wave.x, 1.0, wave.y));
        float NdotV = max(dot(N, V), 0.02);
        float fresnel = 0.03 + 0.97 * pow(max(1.0 - NdotV, 1e-6), 4.2);

        vec3 R = reflect(-V, N);
        R.y = max(R.y, 0.02);
        vec3 reflCol = textureLod(uEnvCube, R, 0.0).rgb;
        if (usePlanar > 0.5) {
            vec2 ruv = (vReflClip.xy / max(vReflClip.w, 1e-4)) * 0.5 + 0.5;
            ruv += wave * 0.045;
            float border = smoothstep(0.0, 0.08, ruv.x) * smoothstep(1.0, 0.92, ruv.x) *
                           smoothstep(0.0, 0.08, ruv.y) * smoothstep(1.0, 0.92, ruv.y);
            vec3 pCol = texture(uPlanarRefl, clamp(ruv, 0.002, 0.998)).rgb;
            reflCol = mix(reflCol, pCol, border * 0.88);
        }

        // Shallow riverbed refraction + animated sun-tinted Worley caustics
        float caust = evalCaustics(wp, time) * max(sunDir.y * 1.4, 0.15);
        vec3 deepWater = vec3(0.03, 0.13, 0.18) * (0.45 + skyAmb * 0.9);
        vec3 shallowBed = vec3(0.10, 0.28, 0.28) * (0.6 + 0.4 * ambBoost) + sunColor * caust * 0.34;
        vec3 bodyCol = mix(shallowBed, deepWater, smoothstep(0.12, 0.72, NdotV));

        vec3 H = normalize(sunDir + V);
        float spec = pow(max(dot(N, H), 1e-6), 220.0) * sunInt * 2.8;
        vec3 wCol = mix(bodyCol, reflCol, clamp(fresnel * 0.92, 0.08, 0.95)) + sunColor * spec;
        float fogT = 1.0 - exp(-pow(max(dist * fogDens, 1e-6), 1.32));
        fragColor = vec4(mix(wCol, fogColor, clamp(fogT, 0.0, 0.96)), 1.0);
        return;
    }

    float NdotV = max(dot(N, V), 0.001);
    float NdotL = max(dot(N, sunDir), 0.0);
    float shadow = (isCubePass > 0.5 || dist > 118.0) ? 1.0 : computeShadow(vWPos, N, sunDir);

    // Underwater caustics on submerged terrain/piers/abutments
    vec3 causticAdd = vec3(0.0);
    if (vWPos.y < waterY + 0.05 && matMode <= 1) {
        float depthW = clamp((waterY - vWPos.y) / 3.8, 0.0, 1.0);
        float c = evalCaustics(vWPos.xz, time) * (1.0 - depthW * 0.55) * max(N.y, 0.25);
        causticAdd = sunColor * c * 0.36 * (0.35 + 0.65 * shadow);
        albedo = mix(albedo, albedo * vec3(0.45, 0.78, 0.85), depthW * 0.68);
    }

    // Dual-radius SSAO + analytic car contact shadow
    float ssao = 1.0;
    if (aoEnabled > 0.5 && isCubePass < 0.5 && matMode <= 1) {
        vec2 suv = gl_FragCoord.xy * g.uInvScreenFlags.xy;
        ssao = texture(uSSAOMap, suv).r;
    }
    vec2 carRel = vWPos.xz - g.uCarPosWaterY.xz;
    float cFwd = dot(carRel, g.uCarFwdClipY.xz);
    float cRgt = dot(carRel, g.uCarRightHalfW.xz);
    float contactAO = 1.0;
    if (matMode == 0 && abs(vWPos.y - g.uCarPosWaterY.y) < 1.2) {
        vec2 q = vec2(abs(cRgt) / max(g.uCarRightHalfW.w * 1.18, 0.5), abs(cFwd) / max(g.uHlPos0HalfL.w * 1.12, 0.8));
        float boxD = max(q.x, q.y);
        float cMask = 1.0 - smoothstep(0.62, 1.32, boxD);
        contactAO = 1.0 - cMask * 0.68;
    }
    float totalAO = clamp(ssao * vertexAO * contactAO, 0.16, 1.0);

    // Direct Sun Cook-Torrance BRDF
    vec3 F0 = mix(vec3(0.04), albedo, metallic);
    vec3 H = normalize(sunDir + V);
    float NdotH = max(dot(N, H), 0.0);
    float HdotV = max(dot(H, V), 0.0);
    vec3 F = fresnelSchlick(HdotV, F0);
    float D = distGGX(NdotH, roughness);
    float G = geomSmith(NdotV, NdotL, roughness);
    vec3 spec = (D * G * F) / max(4.0 * NdotV * NdotL, 0.001);
    vec3 kD = (vec3(1.0) - F) * (1.0 - metallic);
    vec3 radiance = sunColor * sunInt;
    vec3 Lo = (kD * albedo / PI + spec) * radiance * NdotL * shadow;

    // Metallic clearcoat lobe on car body & glass
    if (clearcoat > 0.01) {
        float Dc = distGGX(NdotH, 0.06);
        float Gc = geomSmith(NdotV, NdotL, 0.06);
        vec3 Fc = fresnelSchlick(HdotV, vec3(0.04));
        Lo += (Dc * Gc * Fc / max(4.0 * NdotV * NdotL, 0.001)) * radiance * NdotL * shadow * clearcoat;
    }

    // Subtle cool-blue/warm-sun snow subsurface scattering on alpine peaks
    if (snowMask > 0.02) {
        float back = pow(clamp(dot(V, -sunDir), 1e-6, 1.0), 3.0);
        Lo += snowMask * (vec3(0.24, 0.36, 0.56) * 0.28 + sunColor * back * 0.35) * totalAO;
    }

    // Dynamic Car Headlight Pools + Nitro Rear Asphalt Bounce!
    if (matMode <= 1 && isCubePass < 0.5) {
        if (lampPower > 0.15) {
            for (int hi = 0; hi < 2; ++hi) {
                vec3 hp = hi == 0 ? g.uHlPos0HalfL.xyz : g.uHlPos1Boost.xyz;
                vec3 toP = vWPos - hp;
                float hd = length(toP);
                vec3 dir = toP / max(hd, 0.01);
                float cone = smoothstep(0.68, 0.94, dot(dir, g.uHlDirSkipCum.xyz));
                float att = clamp(1.0 - hd / 46.0, 0.0, 1.0);
                Lo += albedo * vec3(1.0, 0.92, 0.72) * (cone * att * att * lampPower * 0.95);
            }
        }
        float bg = g.uHlPos1Boost.w;
        if (bg > 0.02 && cFwd < -1.2 && cFwd > -9.5 && abs(cRgt) < 3.4 && abs(vWPos.y - g.uCarPosWaterY.y) < 1.5) {
            float bAtt = smoothstep(-9.5, -2.8, cFwd) * smoothstep(-1.2, -2.8, cFwd) * smoothstep(3.4, 0.0, abs(cRgt));
            Lo += mix(vec3(0.18, 0.65, 1.0), vec3(1.0, 0.42, 0.15), 0.35) * bAtt * bg * 0.55;
        }
    }

    // Hemisphere + Live CubeMap IBL reflections
    vec3 skyFill = mix(ground, skyAmb, N.y * 0.5 + 0.5);
    vec3 ambient = albedo * skyFill * (1.0 - metallic * 0.8) * ambBoost * totalAO;

    if (isCubePass < 0.5 && (matMode == 2 || matMode == 3 || metallic > 0.25 || clearcoat > 0.05)) {
        vec3 R = reflect(-V, N);
        vec3 env = textureLod(uEnvCube, R, roughness * 4.5).rgb;
        vec3 Fr = fresnelSchlickRough(NdotV, F0, roughness);
        ambient += env * Fr * mix(0.65, 1.25, clearcoat) * (0.55 + 0.45 * totalAO);
        if (matMode == 2) {
            // Subtle metallic flake sparkle on car paint
            float fl = pow(clamp(dot(N, V), 1e-6, 1.0), 4.0);
            ambient += pc.uFlakeRough.rgb * fl * 0.12 * totalAO;
        }
    }

    // Atmospheric grazing-angle Fresnel rim lighting on cars & traffic
    if (matMode == 2 || matMode == 3) {
        float rim = pow(max(1.0 - NdotV, 1e-6), 3.6) * clamp(N.y * 0.5 + 0.5, 0.0, 1.0) * (0.4 + 0.6 * totalAO);
        vec3 rimCol = mix(horizon, sunColor, 0.55);
        Lo += rimCol * rim * (0.28 + 0.22 * sunInt);
    }

    vec3 col = ambient + Lo + causticAdd;
    float fogT = 1.0 - exp(-pow(max(dist * fogDens, 1e-6), 1.32));
    col = mix(col, fogColor, clamp(fogT, 0.0, 0.96));
    fragColor = vec4(max(col, 0.0), 1.0);
}
