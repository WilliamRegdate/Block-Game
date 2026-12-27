#version 430 core
in vec2 uv;
out vec4 outColor;

layout(binding = 0) uniform sampler2D uDepth;

uniform vec2  uSunUV;        // sun position in screen space (may be off screen)
uniform vec3  uSunColor;
uniform float uIntensity;    // already includes the facing fade from the CPU
uniform float uAspect;       // width / height
uniform float uDensity;      // fraction of the distance to the sun to march, ~0.9
uniform float uDecay;        // per-step falloff, ~0.96
uniform float uSunRadius;    // glow size in screen heights, ~0.25

const int SAMPLES = 64;

float ign(vec2 p)
{
    return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

// Light source: a soft glow around the sun, visible only where there is sky.
float source(vec2 s)
{
    if (any(lessThan(s, vec2(0.0))) || any(greaterThan(s, vec2(1.0)))) return 0.0;
    if (texture(uDepth, s).r < 1.0) return 0.0;   // geometry blocks the light
    vec2 d = (s - uSunUV) * vec2(uAspect, 1.0);
    float g = clamp(1.0 - length(d) / uSunRadius, 0.0, 1.0);
    return g * g;
}

void main()
{
    vec2 stepUV = (uSunUV - uv) * (uDensity / float(SAMPLES));
    vec2 s = uv + stepUV * ign(gl_FragCoord.xy);  // jitter hides banding

    float light = 0.0, weight = 1.0, total = 0.0;
    for (int i = 0; i < SAMPLES; ++i)
    {
        light += source(s) * weight;
        total += weight;
        weight *= uDecay;
        s += stepUV;
    }
    outColor = vec4(uSunColor * (light / total) * uIntensity, 1.0);
}