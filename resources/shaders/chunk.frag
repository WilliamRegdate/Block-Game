#version 460 core

in vec3 vWorldPos;
in vec3 vNormal;
in vec2 vUV;
in vec4 vLight;
flat in uint vFirstIndex;

out vec4 fragColor;

layout(std430, binding = 1) readonly buffer TriMaterials { uint triMaterial[]; };  // one material per triangle

struct MaterialDescriptor
{
    uint  albedoTexIndex;
    uint  normalTexIndex;
    uint  emissiveTexIndex;
    uint  _pad0;
    vec4  tint;
};
layout(std430, binding = 2) readonly buffer MaterialDescriptorBuffer
{
    MaterialDescriptor materialDescriptors[];
};

struct AtlasEntry
{
    vec2 corner;   // UV of the texture's top-left in its page
    vec2 size;     // UV size
    uint layer;    // page
    uint _pad;
};
layout(std430, binding = 3) readonly buffer AtlasEntries
{
    AtlasEntry atlasEntries[];
};

layout(binding = 0) uniform sampler2DArray atlasPages;

// ---- chunk light -----------------------------------------------------------
// Buffers filled by LightBuffer (see LightBuffer.h). Not used in main() yet.
layout(std430, binding = 4) readonly buffer LightIndex
{
    uint lightRingWidth;
    uint lightIndex[];   // one per ring cell
};
layout(std430, binding = 5) readonly buffer LightData { uint lightData[]; };  // two 16-bit cells per uint

//gets light at position
vec4 LightAt(ivec3 block)
{
    ivec3 chunk = block >> 5;
    int   w     = int(lightRingWidth);
    uvec3 r     = uvec3(chunk + ivec3(w * 1048576)) % uint(w);
    uint  entry = lightIndex[r.x + uint(w) * (r.y + uint(w) * r.z)];

    uint value;
    if ((entry & 0x80000000u) != 0u)
        value = entry & 0xFFFFu;                  // uniform chunk (or nothing: 0xFFFF)
    else
    {
        uvec3 local = uvec3(block & 31);
        uint  cell  = entry * 32768u + local.x + 32u * (local.y + 32u * local.z);
        uint  word  = lightData[cell >> 1u];
        value = (cell & 1u) != 0u ? word >> 16u : word & 0xFFFFu;
    }
    return vec4((uvec4(value) >> uvec4(0u, 4u, 8u, 12u)) & 15u) / 15.0;
}

const uint NO_TEXTURE = 0xFFFFFFFFu;

// Samples one texture out of the atlas, repeating it for UVs outside 0..1.
vec4 SampleAtlas(uint index, vec2 uv)
{
    AtlasEntry e = atlasEntries[index];
    vec3 p = vec3(e.corner + fract(uv) * e.size, float(e.layer));
    // Derivatives of the unwrapped uv: fract() jumps at tile edges and would pick the wrong mip.
    return textureGrad(atlasPages, p, dFdx(uv) * e.size, dFdy(uv) * e.size);
}

uniform vec3  uSunDir;      // unit vector pointing TOWARD the sun (same value the sky uses)
uniform vec3  uCameraPos;   // only needed for fog
uniform float uFogEnd;      // distance where fog is fully opaque; 0 (the default) = fog off

// Sky palette: must match sky.frag so the fog blends into the sky behind it.
const vec3 kDayZenith    = vec3(0.18, 0.40, 0.85);
const vec3 kDayHorizon   = vec3(0.68, 0.82, 0.96);
const vec3 kNightZenith  = vec3(0.005, 0.008, 0.03);
const vec3 kNightHorizon = vec3(0.04, 0.06, 0.13);
const vec3 kSunsetColor  = vec3(1.00, 0.42, 0.18);

// The sky's gradient + sunset tint in a given direction (no stars or sun disc).
// Keep in sync with sky.frag.
vec3 SkyColor(vec3 dir)
{
    float day  = smoothstep(-0.12, 0.20, uSunDir.y);
    float dusk = 1.0 - smoothstep(0.0, 0.35, abs(uSunDir.y));

    vec3 zenith  = mix(kNightZenith,  kDayZenith,  day);
    vec3 horizon = mix(kNightHorizon, kDayHorizon, day);

    float up  = clamp(dir.y, 0.0, 1.0);   // clamped: terrain meets the sky at the horizon, not below it
    vec3  sky = mix(horizon, zenith, pow(up, 0.45));

    float horizonBand = pow(1.0 - up, 5.0);
    float sunSide     = pow(max(dot(dir, uSunDir), 0.0), 3.0);
    return sky + kSunsetColor * dusk * horizonBand * (0.25 + 0.75 * sunSide);
}

