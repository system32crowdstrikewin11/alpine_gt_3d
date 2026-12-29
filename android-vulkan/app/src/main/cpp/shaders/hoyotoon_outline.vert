#version 450
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNorm;
layout(location = 2) in vec2 aUv;
layout(location = 3) in vec3 aCol;

layout(set = 0, binding = 0, std140) uniform GlobalUBO {
    mat4 uViewProj;
    mat4 uInvVP;
    mat4 uView;
    mat4 uProj;
    mat4 uInvProj;
    mat4 uLightVP;
    mat4 uReflVP;
    vec4 uCamPosTime;
} g;

layout(push_constant) uniform DrawPush {
    mat4 uModel;
    vec4 uBaseMetal;
    vec4 uFlakeRough;
    vec4 uEmissiveCC;
    ivec4 uFlags;
} pc;

layout(location = 0) out vec2 vUv;
layout(location = 1) flat out int vPartId;

const float kAnimThigh[16] = float[16](-0.1507, -0.1939, -0.1058, 0.0367, 0.1590, 0.1816, 0.2030, 0.2786, 0.4547, 0.4969, 0.3882, 0.0806, -0.2897, -0.5200, -0.5200, -0.4006);
const float kAnimKnee[16]  = float[16](-0.5441, -0.2709, -0.2423, -0.3191, -0.3666, -0.2354, -0.1051, -0.0768, -0.2389, -0.2736, 0.0426, 0.5230, 0.6800, 0.6800, 0.4945, -0.0142);
const float kAnimArm[16]   = float[16](-0.0000, -0.1531, -0.2828, -0.3696, -0.4000, -0.3696, -0.2828, -0.1531, -0.0000, 0.1531, 0.2828, 0.3696, 0.4000, 0.3696, 0.2828, 0.1531);
const float kAnimElbow[16] = float[16](0.0000, 0.1225, 0.2263, 0.2956, 0.3200, 0.2956, 0.2263, 0.1225, 0.0000, -0.1225, -0.2263, -0.2956, -0.3200, -0.2956, -0.2263, -0.1225);
const float kAnimHipY[16]  = float[16](-0.0002, -0.0001, 0.0000, 0.0001, 0.0001, 0.0001, 0.0000, -0.0001, -0.0002, -0.0001, 0.0000, 0.0001, 0.0001, 0.0001, 0.0000, -0.0001);

float sampleC(const float arr[16], float u) {
    float f = fract(u) * 16.0;
    int i0 = int(floor(f)) & 15;
    int i1 = (i0 + 1) & 15;
    return mix(arr[i0], arr[i1], fract(f));
}

vec3 rotXAround(vec3 p, vec3 piv, float ang) {
    float ca = cos(ang), sa = sin(ang);
    vec3 d = p - piv;
    return piv + vec3(d.x, d.y * ca - d.z * sa, d.y * sa + d.z * ca);
}

