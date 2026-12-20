#version 430 core
in vec2 uv;
out vec4 outColor;

layout(binding = 0) uniform sampler2D uScene;
layout(binding = 1) uniform sampler2D uAO;
layout(binding = 2) uniform sampler2D uDepth;   // new
uniform float uStrength;
uniform float uNear, uFar;                      // new

float linearDepth(float d)
{
    float z = d * 2.0 - 1.0;
    return 2.0 * uNear * uFar / (uFar + uNear - z * (uFar - uNear));
}

void main()
{
    ivec2 p  = ivec2(gl_FragCoord.xy);
    ivec2 mx = textureSize(uAO, 0) - 1;

    float c = linearDepth(texelFetch(uDepth, p, 0).r);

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
    float ao = sum / wsum;

    vec3 col = texelFetch(uScene, p, 0).rgb;
    outColor = vec4(col * mix(1.0, ao, uStrength), 1.0);
}