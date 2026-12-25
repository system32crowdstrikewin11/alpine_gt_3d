#version 450

layout(push_constant) uniform UIPush {
    vec2 invScreen; // 1/W, 1/H
    vec2 pad;
} pc;

layout(location = 0) in vec2 aPos;     // pixel coords (origin top-left)
layout(location = 1) in vec2 aUv;      // local rect [-0.5..0.5] or font atlas uv
layout(location = 2) in vec4 aColor;   // RGBA
layout(location = 3) in vec4 aParams;  // x=mode (0 rect, 1 arc, 2 text, 3 circle), y=radiusPx, z=widthPx, w=heightPx
layout(location = 4) in vec4 aExtra;   // x=borderPx or startAng, y=endAng or thickness, z=strokeR, w=strokeG

layout(location = 0) out vec2 vUv;
layout(location = 1) out vec4 vColor;
layout(location = 2) out vec4 vParams;
layout(location = 3) out vec4 vExtra;

void main() {
    vUv = aUv;
    vColor = aColor;
    vParams = aParams;
    vExtra = aExtra;
    vec2 ndc = aPos * pc.invScreen * 2.0 - 1.0;
    gl_Position = vec4(ndc, 0.0, 1.0);
}
