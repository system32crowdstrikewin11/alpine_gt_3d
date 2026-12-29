#version 450

layout(set = 1, binding = 0) uniform sampler2D uFontTex;
layout(set = 1, binding = 1) uniform sampler2D uSatMap;

layout(location = 0) in vec2 vUv;
layout(location = 1) in vec4 vColor;
layout(location = 2) in vec4 vParams; // x=mode (0 rounded rect, 1 arc gauge, 2 text glyph, 3 line/solid), y=radiusPx, z=wPx, w=hPx
layout(location = 3) in vec4 vExtra;  // rect: x=borderPx, y=borderAlpha; arc: x=thicknessNorm, y=fillFrac

layout(location = 0) out vec4 fragColor;

float sdRoundBox(vec2 p, vec2 b, float r) {
    vec2 q = abs(p) - b + r;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

void main() {
    int mode = int(vParams.x + 0.5);
    if (mode == 2) {
        float cov = texture(uFontTex, vUv).r;
        fragColor = vec4(vColor.rgb, vColor.a * cov);
        return;
    }
    if (mode == 3) {
        fragColor = vColor;
        return;
    }
    if (mode == 4) {
        // GTA 5 Style Rotating Heading-Up Satellite Radar!
        vec2 halfSz = vParams.zw * 0.5;
        vec2 p = (vUv - 0.5) * vParams.zw;
        float d = sdRoundBox(p, halfSz - 1.0, min(vParams.y, min(halfSz.x, halfSz.y) - 1.0));
        float fill = smoothstep(0.8, -0.8, d);
        if (fill < 0.01) discard;
        float bW = vExtra.x;
        float border = smoothstep(0.8, -0.5, d) * smoothstep(-bW - 0.8, -bW + 0.5, d);

        float aspect = vParams.z / max(vParams.w, 1.0);
        vec2 loc = (vUv - 0.5) * vec2(aspect, 1.0);
        // Rotate radar map so player's current forward/camera heading always points UP!
        float hd = vColor.z;
        float c = cos(hd), s = sin(hd);
        vec2 rot = vec2(loc.x * (-c) - loc.y * s, loc.x * s - loc.y * c);
        vec2 mapUv = vColor.xy + rot * vColor.w;
        vec3 sat = (mapUv.x >= 0.0 && mapUv.x <= 1.0 && mapUv.y >= 0.0 && mapUv.y <= 1.0)
                   ? texture(uSatMap, mapUv).rgb : vec3(0.06, 0.14, 0.24);
        // Subtle GTA V radar contrast + edge vignette + clean dark bezel
        sat = pow(max(sat, vec3(0.001)), vec3(0.92)) * vec3(0.92, 0.98, 1.04);
        float vig = 1.0 - smoothstep(0.32, 0.68, length(vUv - 0.5)) * 0.28;
        sat *= vig;
        vec3 col = mix(sat, vec3(0.08, 0.11, 0.16), border * 0.92);
        fragColor = vec4(col, max(fill * 0.94, border * vExtra.y));
        return;
    }
    if (mode == 1) {
        // Tachometer radial arc gauge: vUv in [-1..1]
        float r = length(vUv);
        float inner = 1.0 - vExtra.x;
        float dRing = max(r - 0.96, inner - r);
        float ang = atan(vUv.y, vUv.x); // -pi..pi (0 = right, +pi/2 = down)
        // Map 145° (bottom-left) clockwise through top (-90°) to 35° (bottom-right) = 250° sweep
        float rel = mod(ang - 2.530727 + 6.2831853, 6.2831853);
        float sweep = 4.363323; // 250 deg
        float aRing = smoothstep(0.035, -0.01, dRing);
        float inArc = step(rel, sweep * clamp(vExtra.y, 0.0, 1.0));
        float track = step(rel, sweep);
        fragColor = vec4(vColor.rgb, vColor.a * aRing * max(inArc, track * 0.0));
        return;
    }
    // mode == 0: rounded SDF panel with subtle glass border
    vec2 halfSz = vParams.zw * 0.5;
    vec2 p = (vUv - 0.5) * vParams.zw;
    float d = sdRoundBox(p, halfSz - 1.0, min(vParams.y, min(halfSz.x, halfSz.y) - 1.0));
    float fill = smoothstep(0.8, -0.8, d);
    float bW = vExtra.x;
    float border = bW > 0.1 ? (smoothstep(0.8, -0.5, d) * smoothstep(-bW - 0.8, -bW + 0.5, d)) : 0.0;
    vec3 col = mix(vColor.rgb, vec3(1.0, 1.0, 1.0), border * vExtra.y * 0.45);
    float a = max(fill * vColor.a, border * vExtra.y);
    fragColor = vec4(col, a);
}
