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

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNorm;
layout(location = 4) in vec4 aInstPosScale;
layout(location = 5) in vec4 aInstParams;
layout(location = 0) out vec3 vViewNorm;
layout(location = 1) out float vReflMask;

void main() {
    float s = aInstPosScale.w;
    float cy = cos(aInstParams.x), sy = sin(aInstParams.x);
    vec3 lp = aPos * s;
    vec3 rp = vec3(cy * lp.x + sy * lp.z, lp.y, -sy * lp.x + cy * lp.z);
    rp.x += aInstParams.z * lp.y;
    rp.z += aInstParams.w * lp.y;
    vec3 wp = rp + aInstPosScale.xyz;
    vec3 rn = normalize(vec3(cy * aNorm.x + sy * aNorm.z, aNorm.y, -sy * aNorm.x + cy * aNorm.z));
    vViewNorm = normalize(mat3(g.uView) * rn);
    vReflMask = 0.0;
    gl_Position = g.uViewProj * vec4(wp, 1.0);
}
