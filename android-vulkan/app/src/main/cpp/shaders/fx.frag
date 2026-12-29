#version 450

layout(set = 0, binding = 0, std140) uniform GlobalUBO {
    mat4 uViewProj;
    mat4 uInvVP;
    mat4 uView;
    mat4 uProj;
    mat4 uInvProj;
    mat4 uLightVP;
    mat4 uReflVP;
    vec4 uCamPosTime;
} g;

layout(push_constant) uniform DrawPush {
    mat4 uModel;
    vec4 uBaseMetal; // rgba color
    vec4 uFlakeRough;
    vec4 uEmissiveCC;
    ivec4 uFlags; // z = fxMode (0 flat, 1 smoke, 2 chevron scan, 3 headlight cone, 4 HDR nitro flame, 5 water spray/bow splash)
} pc;

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 fragColor;

void main() {
    float time = g.uCamPosTime.w;
    int fxMode = pc.uFlags.z;
    vec4 col = pc.uBaseMetal;
    float a = col.a;
    if (fxMode == 1) {
        // Multi-lobe billowing volumetric-feel tyre/drift/brake/dust smoke puff
        vec2 c = (vUv - 0.5) * 2.0;
        float d = length(c);
        float w1 = sin(c.x * 3.7 + c.y * 2.9 + time * 1.4);
        float w2 = sin(c.x * 6.3 - c.y * 5.1 - time * 1.9);
        float lobe = 0.78 + 0.16 * w1 + 0.10 * w2;
        float puff = smoothstep(lobe, 0.12, d);
        float core = smoothstep(0.62, 0.0, d) * 0.35;
        float lit = mix(0.78, 1.18, clamp(0.5 - c.y * 0.5 + core * 0.5, 0.0, 1.0));
        a *= clamp(puff + core * 0.25, 0.0, 1.0);
        fragColor = vec4(col.rgb * lit * a, a);
        return;
    } else if (fxMode == 2) {
        float edge = smoothstep(0.0, 0.12, vUv.x) * smoothstep(1.0, 0.88, vUv.x);
        float scan = 0.65 + 0.35 * sin(vUv.y * 22.0 - time * 6.0);
        a *= (1.0 - smoothstep(0.0, 1.0, vUv.y) * 0.55) * edge * scan;
    } else if (fxMode == 3) {
        a *= (1.0 - vUv.y) * smoothstep(0.0, 0.35, vUv.y) * smoothstep(0.0, 0.3, 1.0 - abs(vUv.x - 0.5) * 2.0);
    } else if (fxMode == 4) {
        float along = clamp(vUv.y, 0.0, 1.0);
        float flicker = 0.82 + 0.18 * sin(time * 62.0 + along * 14.0) * sin(time * 41.0 + vUv.x * 12.0);
        float mach = pow(max(0.5 + 0.5 * cos(along * 18.8 - time * 48.0), 1e-6), 3.0) * (1.0 - along * 0.65);
        vec3 flameCol = mix(vec3(1.0, 0.98, 0.95), vec3(0.18, 0.78, 1.0), smoothstep(0.05, 0.42, along));
        flameCol = mix(flameCol, mix(vec3(1.0, 0.38, 0.16), vec3(0.72, 0.22, 1.0), smoothstep(0.72, 1.0, along)), smoothstep(0.38, 0.88, along));
        flameCol += vec3(0.85, 0.95, 1.0) * mach * 0.95;
        float fade = (1.0 - smoothstep(0.28, 1.0, along)) * smoothstep(0.0, 0.08, along + 0.04);
        float hdrPower = mix(2.5, 5.5, mach * 0.45 + (1.0 - along) * 0.55) * col.a * flicker;
        fragColor = vec4(flameCol * col.rgb * hdrPower * fade, fade * col.a);
        return;
    } else if (fxMode == 5) {
        // Crisp splashing water droplet / bow-wave plume with glistening droplets
        vec2 c = (vUv - 0.5) * 2.0;
        float d = length(c);
        float spray = smoothstep(0.96, 0.08, d);
        float glints = smoothstep(0.62, 0.96, sin(c.x * 14.0 + time * 8.0) * sin(c.y * 12.0 - time * 9.0)) * (1.0 - d * 0.5);
        float alpha = clamp((spray * 0.85 + glints * 0.45) * col.a, 0.0, 1.0);
        vec3 sc = mix(col.rgb * 0.88, vec3(0.98, 1.0, 1.04), clamp(glints * 0.7 + (1.0 - d) * 0.25, 0.0, 1.0));
        fragColor = vec4(sc * alpha, alpha);
        return;
    } else if (fxMode == 6) {
        // Diagonal falling rain streak sheet (camera-anchored parallax layers!)
        vec2 p = vec2(vUv.x * 26.0 + vUv.y * 3.8, vUv.y * 5.2 + time * 6.8);
        vec2 id = floor(p);
        vec2 f = fract(p);
        float rnd = fract(sin(dot(id, vec2(127.1, 311.7))) * 43758.5453);
        float xPos = 0.18 + 0.64 * rnd;
        float streak = smoothstep(0.08, 0.0, abs(f.x - xPos)) * smoothstep(0.0, 0.25, f.y) * smoothstep(1.0, 0.35, f.y) * step(0.32, rnd);
        float edge = smoothstep(0.0, 0.15, vUv.y) * smoothstep(1.0, 0.85, vUv.y);
        fragColor = vec4(col.rgb * streak * col.a * edge, streak * col.a * edge);
        return;
    } else if (fxMode == 7) {
        // Soft drifting winter snowfall sheet
        vec2 p = vec2(vUv.x * 14.0 + sin(time * 0.8 + vUv.y * 6.0) * 0.35, vUv.y * 9.0 + time * 1.4);
        vec2 id = floor(p);
        vec2 f = fract(p) - 0.5;
        float rnd = fract(sin(dot(id, vec2(91.7, 241.3))) * 43758.5453);
        vec2 off = (vec2(rnd, fract(rnd * 17.3)) - 0.5) * 0.62;
        float flake = smoothstep(0.18, 0.02, length(f - off)) * step(0.45, rnd);
        float edge = smoothstep(0.0, 0.12, vUv.y) * smoothstep(1.0, 0.88, vUv.y);
        fragColor = vec4(col.rgb * flake * col.a * edge, flake * col.a * edge);
        return;
    } else if (fxMode == 8) {
        // Hot orange-white metallic barrier shatter / scrape spark (HDR bloom-ready!)
        vec2 c = (vUv - 0.5) * 2.0;
        float d = length(vec2(c.x * 2.2, c.y));
        float core = exp(-d * d * 5.0);
        float streak = smoothstep(1.0, 0.0, abs(c.y)) * smoothstep(0.55, 0.0, abs(c.x));
        float intensity = (core * 3.8 + streak * 1.6) * col.a;
        vec3 sc = mix(vec3(1.0, 0.42, 0.08), vec3(1.0, 0.96, 0.78), clamp(core, 0.0, 1.0)) * col.rgb;
        fragColor = vec4(sc * intensity, clamp(intensity, 0.0, 1.0));
        return;
    } else if (fxMode == 9) {
        // Persistent dark-rubber tire skid mark ribbon (vUv.x across tire width, vUv.y = opacity)
        float edge = smoothstep(0.0, 0.22, vUv.x) * smoothstep(1.0, 0.78, vUv.x);
        float tread = 0.84 + 0.16 * cos(vUv.x * 25.1327);
        float alpha = clamp(col.a * edge * clamp(vUv.y, 0.0, 1.0) * tread, 0.0, 0.92);
        if (alpha < 0.005) discard;
        fragColor = vec4(col.rgb, alpha);
        return;
    }
    fragColor = vec4(col.rgb * a, a);
}
