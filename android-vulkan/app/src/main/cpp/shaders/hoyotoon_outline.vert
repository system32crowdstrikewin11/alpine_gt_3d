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

vec3 applyWalkAnim(vec3 p, float phase, float amp, float t) {
    // Subtle idle breathing
    float breath = sin(t * 2.2) * 0.004 * smoothstep(0.85, 1.35, p.y);
    p.y += breath;
    if (amp < 0.01) return p;

    float sw = sin(phase) * amp;
    float side = (p.x >= 0.0) ? 1.0 : -1.0;

    // 1) Alternating leg stride below hip (y < 0.78m)
    if (p.y < 0.78) {
        float wLeg = smoothstep(0.78, 0.56, p.y) * smoothstep(0.015, 0.06, abs(p.x));
        float ang = sw * 0.44 * side;
        float ca = cos(ang), sa = sin(ang);
        float dy = p.y - 0.78;
        float nz = p.z * ca - dy * sa;
        float ny = 0.78 + p.z * sa + dy * ca;
        // Slight foot lift on forward swing
        ny += max(0.0, sw * side) * 0.055 * smoothstep(0.45, 0.08, p.y);
        p.y = mix(p.y, ny, wLeg);
        p.z = mix(p.z, nz, wLeg);
    }

    // 2) Counter-swinging arms outside torso (|x| > 0.16, 0.68 < y < 1.32)
    if (p.y > 0.66 && p.y < 1.34 && abs(p.x) > 0.15) {
        float wArm = smoothstep(0.15, 0.24, abs(p.x)) * smoothstep(1.34, 1.18, p.y);
        float ang = -sw * 0.36 * side;
        float ca = cos(ang), sa = sin(ang);
        float dy = p.y - 1.28;
        float nz = p.z * ca - dy * sa;
        float ny = 1.28 + p.z * sa + dy * ca;
        p.y = mix(p.y, ny, wArm);
        p.z = mix(p.z, nz, wArm);
    }

    // 3) Gentle stride bounce + trailing hair/dress sway
    p.y += abs(cos(phase)) * 0.022 * amp;
    if (p.z < -0.08 && p.y > 0.55) {
        p.x += sin(phase) * 0.025 * amp * smoothstep(-0.08, -0.25, p.z);
    }
    return p;
}
void main() {
    vec3 animPos = applyWalkAnim(aPos, pc.uFlakeRough.w, pc.uEmissiveCC.w, g.uCamPosTime.w);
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
