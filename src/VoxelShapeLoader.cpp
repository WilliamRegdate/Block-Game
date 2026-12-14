#include "world/VoxelShapeLoader.h"

#include <algorithm>
#include <cmath>
#include <iostream>

#include "utils/FileHelpers.h"

// The loader only reads and translates. Everything below was worked out by obj_to_shape.py:
//   "flags"    : the finished cullingFlags byte
//   "normal"   : a unit vector taken from the OBJ
//   "position" : integer grid coordinates 0..precision
//   "uv"       : floats 0..1
namespace
{
    // An axis counts as "set" once its component passes this. About sin(22.5 degrees), so each
    // normal lands on the nearest of the 26 directions the vertex format can hold
    // (a 45 degree slope becomes (1,1,0); a steeper 2:1 slope also lands there).
    constexpr float NORMAL_THRESHOLD = 0.38f;

    // 2 bits per axis: 0 -> 0, +1 -> 1, -1 -> 2. x in bits 0-1, y in bits 2-3, z in bits 4-5.
    uint8_t EncodeAxis(float v)
    {
        return v > NORMAL_THRESHOLD ? 1u : (v < -NORMAL_THRESHOLD ? 2u : 0u);
    }

    uint8_t EncodeNormal(const glm::vec3& n)
    {
        return static_cast<uint8_t>(EncodeAxis(n.x) | (EncodeAxis(n.y) << 2) | (EncodeAxis(n.z) << 4));
    }

    // The vertex stores UVs as 3-bit integers and the shader currently uses them undivided,
    // so 1 gives 0 or 1. To support partial faces, set this to Voxel::PRECISION and have the
    // shader divide the unpacked UV by the same value.
    constexpr float UV_STEPS = 1.0f;

    // Vertex tint. The mesher overwrites it with the AO shade, so this is just the default.
    constexpr uint8_t TINT = 255;

    uint8_t QuantiseUV(float v)
    {
        return static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * UV_STEPS));
    }
}

VoxelType VoxelShapeloader::LoadShape(const char* filePath)
{
    if (!fh::fileExists(filePath))
    {
        std::cerr << "Shape file not found: " << filePath << std::endl;
        return VoxelType();
    }

    json JSON = json::parse(fh::get_file_contents(filePath), nullptr, false);
    if (JSON.is_discarded() || !JSON.is_object())
    {
        std::cerr << "Shape file is not valid JSON: " << filePath << std::endl;
        return VoxelType();
    }

    try
    {
        // positions are in grid units, so a mismatch would silently scale the whole shape
        if (JSON.at("precision").get<int>() != Voxel::PRECISION)
        {
            std::cerr << filePath << ": precision " << JSON.at("precision")
                      << " does not match Voxel::PRECISION " << int(Voxel::PRECISION)
                      << ", regenerate it with obj_to_shape.py\n";
            return VoxelType();
        }

        VoxelType shape;
        for (const json& f : JSON.at("faces"))
        {
            VoxelFace face;
            face.cullingFlags = f.at("flags").get<uint8_t>();
            const json& jn = f.at("normal");
            const uint8_t normal = EncodeNormal(glm::vec3(jn.at(0).get<float>(),
                                                          jn.at(1).get<float>(),
                                                          jn.at(2).get<float>()));

            for (const json& jv : f.at("vertices"))
            {
                const json& p  = jv.at("position");
                const json& uv = jv.at("uv");

                ChunkVertex v{};
                v.position    = glm::u8vec3(p.at(0).get<uint8_t>(), p.at(1).get<uint8_t>(), p.at(2).get<uint8_t>());
                v.normalLight = normal;                       // bits 0-5 normal, light bits left at 0
                v.SetUV(QuantiseUV(uv.at(0).get<float>()), QuantiseUV(uv.at(1).get<float>()));
                v.color       = glm::u8vec3(TINT);
                face.vertices.push_back(v);
            }

            for (const json& i : f.at("indices"))
                face.indices.push_back(i.get<uint8_t>());

            shape.faces.push_back(std::move(face));
        }
        return shape;
    }
    catch (const json::exception& e)
    {
        std::cerr << filePath << ": malformed shape file (" << e.what() << ")\n";
        return VoxelType();
    }
}