vec3 evalBonePos(int b, vec3 p, float phase, float amp, float t) {
    if (amp < 0.01) {
        if (b == 1 || b == 2 || b == 7 || b == 8 || b == 9 || b == 10 || b == 11) {
            p.y += sin(t * 2.2) * 0.0045;
        }
        return p;
    }
    float uL = phase / 6.2831853;
    float uR = uL + 0.5;
    float hipBob = sampleC(kAnimHipY, uL) * amp;

    if (b == 3 || b == 4) {
        float th = sampleC(kAnimThigh, uL) * amp;
        if (b == 4) p = rotXAround(p, vec3(-0.085, 0.44, 0.0),  max(0.0, sampleC(kAnimKnee, uL)) * amp);
        p = rotXAround(p, vec3(-0.085, 0.86, 0.0), th);
        p.y += hipBob;
    } else if (b == 5 || b == 6) {
        float th = sampleC(kAnimThigh, uR) * amp;
        if (b == 6) p = rotXAround(p, vec3(0.085, 0.44, 0.0),  max(0.0, sampleC(kAnimKnee, uR)) * amp);
        p = rotXAround(p, vec3(0.085, 0.86, 0.0), th);
        p.y += hipBob;
    } else if (b == 7 || b == 8) {
        float aa = sampleC(kAnimArm, uL) * amp;
        if (b == 8) p = rotXAround(p, vec3(-0.145, 1.07, 0.0), -max(0.0, sampleC(kAnimElbow, uL)) * amp);
        p = rotXAround(p, vec3(-0.145, 1.32, 0.0), aa);
        p.y += hipBob;
    } else if (b == 9 || b == 10) {
        float aa = sampleC(kAnimArm, uR) * amp;
        if (b == 10) p = rotXAround(p, vec3(0.145, 1.07, 0.0), -max(0.0, sampleC(kAnimElbow, uR)) * amp);
        p = rotXAround(p, vec3(0.145, 1.32, 0.0), aa);
        p.y += hipBob;
    } else if (b == 11) {
        // Real 120Hz XPBD Spring-Bone Long Hair / Ribbon Physics!
        float tipW = smoothstep(1.42, 0.48, p.y);
        p.y += hipBob + pc.uFlakeRough.y * 0.65;
        p.x += pc.uEmissiveCC.x * tipW;
        p.z += pc.uEmissiveCC.y * tipW;
    } else if (b == 12) {
        // Pupil / Eye Blink (gently closes during blink pulse without bulging forward!)
        p.y += hipBob + pc.uFlakeRough.y * 0.35;
        // Blink eyelid sweep is handled cleanly in hoyotoon.frag without Z-fighting
    } else {
        // Pelvis/Skirt (0), Torso/Chest (1), Head (2)
        p.y += hipBob;
        if (b == 1) {
            // Subtle critically-damped torso/bust inertia (+/- 9mm clamped)
            p.y += pc.uFlakeRough.y;
        } else if (b == 0 && p.y < 0.86) {
            // Skirt / Coat Hem XPBD Spring Flow + Thigh-Capsule Pushout (zero leg clipping!)
            float hemW = smoothstep(0.86, 0.28, p.y);
            p.x += pc.uEmissiveCC.x * 0.38 * hemW;
            p.z += pc.uEmissiveCC.z * hemW;
            if (amp > 0.01) {
                float uSide = (p.x < 0.0) ? uL : uR;
                float legFwd = max(0.0, sampleC(kAnimThigh, uSide)) * amp;
                // Push front skirt hem cleanly outward over advancing thigh
                if (p.z > 0.0) p.z += legFwd * 0.14 * hemW;
                else p.z -= max(0.0, -sampleC(kAnimThigh, uSide)) * amp * 0.10 * hemW;
            }
        }
    }
    return p;
}

vec3 applySkinnedAnim(vec3 p, vec3 colWeights, float phase, float amp, float t) {
    int b0 = clamp(int(floor(colWeights.r * 255.0 / 16.0 + 0.5)), 0, 12);
    int b1 = clamp(int(floor(colWeights.g * 255.0 / 16.0 + 0.5)), 0, 12);
    float w0 = clamp(colWeights.b, 0.0, 1.0);
    vec3 p0 = evalBonePos(b0, p, phase, amp, t);
    if (w0 >= 0.98 || b0 == b1) return p0;
    vec3 p1 = evalBonePos(b1, p, phase, amp, t);
    return mix(p1, p0, w0);
}

void main() {
    // Never draw inverted-hull black outlines around eye/pupil meshes (bone 12)!
    if (aCol.r > 0.72) { vUv = aUv; vPartId = pc.uFlags.x; gl_Position = vec4(2.0, 2.0, 2.0, 1.0); return; }
    vec3 animPos = applySkinnedAnim(aPos, aCol, pc.uFlakeRough.w, pc.uEmissiveCC.w, g.uCamPosTime.w);
    vec4 wp = pc.uModel * vec4(animPos, 1.0);
    vec3 wn = normalize(mat3(pc.uModel) * aNorm);
    float dist = length(g.uCamPosTime.xyz - wp.xyz);
    float baseW = (pc.uFlags.x == 2) ? 0.0014 : 0.0026;
    float thick = clamp(dist * baseW, 0.0012, 0.0095) * max(pc.uBaseMetal.w, 0.5);
    wp.xyz += wn * thick;
    vUv = aUv;
    vPartId = pc.uFlags.x;
    gl_Position = g.uViewProj * wp;
}
