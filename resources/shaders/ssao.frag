#version 430 core
in vec2 uv;
out float outAO;

layout(binding = 0) uniform sampler2D uDepth;
layout(std430, binding = 4) readonly buffer Kernel { vec4 kernel[]; };

uniform mat4  uViewProj;
uniform mat4  uInvViewProj;
uniform vec3  uCameraPos;
uniform float uNear, uFar;
uniform float uRadius, uBias;
uniform float uFadeStart, uFadeEnd;

const int   KERNEL_SIZE = 32;
const float RADIUS_GROWTH = 0.01;   // extra radius per block of distance

float linearDepth(float d)
{
    float z = d * 2.0 - 1.0;
    return 2.0 * uNear * uFar / (uFar + uNear - z * (uFar - uNear));
}

vec3 worldPos(vec2 c, float d)
{
    vec4 p = uInvViewProj * vec4(c * 2.0 - 1.0, d * 2.0 - 1.0, 1.0);
    return p.xyz / p.w;
}

vec3 posAt(vec2 c) { return worldPos(c, texture(uDepth, c).r); }

// Interleaved gradient noise: a smooth per-pixel value in 0..1 with no tiling pattern.
float ign(vec2 p)
{
    return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

void main()
{
    float d = texture(uDepth, uv).r;
    if (d >= 1.0) { outAO = 1.0; return; }

    float lin = linearDepth(d);
    if (lin > uFadeEnd) { outAO = 1.0; return; }

    vec2 texel = 1.0 / vec2(textureSize(uDepth, 0));
    vec3 P = worldPos(uv, d);

    // Normal from depth (unchanged)
    vec3 pl = posAt(uv - vec2(texel.x, 0.0));
    vec3 pr = posAt(uv + vec2(texel.x, 0.0));
    vec3 pd = posAt(uv - vec2(0.0, texel.y));
    vec3 pu = posAt(uv + vec2(0.0, texel.y));
    vec3 dx = (length(P - pl) < length(pr - P)) ? (P - pl) : (pr - P);
    vec3 dy = (length(P - pd) < length(pu - P)) ? (P - pd) : (pu - P);
    vec3 N  = normalize(cross(dx, dy));
    if (dot(N, uCameraPos - P) < 0.0) N = -N;

    // CHANGE 1: snap to the nearest axis only when already close to one.
    // Cleans up voxel faces but leaves skinned/curved meshes alone.
    vec3 a = abs(N);
    float m = max(a.x, max(a.y, a.z));
    if (m > 0.92)
        N = (a.x == m) ? vec3(sign(N.x), 0, 0)
          : (a.y == m) ? vec3(0, sign(N.y), 0)
                       : vec3(0, 0, sign(N.z));

    // CHANGE 2: per-pixel rotation and radius jitter from IGN instead of a 4x4 tile.
    float n1  = ign(gl_FragCoord.xy);
    float n2  = ign(gl_FragCoord.xy + vec2(47.0, 17.0));
    float ang = n1 * 6.2831853;

    vec3 up = abs(N.y) < 0.99 ? vec3(0, 1, 0) : vec3(1, 0, 0);
    vec3 t0 = normalize(cross(up, N));
    vec3 b0 = cross(N, t0);
    vec3 T  = t0 * cos(ang) + b0 * sin(ang);
    mat3 TBN = mat3(T, cross(N, T), N);

    // CHANGE 3: radius grows with distance so the effect stays visible on screen.
    float radius = uRadius * (1.0 + lin * RADIUS_GROWTH) * (0.8 + 0.4 * n2);

    float bias = uBias + lin * 0.001;
    float occ = 0.0;
    for (int i = 0; i < KERNEL_SIZE; ++i)
    {
        vec3 sp   = P + TBN * kernel[i].xyz * radius;
        vec4 clip = uViewProj * vec4(sp, 1.0);
        if (clip.w <= 0.0) continue;
        vec2 suv = clip.xy / clip.w * 0.5 + 0.5;
        if (any(lessThan(suv, vec2(0.0))) || any(greaterThan(suv, vec2(1.0)))) continue;

        float sceneLin = linearDepth(texture(uDepth, suv).r);
        // CHANGE 4: range check uses the scaled radius and the sample's own depth.
        float range = smoothstep(0.0, 1.0, radius / max(abs(clip.w - sceneLin), 1e-4));
        occ += (sceneLin <= clip.w - bias ? 1.0 : 0.0) * range;
    }

    float ao = 1.0 - occ / float(KERNEL_SIZE);
    outAO = mix(ao, 1.0, smoothstep(uFadeStart, uFadeEnd, lin));
}