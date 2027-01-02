#version 430 core

layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUV;
layout(location = 3) in uvec4 boneIndices;
layout(location = 4) in vec4 boneWeights;
layout(location = 5) in uint aInstanceIndex;

struct InstanceData
{
    mat4 transform;
    uint meshID;
    uint materialID;
    float animTime;
    uint animationID;
};

struct AnimationDescriptor
{
    uint poseStartIndex;
    uint frameCount;
    uint boneCount;
    float duration;
};

layout(std430, binding = 0) readonly buffer InstanceDataBuffer
{
    InstanceData instanceData[];
};

layout(std430, binding = 3) readonly buffer AnimationDescriptorBuffer
{
    AnimationDescriptor animationDescriptor[];
};

layout(std430, binding = 4) readonly buffer PoseBuffer
{
    mat4 poses[];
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
    AnimationDescriptor animation = animationDescriptor[instance.animationID];

    float timePerFrame = animation.duration / float(animation.frameCount - 1);

    float framePosition = instance.animTime / timePerFrame;

    uint currentFrame = uint(framePosition);

    uint nextFrame =  min(currentFrame + 1, animation.frameCount - 1);

    float blend = fract(framePosition);

    uint currentFrameStart = animation.poseStartIndex + currentFrame * animation.boneCount;

    uint nextFrameStart = animation.poseStartIndex + nextFrame * animation.boneCount;

    mat4 currentSkinMatrix = poses[currentFrameStart + boneIndices.x] * boneWeights.x
        + poses[currentFrameStart + boneIndices.y] * boneWeights.y
        + poses[currentFrameStart + boneIndices.z] * boneWeights.z
        + poses[currentFrameStart + boneIndices.w] * boneWeights.w;

    mat4 nextSkinMatrix = poses[nextFrameStart + boneIndices.x] * boneWeights.x
    + poses[nextFrameStart + boneIndices.y] * boneWeights.y
    + poses[nextFrameStart + boneIndices.z] * boneWeights.z
    + poses[nextFrameStart + boneIndices.w] * boneWeights.w;

    mat4 skinMatrix =
    currentSkinMatrix * (1.0 - blend) +
    nextSkinMatrix * blend;

    vec4 skinnedPosition =
        skinMatrix * vec4(aPosition, 1.0);

    vec3 currentNormal =
      mat3(poses[currentFrameStart + boneIndices.x]) * aNormal * boneWeights.x
    + mat3(poses[currentFrameStart + boneIndices.y]) * aNormal * boneWeights.y
    + mat3(poses[currentFrameStart + boneIndices.z]) * aNormal * boneWeights.z
    + mat3(poses[currentFrameStart + boneIndices.w]) * aNormal * boneWeights.w;

    vec3 nextNormal =
        mat3(poses[nextFrameStart + boneIndices.x]) * aNormal * boneWeights.x
        + mat3(poses[nextFrameStart + boneIndices.y]) * aNormal * boneWeights.y
        + mat3(poses[nextFrameStart + boneIndices.z]) * aNormal * boneWeights.z
        + mat3(poses[nextFrameStart + boneIndices.w]) * aNormal * boneWeights.w;

    vec3 skinnedNormal =
        normalize(currentNormal * (1.0 - blend) + nextNormal * blend);

    vec4 worldPos =
        instance.transform * skinnedPosition;

    gl_Position =
        viewProjection * worldPos;

    mat3 normalMatrix =
        transpose(inverse(mat3(instance.transform)));

    vWorldNormal =
        normalize(normalMatrix * skinnedNormal);

    vUV = aUV;
    vMaterialID = instance.materialID;

    vLight = SmoothLight(worldPos.xyz);
}
