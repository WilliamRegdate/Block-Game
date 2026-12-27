#ifndef ATLAS_DATA_H
#define ATLAS_DATA_H

// The plain data an atlas is made of. The atlas builder produces it and the
// renderer uploads it, so neither has to include the other.

#include <cstdint>
#include <vector>
#include <glm/glm.hpp>

// Mip levels 0, 1 and 2. The gutter and alignment below are only enough for
// this many: go further and neighbouring textures start to bleed into each other.
constexpr uint32_t ATLAS_MIP_LEVELS = 3;
constexpr uint32_t ATLAS_PADDING    = 1u << (ATLAS_MIP_LEVELS - 1); // gutter in pixels
constexpr uint32_t ATLAS_MISSING    = 0;                            // entry 0 is the magenta "missing" texture

// Where one texture sits. Mirrors AtlasEntry in the shaders (std430).
struct AtlasEntry
{
    glm::vec2 corner{ 0.0f }; // UV of the top-left of the texture, gutter excluded
    glm::vec2 size{ 0.0f };   // UV size
    uint32_t  layer = 0;      // which atlas page
    uint32_t  pad   = 0;
};
static_assert(sizeof(AtlasEntry) == 24, "AtlasEntry must match the std430 layout in the shaders");

struct AtlasData
{
    uint32_t pageSize = 0;                   // pages are pageSize x pageSize
    std::vector<std::vector<uint8_t>> pages; // RGBA8
    std::vector<AtlasEntry> entries;
};

#endif
