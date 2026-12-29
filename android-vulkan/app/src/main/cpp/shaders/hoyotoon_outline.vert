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

const float kAnimThigh[16] = float[16](-0.1507, -0.1939, -0.1058, 0.0367, 0.1590, 0.1816, 0.2030, 0.2786, 0.4547, 0.4969, 0.3882, 0.0806, -0.2897, -0.5500, -0.5500, -0.4006);
const float kAnimKnee[16]  = float[16](-0.5441, -0.2709, -0.2423, -0.3191, -0.3666, -0.2354, -0.1051, -0.0768, -0.2389, -0.2736, 0.0426, 0.5230, 0.7200, 0.7200, 0.4945, -0.0142);
const float kAnimArm[16]   = float[16](-0.0000, -0.1607, -0.2970, -0.3880, -0.4200, -0.3880, -0.2970, -0.1607, -0.0000, 0.1607, 0.2970, 0.3880, 0.4200, 0.3880, 0.2970, 0.1607);
const float kAnimElbow[16] = float[16](0.0000, 0.1339, 0.2475, 0.3234, 0.3500, 0.3234, 0.2475, 0.1339, 0.0000, -0.1339, -0.2475, -0.3234, -0.3500, -0.3234, -0.2475, -0.1339);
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

// Apply hierarchical FK transform for canonical Bip001 bone (0..11)
vec3 evalBonePos(int b, vec3 p, float phase, float amp, float t) {
    if (amp < 0.01) {
        // Subtle idle breathing on spine/head/arms (rest pose already has arms naturally down!)
        if (b == 1 || b == 2 || b == 7 || b == 8 || b == 9 || b == 10 || b == 11) {
            p.y += sin(t * 2.2) * 0.0045;
        }
        return p;
    }
    float uL = phase / 6.2831853;
    float uR = uL + 0.5;
    float hipBob = sampleC(kAnimHipY, uL) * amp;

    // Legs: Thigh -> Calf hierarchical FK
    if (b == 3 || b == 4) {
        float th = sampleC(kAnimThigh, uL) * amp;
        vec3 hipP = vec3(-0.085, 0.86, 0.0);
        if (b == 4) {
            float kn = -max(0.0, sampleC(kAnimKnee, uL)) * amp;
            p = rotXAround(p, vec3(-0.085, 0.44, 0.0), kn);
        }
        p = rotXAround(p, hipP, th);
        p.y += hipBob;
    } else if (b == 5 || b == 6) {
        float th = sampleC(kAnimThigh, uR) * amp;
        vec3 hipP = vec3(0.085, 0.86, 0.0);
        if (b == 6) {
            float kn = -max(0.0, sampleC(kAnimKnee, uR)) * amp;
            p = rotXAround(p, vec3(0.085, 0.44, 0.0), kn);
        }
        p = rotXAround(p, hipP, th);
        p.y += hipBob;
    } else if (b == 7 || b == 8) {
        // Left Arm: Shoulder -> Forearm hierarchical FK
        float aa = sampleC(kAnimArm, uL) * amp;
        if (b == 8) {
            float el = max(0.0, sampleC(kAnimElbow, uL)) * amp;
            p = rotXAround(p, vec3(-0.145, 1.07, 0.0), el);
        }
        p = rotXAround(p, vec3(-0.145, 1.32, 0.0), aa);
        p.y += hipBob;
    } else if (b == 9 || b == 10) {
        // Right Arm: Shoulder -> Forearm hierarchical FK
        float aa = sampleC(kAnimArm, uR) * amp;
        if (b == 10) {
            float el = max(0.0, sampleC(kAnimElbow, uR)) * amp;
            p = rotXAround(p, vec3(0.145, 1.07, 0.0), el);
        }
        p = rotXAround(p, vec3(0.145, 1.32, 0.0), aa);
        p.y += hipBob;
    } else if (b == 11) {
        // Back hair / cape gentle sway
        p.y += hipBob;
        p.x += sin(phase) * 0.022 * amp * smoothstep(1.35, 0.45, p.y);
        p.z -= abs(sin(phase)) * 0.028 * amp * smoothstep(1.35, 0.45, p.y);
    } else {
        // Pelvis / Skirt (0), Spine (1), Head (2) -> clean vertical bob, ZERO leg kicking!
        p.y += hipBob;
    }
    return p;
}

