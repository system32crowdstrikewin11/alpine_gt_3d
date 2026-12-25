#version 450
layout(set = 0, binding = 0, std140) uniform GlobalUBO {
    mat4 uViewProj;
} g;
layout(set = 1, binding = 0) uniform sampler2D uSsrTex;
layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 fragColor;
void main() {
    vec4 s = texture(uSsrTex, vUv);
    fragColor = vec4(s.rgb, clamp(s.a * 0.58, 0.0, 0.58));
}
