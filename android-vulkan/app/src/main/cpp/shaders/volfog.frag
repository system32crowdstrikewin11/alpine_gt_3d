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

// Exact port of WebGL2 VOLFOG_FS (alpine_gt_3d_v2.html:2231-2293)
void main() {
    float d = texture(uDepth, vUv).r;
    vec4 clip = vec4(vUv * 2.0 - 1.0, min(d, 0.9999), 1.0);
    vec4 wp = g.uInvVP * clip;
    vec3 endPos = wp.xyz / max(wp.w, 1e-4);
    vec3 ro = g.uCamPosTime.xyz;
    vec3 ray = endPos - ro;
    float maxDist = min(length(ray), 185.0);
    vec3 rd = ray / max(length(ray), 1e-4);
    vec3 sunDir = normalize(g.uSunDirInt.xyz);
    float time = g.uCamPosTime.w;

    float ign = ignHash(gl_FragCoord.xy);
    int steps = max(int(g.uQualityParams.z), 8);
    float stepLen = maxDist / float(steps);
    float phase = hgPhase(dot(rd, sunDir), 0.62);
    float sunVis = smoothstep(-0.04, 0.09, sunDir.y);

    vec3 accum = vec3(0.0);
    for (int i = 0; i < 24; ++i) {
        if (i >= steps) break;
        float dist = (float(i) + ign) * stepLen;
        vec3 p = ro + rd * dist;
        float hDens = exp(-max(p.y - 4.0, 0.0) * 0.026);
        float mist = 0.62 + 0.38 * texture(uNoiseTex, p.xz * 0.0038 + vec2(time * 0.012, -time * 0.007)).g;
        float dens = hDens * mist * 0.011;

        vec4 lp = g.uLightVP * vec4(p, 1.0);
        vec3 sp = lp.xyz / max(lp.w, 1e-4);
        vec2 suv = sp.xy * 0.5 + 0.5;
        float lit = 1.0;
        if (suv.x > 0.0 && suv.x < 1.0 && suv.y > 0.0 && suv.y < 1.0 && sp.z > 0.0 && sp.z < 1.0) {
            float sd = texture(uShadowMap, suv).r;
            lit = (sp.z - 0.0022 > sd) ? 0.08 : 1.0;
        }
        vec3 scatCol = mix(g.uFogColorDens.rgb, g.uSunColorExp.rgb * 1.35, 0.65);
        accum += scatCol * lit * dens * stepLen * (0.35 + phase * 1.45) * sunVis;
    }
    fragColor = vec4(clamp(accum * g.uCloudLitVol.w, 0.0, 1.8), 1.0);
}
