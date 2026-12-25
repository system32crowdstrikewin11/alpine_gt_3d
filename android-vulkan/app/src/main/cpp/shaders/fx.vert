#version 450

layout(set = 0, binding = 0, std140) uniform GlobalUBO {
    mat4 uViewProj;
} g;

layout(push_constant) uniform DrawPush {
    mat4 uModel;
    vec4 uBaseMetal;
    vec4 uFlakeRough;
    vec4 uEmissiveCC;
    ivec4 uFlags; // z = fxMode
} pc;

layout(location = 0) in vec3 aPos;
layout(location = 2) in vec2 aUv;
layout(location = 0) out vec2 vUv;

void main() {
    vUv = aUv;
    gl_Position = g.uViewProj * pc.uModel * vec4(aPos, 1.0);
}
