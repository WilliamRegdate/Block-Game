#version 430 core
in vec2 uv;
out vec4 outColor;

layout(binding = 0) uniform sampler2D uScene;
layout(binding = 1) uniform sampler2D uAO;
layout(binding = 2) uniform sampler2D uDepth;
layout(binding = 3) uniform sampler2D uBloom;     // bloom mip 0
layout(binding = 4) uniform sampler2D uGodrays;

uniform float uAOStrength;
uniform float uNear, uFar;
uniform float uBloomStrength;
uniform bool  uTonemap;       // true only if your scene is linear HDR

float linearDepth(float d)
{
    float z = d * 2.0 - 1.0;
    return 2.0 * uNear * uFar / (uFar + uNear - z * (uFar - uNear));
}

// Depth-aware 5x5 blur of the raw SSAO.
float blurredAO(ivec2 p)
{
    ivec2 mx = textureSize(uAO, 0) - 1;
    float c  = linearDepth(texelFetch(uDepth, p, 0).r);

    float sum = 0.0, wsum = 0.0;
    for (int x = -2; x <= 2; ++x)
        for (int y = -2; y <= 2; ++y)
        {
            ivec2 q = clamp(p + ivec2(x, y), ivec2(0), mx);
            float l = linearDepth(texelFetch(uDepth, q, 0).r);
            // taps at a very different depth from the centre get almost no weight
            float w = exp(-abs(l - c) / (0.05 * c + 0.05));
            sum  += texelFetch(uAO, q, 0).r * w;
            wsum += w;
        }
    return sum / wsum;
}

vec3 aces(vec3 x)
{
    return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}

void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy);

    // AO darkens the scene; bloom and godrays add light on top.
    vec3 col = texelFetch(uScene, p, 0).rgb * mix(1.0, blurredAO(p), uAOStrength);
    
    vec3 bloom = texture(uBloom, uv).rgb * uBloomStrength;
    vec3 godrays = texture(uGodrays, uv).rgb;

    col += bloom + min(godrays, vec3(0.15));

    if (uTonemap) col = pow(aces(col), vec3(1.0 / 2.2));
    outColor = vec4(col, 1.0);
}