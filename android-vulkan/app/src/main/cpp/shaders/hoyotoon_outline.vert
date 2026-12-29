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

void main() {
    vec4 wp = pc.uModel * vec4(aPos, 1.0);
    vec3 wn = normalize(mat3(pc.uModel) * aNorm);
    float dist = length(g.uCamPosTime.xyz - wp.xyz);
    float baseW = (pc.uFlags.x == 2) ? 0.0014 : 0.0026;
    float thick = clamp(dist * baseW, 0.0012, 0.0095) * max(pc.uBaseMetal.w, 0.5);
    wp.xyz += wn * thick;
    vUv = aUv;
    vPartId = pc.uFlags.x;
    gl_Position = g.uViewProj * wp;
}
