#ifndef CHUNK_RING_H
#define CHUNK_RING_H

#include <cstdint>
#include <glm/glm.hpp>

#include "RenderTypes.h"

// The chunk instance buffer is a 3D ring: a chunk's slot comes straight from its
// position, so there is nothing to allocate or free. Each render layer has its own
// width x width x width block of slots.
//
// Two chunks only share a slot if they are a multiple of `width` apart on every axis.
// That can't happen while all live chunks are within `radius` of one centre.
struct ChunkRing
{
    int radius = 0;

    int      Width() const     { return 2 * radius + 1; }
    uint32_t CellCount() const   // one layer's block
    {
        const uint32_t w = static_cast<uint32_t>(Width());
        return w * w * w;
    }
    uint32_t SlotCount() const { return CellCount() * static_cast<uint32_t>(RENDER_LAYER_COUNT); }

    // A chunk's position within one width^3 block, for per-chunk data without layers.
    uint32_t Cell(const glm::ivec3& chunk) const
    {
        const int w = Width();
        // % can be negative for negative coordinates, so shift it back into range
        auto wrap = [w](int v) { return static_cast<uint32_t>(((v % w) + w) % w); };

        const uint32_t width = static_cast<uint32_t>(w);
        return wrap(chunk.x) + width * (wrap(chunk.y) + width * wrap(chunk.z));
    }

    uint32_t Slot(RenderLayer layer, const glm::ivec3& chunk) const
    {
        return Cell(chunk) + CellCount() * static_cast<uint32_t>(layer);
    }
};

#endif