vec3 applySkinnedAnim(vec3 p, vec3 colWeights, float phase, float amp, float t) {
    int b0 = clamp(int(floor(colWeights.r * 255.0 / 16.0 + 0.5)), 0, 11);
    int b1 = clamp(int(floor(colWeights.g * 255.0 / 16.0 + 0.5)), 0, 11);
    float w0 = clamp(colWeights.b, 0.0, 1.0);
    vec3 p0 = evalBonePos(b0, p, phase, amp, t);
    if (w0 >= 0.98 || b0 == b1) return p0;
    vec3 p1 = evalBonePos(b1, p, phase, amp, t);
    return mix(p1, p0, w0);
}

vec3 applyWalkAnim(vec3 p, float phase, float amp, float t) {
    float side = (p.x >= 0.0) ? 1.0 : -1.0;
    float ax = abs(p.x);
    float armMask = smoothstep(0.115, 0.195, ax) * smoothstep(1.42, 1.24, p.y) * smoothstep(0.42, 0.62, p.y);
    if (armMask > 0.001) {
        vec2 sh = vec2(side * 0.145, 1.32);
        vec2 d = p.xy - sh;
        float dropAng = -0.46 * side;
        float cd = cos(dropAng), sd = sin(dropAng);
        vec2 rDrop = vec2(d.x * cd - d.y * sd, d.x * sd + d.y * cd) + sh;
        p.xy = mix(p.xy, rDrop, armMask);
    }
    p.y += sin(t * 2.3) * 0.005 * smoothstep(0.85, 1.42, p.y);
    if (amp < 0.01) return p;

    float uL = phase / 6.2831853;
    float uSide = (side < 0.0) ? uL : (uL + 0.5);
    float thighA = sampleKay(kKayThigh, uSide) * amp;
    float kneeA  = max(0.0, sampleKay(kKayKnee, uSide)) * amp;
    float armA   = sampleKay(kKayArm, uSide) * amp;
    float elbowA = max(0.0, sampleKay(kKayElbow, uSide)) * amp;

    if (p.y < 0.82) {
        float wLeg = smoothstep(0.82, 0.58, p.y) * smoothstep(0.01, 0.045, ax);
        float ca = cos(thighA), sa = sin(thighA);
        float dy = p.y - 0.82;
        float ny = 0.82 + p.z * sa + dy * ca;
        float nz = p.z * ca - dy * sa;
        float wKnee = smoothstep(0.46, 0.24, p.y) * wLeg;
        nz -= kneeA * 0.14 * wKnee;
        ny += kneeA * 0.06 * wKnee;
        p.y = mix(p.y, ny, wLeg);
        p.z = mix(p.z, nz, wLeg);
    }
    if (armMask > 0.001) {
        float ca = cos(armA), sa = sin(armA);
        float dy = p.y - 1.32;
        float ny = 1.32 + p.z * sa + dy * ca;
        float nz = p.z * ca - dy * sa;
        float foreW = smoothstep(1.04, 0.72, p.y);
        nz += elbowA * 0.14 * foreW;
        ny += elbowA * 0.08 * foreW;
        p.y = mix(p.y, ny, armMask);
        p.z = mix(p.z, nz, armMask);
    }
    p.y += sampleKay(kKayHipY, uL) * amp;
    if (p.z < -0.05 && p.y > 0.35) {
        p.x += sin(phase) * 0.030 * amp * smoothstep(-0.05, -0.22, p.z);
    }
    return p;
}
void main() {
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
