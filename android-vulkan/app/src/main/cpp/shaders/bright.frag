#version 450
layout(set = 1, binding = 0) uniform sampler2D uTex;
layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 fragColor;
void main() {
    mediump vec3 c = clamp(texture(uTex, vUv).rgb, 0.0, 24.0);
    mediump float lum = dot(c, vec3(0.2126, 0.7152, 0.0722));
    mediump float soft = smoothstep(0.76, 1.55, lum);
    fragColor = vec4(c * soft, 1.0);
}
