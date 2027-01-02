#version 430 core

in vec3 vWorldNormal;
in vec2 vUV;
in vec4 vLight;
flat in uint vMaterialID;

out vec4 FragColor;

struct MaterialDescriptor
{
    uint  albedoTexIndex;
    uint  normalTexIndex;
    uint  emissiveTexIndex;
    uint  _pad0;
    vec4  tint;
};
layout(std430, binding = 1) readonly buffer MaterialDescriptorBuffer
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
layout(std430, binding = 2) readonly buffer AtlasEntries
{
    AtlasEntry atlasEntries[];
};

layout(binding = 0) uniform sampler2DArray atlasPages;

const uint NO_TEXTURE = 0xFFFFFFFFu;

// Samples one texture out of the atlas, repeating it for UVs outside 0..1.
vec4 SampleAtlas(uint index, vec2 uv)
{
    AtlasEntry e = atlasEntries[index];
    vec3 p = vec3(e.corner + fract(uv) * e.size, float(e.layer));
    // Derivatives of the unwrapped uv: fract() jumps at tile edges and would pick the wrong mip.
    return textureGrad(atlasPages, p, dFdx(uv) * e.size, dFdy(uv) * e.size);
}

uniform vec3 uSunDir;   // unit vector pointing TOWARD the sun (same value the sky and chunks use)

// ---- light colour ----------------------------------------------------------
const vec3  kSunsetColor   = vec3(1.00, 0.42, 0.18);
const vec3  kSunNoonColor  = vec3(1.00, 0.96, 0.83);   // direct sun at midday
const vec3  kSkyFillColor  = vec3(0.85, 0.92, 1.00);   // ambient fill by day (sky blue)
const vec3  kMoonColor     = vec3(0.4, 0.5, 0.8);   // ambient at night
const float kTintStrength  = 0.86;                      // 0 = white light, 1 = full tint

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


const vec3 kMinLight = vec3(0.00);

vec3 LightCurve(vec3 x)
{
    return x / (4.0 - 3.0 * x);
}

float FaceShade(vec3 n)
{
    vec3 n2 = n * n;
    return n2.x * 0.8 + n2.y * (n.y > 0.0 ? 1.0 : 0.65) + n2.z * 0.9;
}

void main()
{
    MaterialDescriptor mat = materialDescriptors[vMaterialID];

    vec4 albedo = mat.tint;
    if (mat.albedoTexIndex != NO_TEXTURE)
        albedo *= SampleAtlas(mat.albedoTexIndex, vUV);

    float emissive = 0.0;
    if (mat.emissiveTexIndex != NO_TEXTURE)
        emissive = SampleAtlas(mat.emissiveTexIndex, vUV).r;

    vec3 normal = normalize(vWorldNormal);

    // Same day/night value as the sky and chunk shaders: 0 = night, 1 = day
    float day     = smoothstep(-0.12, 0.20, uSunDir.y);
    float ambient = mix(kAmbientNight, kAmbientDay, day);
    float diffuse = max(dot(normal, uSunDir), 0.0) * day;

    vec3 sunColor, ambientColor;
    LightColors(sunColor, ambientColor);

    // reduce sky light amount by block light
    float skyAmount = LightCurve(vec3(vLight.a)).x;
    float sunAmount = smoothstep(0.73, 1.0, vLight.a);
    vec3 skyLight = ambientColor * ambient * skyAmount
                  + sunColor * (1.0 - ambient) * diffuse * sunAmount;
    vec3 blockLight = max(LightCurve(vLight.rgb), kMinLight) * FaceShade(normal);
    vec3 light = skyLight + blockLight * (1.0 - skyLight);

    FragColor = vec4(albedo.rgb *  mix(light, vec3(1.0), emissive), albedo.a);
}
