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
    vec4 uRtParams; // x = rtActive, y = ssrActive, z = rtQuality, w = carWaterDepth
} g;

layout(set = 1, binding = 0) uniform sampler2D uSceneHdr;
layout(set = 1, binding = 1) uniform sampler2D uDepth;
layout(set = 1, binding = 2) uniform sampler2D uNormal;

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 fragColor;

float ignHash(vec2 p) {
    return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

vec3 viewPosFromDepth(vec2 uv, float d) {
    vec4 vp = g.uInvProj * vec4(uv * 2.0 - 1.0, d, 1.0);
    return vp.xyz / max(vp.w, 1e-5);
}

void main() {
    if (g.uRtParams.y < 0.5) { fragColor = vec4(0.0); return; }

    vec4 nSample = texture(uNormal, vUv);
    float reflMask = nSample.a;
    if (reflMask < 0.05) { fragColor = vec4(0.0); return; }

    float depth = texture(uDepth, vUv).r;
    if (depth >= 0.9998) { fragColor = vec4(0.0); return; }

    vec3 P = viewPosFromDepth(vUv, depth);
    vec3 N = normalize(nSample.xyz * 2.0 - 1.0);
    vec3 V = normalize(-P);
    vec3 R = normalize(reflect(-V, N));
    float NdotV = max(dot(N, V), 0.001);

    // Avoid self-tracing steeply back into the camera near plane
    if (R.z > 0.72) { fragColor = vec4(0.0); return; }

    int maxSteps = g.uRtParams.z > 1.5 ? 28 : (g.uRtParams.z > 0.5 ? 20 : 14);
    float stepLen = mix(0.65, 2.2, clamp(length(P) / 60.0, 0.0, 1.0));
    float jitter = ignHash(gl_FragCoord.xy);
    vec3 rayP = P + N * 0.08 + R * (stepLen * (0.25 + jitter * 0.5));

    vec2 hitUv = vec2(0.0);
    bool hit = false;
    float prevZ = rayP.z;
    for (int i = 0; i < 28; ++i) {
        if (i >= maxSteps) break;
        rayP += R * stepLen;
        stepLen *= 1.09;
        vec4 clip = g.uProj * vec4(rayP, 1.0);
        if (clip.w <= 0.001) break;
        vec2 suv = (clip.xy / clip.w) * 0.5 + 0.5;
        if (suv.x < 0.002 || suv.x > 0.998 || suv.y < 0.002 || suv.y > 0.998) break;
        float sd = texture(uDepth, suv).r;
        if (sd >= 0.9998) { prevZ = rayP.z; continue; }
        vec3 sp = viewPosFromDepth(suv, sd);
        float dz = sp.z - rayP.z; // view-space Z is negative forward; hit when ray is slightly behind surface (dz > 0)
        float thick = max(stepLen * 1.85, 0.65);
        if (dz > 0.03 && dz < thick && prevZ >= sp.z - 0.5) {
            // Binary refinement (4 taps) for razor-sharp car/road/guardrail reflections
            vec3 lo = rayP - R * stepLen;
            vec3 hi = rayP;
            for (int bi = 0; bi < 4; ++bi) {
                vec3 mid = (lo + hi) * 0.5;
                vec4 mc = g.uProj * vec4(mid, 1.0);
                vec2 muv = (mc.xy / max(mc.w, 1e-4)) * 0.5 + 0.5;
                vec3 msp = viewPosFromDepth(muv, texture(uDepth, muv).r);
                if (msp.z > mid.z) hi = mid;
                else lo = mid;
                hitUv = muv;
            }
            hit = true;
            break;
        }
        prevZ = rayP.z;
    }

    if (!hit) { fragColor = vec4(0.0); return; }
    float edgeX = smoothstep(0.0, 0.10, hitUv.x) * smoothstep(1.0, 0.90, hitUv.x);
    float edgeY = smoothstep(0.0, 0.10, hitUv.y) * smoothstep(1.0, 0.90, hitUv.y);
    float fres = 0.06 + 0.94 * pow(max(1.0 - NdotV, 1e-6), 4.2);
    float conf = edgeX * edgeY * reflMask * clamp(fres * 1.35, 0.08, 0.92);
    vec3 col = clamp(texture(uSceneHdr, hitUv).rgb, 0.0, 6.0);
    fragColor = vec4(col * conf, conf);
}