// ---- light colour ----------------------------------------------------------
const vec3  kSunNoonColor  = vec3(1.00, 0.96, 0.88);   // direct sun at midday
const vec3  kSkyFillColor  = vec3(0.85, 0.92, 1.00);   // ambient fill by day (sky blue)
const vec3  kMoonColor     = vec3(0.55, 0.65, 1.00);   // ambient at night
const float kTintStrength  = 0.8;                      // 0 = white light, 1 = full tint

// Colour of the direct sun light and of the ambient fill for the current time of day.
// Both stay <= 1 per channel, so lighting can only darken the texture, never blow it out.
void LightColors(out vec3 sunColor, out vec3 ambientColor)
{
    float day  = smoothstep(-0.12, 0.20, uSunDir.y);
    float dusk = 1.0 - smoothstep(0.0, 0.35, abs(uSunDir.y));   // 1 at sunrise / sunset

    // Direct sun: warm white at noon, orange when it's low
    sunColor = mix(kSunNoonColor, kSunsetColor, dusk * 0.85);

    // Ambient: sky-blue by day, moonlight blue at night, a little warmer at dusk
    ambientColor = mix(kMoonColor, kSkyFillColor, day);
    ambientColor = mix(ambientColor, kSunsetColor, dusk * 0.3 * day);

    sunColor     = mix(vec3(1.0), sunColor,     kTintStrength);
    ambientColor = mix(vec3(1.0), ambientColor, kTintStrength);
}

const float kAmbientDay   = 0.45;   // brightness of faces turned away from the sun, by day
const float kAmbientNight = 0.15;   // ... and at night

const vec3 kMinLight = vec3(0.00);   // so unlit caves aren't pure black

// makes light fall off more naturally than a straight 0..1 ramp
vec3 LightCurve(vec3 x)
{
    return x / (4.0 - 3.0 * x);
}

// fixed shading so block-lit faces are still distinguishable
float FaceShade(vec3 n)
{
    vec3 n2 = n * n;
    return n2.x * 0.8 + n2.y * (n.y > 0.0 ? 1.0 : 0.65) + n2.z * 0.9;
}

void main()
{
    uint tri = vFirstIndex / 3u + uint(gl_PrimitiveID);
    MaterialDescriptor mat = materialDescriptors[triMaterial[tri]];

    vec3  n   = normalize(vNormal);
    float day = smoothstep(-0.12, 0.20, uSunDir.y);

    // how much sky reaches this pixel
    float skyAmount = LightCurve(vec3(vLight.a)).x;
    // direct sun only where sky light is nearly full
    float sunAmount = smoothstep(0.73, 1.0, vLight.a);

    vec3 sunColor, ambientColor;
    LightColors(sunColor, ambientColor);

    float ambient = mix(kAmbientNight, kAmbientDay, day);
    float diffuse = max(dot(n, uSunDir), 0.0) * day;

    vec3 skyLight = ambientColor * ambient * skyAmount
                  + sunColor * (1.0 - ambient) * diffuse * sunAmount;

    float shade = FaceShade(n);
    vec3 blockLight = max(LightCurve(vLight.rgb), kMinLight) * shade;

    // screen blend: combines both without going over 1
    vec3 light = skyLight + blockLight * (1.0 - skyLight);

    vec4 albedo = mat.tint;
    if (mat.albedoTexIndex != NO_TEXTURE)
        albedo *= SampleAtlas(mat.albedoTexIndex, vUV);

    float emissive = 0.0;
    if (mat.emissiveTexIndex != NO_TEXTURE)
        emissive = SampleAtlas(mat.emissiveTexIndex, vUV).r;

    fragColor = vec4(albedo.rgb * mix(light, vec3(1.0), emissive), albedo.a);
}