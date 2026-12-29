#version 450
layout(set = 1, binding = 0) uniform sampler2D uToonTex[9];
layout(location = 0) in vec2 vUv;
layout(location = 1) flat in int vPartId;
layout(location = 0) out vec4 fragColor;

void main() {
    vec3 alb;
    if (vPartId == 0) alb = texture(uToonTex[0], vUv).rgb;
    else if (vPartId == 1) alb = texture(uToonTex[3], vUv).rgb;
    else alb = texture(uToonTex[6], vUv).rgb;
    vec3 lin = pow(max(alb, vec3(1e-6)), vec3(2.2));
    vec3 ink = lin * vec3(0.20, 0.16, 0.24) + vec3(0.012, 0.010, 0.018);
    fragColor = vec4(ink, 1.0);
}
