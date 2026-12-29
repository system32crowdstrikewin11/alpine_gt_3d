#version 450
precision mediump float;
precision mediump int;
layout(push_constant) uniform BlurPush {
    vec4 dirAndPad;
} pc;
layout(set = 1, binding = 0) uniform sampler2D uTex;
layout(location = 0) in highp vec2 vUv;
layout(location = 0) out vec4 fragColor;
void main() {
    const mediump float w[5] = float[](0.227027, 0.1945946, 0.1216216, 0.054054, 0.016216);
    mediump vec3 res = texture(uTex, vUv).rgb * w[0];
    for (int i = 1; i < 5; ++i) {
        vec2 off = pc.dirAndPad.xy * float(i);
        res += texture(uTex, vUv + off).rgb * w[i];
        res += texture(uTex, vUv - off).rgb * w[i];
    }
    fragColor = vec4(res, 1.0);
}
