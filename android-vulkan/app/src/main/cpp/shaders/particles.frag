#version 450

layout(location = 0) in vec2 vUv;
layout(location = 1) in vec4 vColor;
layout(location = 2) flat in float vKind;
layout(location = 3) flat in float vSeed;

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
        // Thick turbulent volumetric-style tire smoke (dark shadowed core + bright sunlit crest!)
        float ph = vSeed * 29.7;
        float w1 = sin(p.x * 3.8 + p.y * 2.9 + ph) * cos(p.y * 3.4 - p.x * 2.4 - ph * 0.7);
        float w2 = sin(p.x * 7.6 - p.y * 6.2 + ph * 1.9) * 0.5 + 0.5;
        float billow = clamp(0.55 + w1 * 0.34 + (w2 - 0.5) * 0.28, 0.0, 1.0);
        float r = sqrt(r2);
        float puff = smoothstep(1.0, 0.14, r + (0.50 - billow) * 0.44);
        float a = clamp(puff * vColor.a * 0.95, 0.0, 0.72);
        if (a < 0.005) discard;
        // Realistic light-grey sunlit tire smoke with subtle soft underside shading
        float lit = clamp((0.5 - p.y * 0.42) * 0.60 + billow * 0.45, 0.0, 1.0);
        vec3 darkBelly = vColor.rgb * vec3(0.62, 0.65, 0.70);
        vec3 litTop    = vColor.rgb * vec3(1.02, 1.01, 0.99);
        vec3 smokeCol  = mix(darkBelly, litTop, lit);
        fragColor = vec4(smokeCol * a, a);
    }
}
