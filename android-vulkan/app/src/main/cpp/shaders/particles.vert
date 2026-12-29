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

struct Particle {
    vec4 posLife;  // xyz = world pos, w = age
    vec4 velMaxL;  // xyz = vel, w = maxLife
    vec4 colKind;  // rgb = color, w = kind
    vec4 szAlpha;  // x = size0, y = size1, z = baseAlpha, w = seed
};

layout(set = 1, binding = 0, std430) readonly buffer ParticleBuf { Particle p[]; } uParts;
layout(set = 1, binding = 1, std430) readonly buffer AliveIdxBuf { uint idx[]; } uAlive;

layout(location = 0) out vec2 vUv;
layout(location = 1) out vec4 vColor;
layout(location = 2) flat out float vKind;
layout(location = 3) flat out float vSeed;

const vec2 kQuad[6] = vec2[6](
    vec2(-1.0, -1.0), vec2( 1.0, -1.0), vec2( 1.0,  1.0),
    vec2(-1.0, -1.0), vec2( 1.0,  1.0), vec2(-1.0,  1.0)
);

void main() {
    uint pid = uAlive.idx[gl_InstanceIndex];
    Particle pt = uParts.p[pid];

    float ageT = clamp(pt.posLife.w / max(pt.velMaxL.w, 0.05), 0.0, 1.0);
    float kind = pt.colKind.w;
    float sz = mix(pt.szAlpha.x, pt.szAlpha.y, ageT);
    float fade = (kind > 4.5) ? 1.0 : (smoothstep(0.0, 0.08, ageT) * (1.0 - smoothstep(0.25, 1.0, ageT)));
    if (kind > 2.5 && kind < 3.5) {
        // Afterburner plasma bursts hot immediately then cools
        fade = 1.0 - smoothstep(0.10, 1.0, ageT);
    }

    vec2 corner = kQuad[gl_VertexIndex];
    vec3 camRight = vec3(g.uView[0][0], g.uView[1][0], g.uView[2][0]);
    vec3 camUp    = vec3(g.uView[0][1], g.uView[1][1], g.uView[2][1]);

    // Sparks stretch along velocity for crisp kinetic streaks!
    vec3 worldPos;
    if (kind > 1.5 && kind < 2.5 && length(pt.velMaxL.xyz) > 0.5) {
        vec3 fwd = normalize(pt.velMaxL.xyz);
        vec3 viewD = normalize(g.uCamPosTime.xyz - pt.posLife.xyz);
        vec3 side = normalize(cross(fwd, viewD) + vec3(1e-4, 0.0, 0.0));
        worldPos = pt.posLife.xyz + fwd * (corner.x * sz * 2.2) + side * (corner.y * sz * 0.42);
    } else {
        float ang = pt.szAlpha.w * 6.2831 + ageT * 0.85 * (kind < 0.5 ? 1.0 : 0.25);
        float c = cos(ang), s = sin(ang);
        vec2 rc = vec2(corner.x * c - corner.y * s, corner.x * s + corner.y * c);
        worldPos = pt.posLife.xyz + (camRight * rc.x + camUp * rc.y) * sz;
    }

    vUv = corner * 0.5 + 0.5;
    vColor = vec4(pt.colKind.rgb, clamp(pt.szAlpha.z * fade, 0.0, 1.0));
    vKind = kind;
    vSeed = pt.szAlpha.w;
    gl_Position = g.uViewProj * vec4(worldPos, 1.0);
}
