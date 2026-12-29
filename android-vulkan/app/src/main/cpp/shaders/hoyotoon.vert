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
} g;

layout(push_constant) uniform DrawPush {
    mat4 uModel;
    vec4 uBaseMetal;
    vec4 uFlakeRough;
    vec4 uEmissiveCC;
    ivec4 uFlags;
} pc;

layout(location = 0) out vec3 vWPos;
layout(location = 1) out vec3 vWNorm;
layout(location = 2) out vec2 vUv;
layout(location = 3) out vec3 vCol;

void main() {
    vec4 wp = pc.uModel * vec4(aPos, 1.0);
    vWPos = wp.xyz;
    vWNorm = normalize(mat3(pc.uModel) * aNorm);
    vUv = aUv;
    vCol = aCol;
    gl_Position = g.uViewProj * wp;
}
