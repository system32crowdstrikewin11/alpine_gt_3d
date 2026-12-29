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

const float kKayThigh[16] = float[16](0.6500, 0.6500, 0.6500, 0.6500, -0.6500, -0.6500, -0.6500, -0.6500, -0.6500, 0.6500, 0.6500, 0.6500, 0.6500, 0.6500, 0.6500, 0.6500);
const float kKayKnee[16]  = float[16](-0.5519, -0.1439, 0.0532, -0.2932, -0.7577, -0.8500, -0.8500, -0.8500, 0.2220, 0.7919, 0.8500, 0.8500, 0.8500, 0.6425, 0.6757, 0.2464);
const float kKayArm[16]   = float[16](0.0000, 0.0000, 0.0000, -0.0000, 0.0000, 0.0000, -0.0000, -0.0000, -0.0000, -0.0000, -0.0000, -0.0000, 0.0000, -0.0000, 0.0000, 0.0000);
const float kKayElbow[16] = float[16](0.1400, 0.1400, 0.1400, 0.1400, 0.1400, 0.1400, 0.1400, 0.1400, 0.1400, 0.3007, 0.4370, 0.5280, 0.5600, 0.5280, 0.4370, 0.3007);
const float kKayHipY[16]  = float[16](0.0004, -0.0170, -0.0344, -0.0072, 0.0201, 0.0198, 0.0176, 0.0118, 0.0004, -0.0207, -0.0344, -0.0072, 0.0201, 0.0170, 0.0103, 0.0035);

float sampleKay(const float arr[16], float u) {
    float f = fract(u) * 16.0;
    int i0 = int(floor(f)) & 15;
    int i1 = (i0 + 1) & 15;
    return mix(arr[i0], arr[i1], fract(f));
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
