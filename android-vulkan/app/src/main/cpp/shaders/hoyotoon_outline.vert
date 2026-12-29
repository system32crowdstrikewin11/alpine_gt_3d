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
    // 1) Relax static FBX A-pose arms (~32 deg out) down into a natural standing/walking stance!
    float side = (p.x >= 0.0) ? 1.0 : -1.0;
    float ax = abs(p.x);
    float armMask = smoothstep(0.115, 0.195, ax) * smoothstep(1.42, 1.24, p.y) * smoothstep(0.42, 0.62, p.y);
    if (armMask > 0.001) {
        // Rotate around shoulder pivot (x = side * 0.145, y = 1.32) inward toward body (Z-axis roll)
        vec2 sh = vec2(side * 0.145, 1.32);
        vec2 d = p.xy - sh;
        float dropAng = -0.46 * side; // lowers both A-pose arms naturally toward hips
        float cd = cos(dropAng), sd = sin(dropAng);
        vec2 rDrop = vec2(d.x * cd - d.y * sd, d.x * sd + d.y * cd) + sh;
        p.xy = mix(p.xy, rDrop, armMask);
    }

    // Subtle idle breathing
    p.y += sin(t * 2.3) * 0.005 * smoothstep(0.85, 1.42, p.y);
    if (amp < 0.01) return p;

    float sw = sin(phase) * amp;

    // 2) Full alternating leg stride below hip (y < 0.82m)
    if (p.y < 0.82) {
        float wLeg = smoothstep(0.82, 0.58, p.y) * smoothstep(0.01, 0.045, abs(p.x));
        float ang = sw * 0.62 * side;
        float ca = cos(ang), sa = sin(ang);
        float dy = p.y - 0.82;
        float nz = p.z * ca - dy * sa;
        float ny = 0.82 + p.z * sa + dy * ca;
        ny += max(0.0, sw * side) * 0.065 * smoothstep(0.42, 0.06, p.y);
        p.y = mix(p.y, ny, wLeg);
        p.z = mix(p.z, nz, wLeg);
    }

    // 3) Natural forward/back arm & hand counter-swing (with slight elbow bend on forward swing!)
    if (armMask > 0.001) {
        float ang = -sw * 0.78 * side;
        float ca = cos(ang), sa = sin(ang);
        float dy = p.y - 1.32;
        float nz = p.z * ca - dy * sa;
        float ny = 1.32 + p.z * sa + dy * ca;
        // Forearm/hand forward lift below elbow (y < 1.02)
        float foreW = smoothstep(1.04, 0.74, p.y);
        nz += max(0.0, -sw * side) * 0.08 * foreW;
        ny += max(0.0, -sw * side) * 0.05 * foreW;
        p.y = mix(p.y, ny, armMask);
        p.z = mix(p.z, nz, armMask);
    }

    // 4) Stride hip bounce + trailing hair/dress sway
    p.y += abs(cos(phase)) * 0.028 * amp;
    if (p.z < -0.05 && p.y > 0.35) {
        p.x += sin(phase) * 0.032 * amp * smoothstep(-0.05, -0.22, p.z);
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
