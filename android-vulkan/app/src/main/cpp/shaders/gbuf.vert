#version 450

layout(set = 0, binding = 0, std140) uniform GlobalUBO {
    mat4 uViewProj;
    mat4 uInvVP;
    mat4 uView;
    mat4 uProj;
    mat4 uInvProj;
    mat4 uLightVP;
    mat4 uReflVP;
} g;

layout(push_constant) uniform DrawPush {
    mat4 uModel;
    vec4 uBaseMetal;
    vec4 uFlakeRough;
    vec4 uEmissiveCC;
    ivec4 uFlags; // z = reflectivity hint via float cast in w or encoded directly in x (0 matte, 1 road/rail, 2 car/glass)
} pc;

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNorm;
layout(location = 0) out vec3 vViewNorm;
layout(location = 1) out float vReflMask;

void main() {
    mat4 mv = g.uView * pc.uModel;
    vViewNorm = normalize(mat3(mv) * aNorm);
    // Encode SSR reflectivity mask in gbuf alpha channel!
    vReflMask = clamp(pc.uEmissiveCC.w, 0.0, 1.0);
    gl_Position = g.uProj * mv * vec4(aPos, 1.0);
}
