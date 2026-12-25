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
} pc;
layout(location = 0) in vec3 aPos;
void main() {
    gl_Position = g.uLightVP * pc.uModel * vec4(aPos, 1.0);
}
