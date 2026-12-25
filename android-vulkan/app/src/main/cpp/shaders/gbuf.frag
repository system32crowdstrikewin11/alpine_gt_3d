#version 450
layout(location = 0) in vec3 vViewNorm;
layout(location = 1) in float vReflMask;
layout(location = 0) out vec4 fragColor;
void main() {
    fragColor = vec4(normalize(vViewNorm) * 0.5 + 0.5, vReflMask);
}
