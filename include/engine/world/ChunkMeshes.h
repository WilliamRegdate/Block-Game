#pragma once
#include "RenderTypes.h"

#include <array>

struct ChunkMeshData
{
    std::vector<ChunkVertex> vertices;
    std::vector<uint32_t>    triangleMaterials; // one MaterialHandle per triangle
    std::vector<uint32_t>    indices;
};
using ChunkLayerMeshes = std::array<ChunkMeshData, RENDER_LAYER_COUNT>;