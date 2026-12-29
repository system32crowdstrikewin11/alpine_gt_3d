#version 450
precision mediump float;
precision mediump int;
layout(set = 1, binding = 0) uniform sampler2D uTex;
layout(location = 0) in highp vec2 vUv;
layout(location = 0) out vec4 fragColor;
void main() {
    mediump vec3 c = clamp(texture(uTex, vUv).rgb, 0.0, 28.0);
    mediump float maxC = max(c.r, max(c.g, c.b));
    mediump float lum = dot(c, vec3(0.2126, 0.7152, 0.0722));
    // Dual-knee emissive-aware threshold: triggers only on vivid neon/LED/headlight/nitro peaks without blowing out skies!
    mediump float energy = max(lum, maxC * 0.72);
    mediump float soft = smoothstep(1.28, 2.40, energy);
    mediump float satBoost = mix(1.0, 1.24, smoothstep(1.4, 3.6, maxC));
    // Softly compress bright billboards & flame peaks to preserve rich hue and prevent whiteout glare
    mediump vec3 bloom = c * soft * satBoost;
    bloom = bloom / (1.0 + max(maxC - 3.0, 0.0) * 0.28);
    fragColor = vec4(min(bloom, vec3(4.2)), 1.0);
}
