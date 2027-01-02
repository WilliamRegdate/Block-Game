#version 460 core

layout(location = 0) in uint normalLight;
layout(location = 1) in uint uvLight;
layout(location = 2) in uvec3 position;
layout(location = 4) in uint aInstanceIndex;

struct ChunkInstanceData
{
    vec3 position;
    uint firstIndex;
    uint indexCount;
    uint _pad;
};

layout(std430, binding = 0) readonly buffer ChunkData { ChunkInstanceData chunks[]; };

layout(std430, binding = 4) readonly buffer LightIndex
{
    uint lightRingWidth;
    uint lightIndex[];   // one per ring cell
};
layout(std430, binding = 5) readonly buffer LightData { uint lightData[]; };  // two 16-bit cells per uint

uniform mat4 viewProjection;

out vec3 vWorldPos;
out vec3 vNormal;
out vec2 vUV;
out vec4 vLight;
flat out uint vFirstIndex;


const uint OPAQUE_CELL = 0x0001u;
// reads one stored light cell
vec4 LightAt(ivec3 block)
{
    ivec3 chunk = block >> 5;
    int   w     = int(lightRingWidth);
    uvec3 r     = uvec3(chunk + ivec3(w * 1048576)) % uint(w);
    uint  entry = lightIndex[r.x + uint(w) * (r.y + uint(w) * r.z)];
    if (entry == 0xFFFFFFFFu)
        return vec4(0.0, 0.0, 0.0, 1.0);   // nothing uploaded (edge of the world): plain sky

    uint value;
    if ((entry & 0x80000000u) != 0u)
        value = entry & 0xFFFFu;
    else
    {
        uvec3 local = uvec3(block & 31);
        uint  cell  = entry * 32768u + local.x + 32u * (local.y + 32u * local.z);
        uint  word  = lightData[cell >> 1u];
        value = (cell & 1u) != 0u ? word >> 16u : word & 0xFFFFu;
    }
    return vec4((uvec4(value) >> uvec4(0u, 4u, 8u, 12u)) & 15u) / 15.0;
}

// p is chunk-local, in block units
//disregard solid blocks with
vec4 SmoothLight(ivec3 origin, vec3 p)
{
    vec3 q = p - 0.5;              // cell centres are at .5
    ivec3 base = origin + ivec3(floor(q));
    vec3 f = fract(q);

    vec4 sum = vec4(0.0);
    float total = 0.0;

    for (int i = 0; i < 8; i++)
    {
        ivec3 o = ivec3(i & 1, (i >> 1) & 1, (i >> 2) & 1);
        vec3 w = mix(1.0 - f, f, vec3(o));
        float weight = w.x * w.y * w.z;

        if (weight > 0.0)
        {
            vec4 light = LightAt(base + o);

            // 0x0001 reads back as (1, 0, 0, 0) out of 15
            if (uvec4(round(light * 15.0)) != uvec4(1u, 0u, 0u, 0u))
            {
                sum   += weight * light;
                total += weight;
            }
        }
    }

    return total > 0.0 ? sum / total : vec4(0.0);
}

void main()
{
    ChunkInstanceData chunk = chunks[aInstanceIndex];
    vFirstIndex = chunk.firstIndex;

    vec3 localPos = vec3(position) * 0.25;

    uint n = normalLight & 63u;
    ivec3 s = ivec3(n & 3u, (n >> 2u) & 3u, (n >> 4u) & 3u);
    vec3 normal = normalize(vec3(s - 3 * (s >> 1)));

    vUV = vec2(uvLight & 7u, (uvLight >> 3u) & 7u);

    ivec3 origin = ivec3(chunk.position) * 32;
    vLight = SmoothLight(origin, localPos + normal * 0.5);

    vec3 worldPos = (chunk.position * 32.0) + localPos;
    vWorldPos = worldPos;
    vNormal   = normal;

    gl_Position = viewProjection * vec4(worldPos, 1.0);
}