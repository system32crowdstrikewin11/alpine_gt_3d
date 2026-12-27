#version 450

layout(location = 0) in vec2 vUv;
layout(location = 1) in vec4 vColor;
layout(location = 2) flat in float vKind;

layout(location = 0) out vec4 fragColor;

void main() {
    vec2 p = vUv * 2.0 - 1.0;
    float r2 = dot(p, p);
    if (r2 > 1.0) discard;
    float soft = exp(-r2 * 3.1) * (1.0 - r2);

    if (vKind > 1.5 && vKind < 2.5) {
        // Additive HDR metallic spark (a=0 -> pure additive under PremultAlpha ONE, ONE_MINUS_SRC_ALPHA!)
        float core = exp(-r2 * 7.5);
        vec3 col = mix(vColor.rgb, vec3(1.0, 0.96, 0.85), core * 0.75) * core * vColor.a * 4.2;
        fragColor = vec4(col, 0.0);
    } else if (vKind > 2.5 && vKind < 3.5) {
        // Additive HDR fighter jet afterburner plasma & Mach shock glow!
        float core = exp(-r2 * 4.8);
        vec3 col = mix(vColor.rgb, vec3(1.0, 0.96, 0.92), core * 0.55) * core * vColor.a * 3.4;
        fragColor = vec4(col, 0.0);
    } else if (vKind > 4.5) {
        // Additive ambient sun-motes / night fireflies
        float core = exp(-r2 * 5.2);
        fragColor = vec4(vColor.rgb * core * vColor.a * 2.2, 0.0);
    } else if (vKind > 3.5) {
        // Soft silky white wingtip contrail / vapor cone (premultiplied alpha)
        float a = clamp(soft * vColor.a * 0.92, 0.0, 0.65);
        fragColor = vec4(vColor.rgb * a, a);
    } else if (vKind > 0.5) {
        // Water spray mist & droplets (crisper bright highlight)
        float a = clamp(exp(-r2 * 4.0) * vColor.a * 1.15, 0.0, 0.82);
        fragColor = vec4(vColor.rgb * a, a);
    } else {
        // Billowy tire smoke / brake lockup / off-road dust plume (premultiplied alpha)
        float a = clamp(soft * vColor.a * 1.25, 0.0, 0.86);
        fragColor = vec4(vColor.rgb * a, a);
    }
}
