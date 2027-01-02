#version 430 core

layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUV;

layout(location = 3) in uint aInstanceIndex;

struct InstanceData
{
    mat4 transform;
    uint meshID;
    uint materialID;
    uint animOffset;
    uint _pad0;
};
layout(std430, binding = 0) readonly buffer InstanceDataBuffer
{
    InstanceData instanceData[];
};
layout(std430, binding = 5) readonly buffer LightIndex
{
    uint lightRingWidth;
    uint lightIndex[];   // one per ring cell
};
layout(std430, binding = 6) readonly buffer LightData { uint lightData[]; };

uniform mat4 viewProjection;

out vec3 vWorldNormal;
out vec2 vUV;
out vec4 vLight;
flat out uint vMaterialID;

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


vec4 SmoothLight(vec3 worldPos)
{
    vec3 q = worldPos - 0.5;       // cell centres are at .5
    ivec3 base = ivec3(floor(q));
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
    InstanceData instance = instanceData[aInstanceIndex];

    vec4 worldPos = instance.transform * vec4(aPosition, 1.0);
    gl_Position = viewProjection * worldPos;

    mat3 normalMatrix = transpose(inverse(mat3(instance.transform)));
    vWorldNormal = normalize(normalMatrix * aNormal);

    vUV = aUV;
    vMaterialID = instance.materialID;
    vLight = SmoothLight(worldPos.xyz);
}