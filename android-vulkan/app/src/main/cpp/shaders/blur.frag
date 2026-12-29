#version 450
precision mediump float;
precision mediump int;

layout(push_constant) uniform BlurPush {
    vec4 dirAndPad; // xy = texel direction
} pc;

layout(set = 1, binding = 0) uniform sampler2D uTex;
layout(set = 1, binding = 1) uniform sampler2D uDepth;
layout(set = 1, binding = 2) uniform sampler2D uNormal;

layout(location = 0) in highp vec2 vUv;
layout(location = 0) out vec4 fragColor;

void main() {
    highp float cD = texture(uDepth, vUv).r;
    mediump vec3 cN = normalize(texture(uNormal, vUv).xyz * 2.0 - 1.0);
    mediump float sum = texture(uTex, vUv).r * 0.25;
    mediump float wSum = 0.25;
    const mediump float w[3] = float[](0.18, 0.12, 0.075);
    for (int i = 1; i <= 3; ++i) {
        for (int s = -1; s <= 1; s += 2) {
            highp vec2 uv = clamp(vUv + pc.dirAndPad.xy * float(i * s), 0.0, 1.0);
            highp float d = texture(uDepth, uv).r;
            mediump vec3 n = normalize(texture(uNormal, uv).xyz * 2.0 - 1.0);
            mediump float wt = w[i - 1] * exp(-abs(d - cD) * 120.0) * pow(max(dot(cN, n), 1e-6), 4.0);
            sum += texture(uTex, uv).r * wt;
            wSum += wt;
        }
    }
    fragColor = vec4(vec3(sum / max(wSum, 1e-4)), 1.0);
}
