#version 430 core
in vec2 uv;
out vec4 outColor;

layout(binding = 0) uniform sampler2D uSrc;

uniform int   uMode;              // 0 = prefilter + down, 1 = down, 2 = up
uniform float uThreshold, uKnee;  // used by mode 0 only

vec3 tap(float x, float y)
{
    return texture(uSrc, uv + vec2(x, y) / vec2(textureSize(uSrc, 0))).rgb;
}

// Average of 4 taps. In mode 0, very bright pixels get less weight
// so single hot pixels don't flicker (Karis average).
vec3 box(vec3 a, vec3 b, vec3 c, vec3 d)
{
    if (uMode != 0) return (a + b + c + d) * 0.25;
    vec4 w = 1.0 / (1.0 + vec4(max(a.r, max(a.g, a.b)), max(b.r, max(b.g, b.b)),
                               max(c.r, max(c.g, c.b)), max(d.r, max(d.g, d.b))));
    return (a * w.x + b * w.y + c * w.z + d * w.w) / (w.x + w.y + w.z + w.w);
}

vec3 downsample()
{
    vec3 a = tap(-2, 2),  b = tap(0, 2),  c = tap(2, 2);
    vec3 d = tap(-2, 0),  e = tap(0, 0),  f = tap(2, 0);
    vec3 g = tap(-2,-2),  h = tap(0,-2),  i = tap(2,-2);
    vec3 j = tap(-1, 1),  k = tap(1, 1);
    vec3 l = tap(-1,-1),  m = tap(1,-1);

    vec3 col = box(j, k, l, m) * 0.5
             + box(a, b, d, e) * 0.125 + box(b, c, e, f) * 0.125
             + box(d, e, g, h) * 0.125 + box(e, f, h, i) * 0.125;

    if (uMode == 0)
    {
        float br   = max(col.r, max(col.g, col.b));
        float soft = clamp(br - uThreshold + uKnee, 0.0, 2.0 * uKnee);
        soft = soft * soft / (4.0 * uKnee + 1e-4);
        col *= max(soft, br - uThreshold) / max(br, 1e-4);
    }
    return col;
}

// 3x3 tent filter. Drawn with additive blending onto the larger level.
vec3 upsample()
{
    vec3 sum = vec3(0.0);
    for (int x = -1; x <= 1; ++x)
        for (int y = -1; y <= 1; ++y)
            sum += tap(x, y) * float((2 - abs(x)) * (2 - abs(y)));
    return sum / 16.0;
}

void main()
{
    outColor = vec4(uMode == 2 ? upsample() : downsample(), 1.0);
}