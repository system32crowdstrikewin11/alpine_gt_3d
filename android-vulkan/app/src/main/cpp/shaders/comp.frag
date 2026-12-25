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
    vec4 uSunDirInt;
    vec4 uSunColorExp; // w = exposure
    vec4 uZenithCov;
    vec4 uHorizonStar;
    vec4 uGroundLamp;
    vec4 uSkyAmbBoost;
    vec4 uFogColorDens;
    vec4 uCloudLitVol;
    vec4 uCloudShadeSpd; // w = speedFx
} g;

layout(set = 1, binding = 0) uniform sampler2D uScene;
layout(set = 1, binding = 1) uniform sampler2D uBloom;

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 fragColor;

vec3 acesToneMap(vec3 x) {
    return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}

void main() {
    vec2 cen = vUv - 0.5;
    float d = length(cen);
    float sfx = g.uCloudShadeSpd.w;
    vec3 scene;
    if (sfx > 0.01) {
        vec2 ch = cen * d * 0.008 * sfx;
        scene.r = texture(uScene, vUv + ch).r;
        scene.g = texture(uScene, vUv).g;
        scene.b = texture(uScene, vUv - ch).b;
    } else {
        scene = texture(uScene, vUv).rgb;
    }
    vec3 bloom = texture(uBloom, vUv).rgb;
    vec3 hdr = (clamp(scene, 0.0, 32.0) + clamp(bloom, 0.0, 32.0) * 0.68) * g.uSunColorExp.w;
    vec3 col = acesToneMap(hdr);
    // Subtle cinematic vibrance + micro-contrast curve
    float lum = dot(col, vec3(0.2126, 0.7152, 0.0722));
    col = clamp(mix(vec3(lum), col, 1.12), 0.0, 1.0);
    col = col * col * (3.0 - 2.0 * col) * 0.22 + col * 0.78;
    // Subtle vignette + speed focus darkening
    float vig = smoothstep(0.98, 0.34, d * (0.94 + sfx * 0.35));
    col *= mix(0.82, 1.0, vig);
    // Encode sRGB manually for UNORM swapchain / PNG dump consistency
    col = pow(max(col, vec3(1e-6)), vec3(1.0 / 2.2));
    fragColor = vec4(col, 1.0);
}
