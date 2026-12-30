#ifndef LIGHT_BUFFER_H
#define LIGHT_BUFFER_H

#include <cstdint>
#include <vector>
#include <glm/glm.hpp>

#include "ChunkRing.h"
#include "Light.h"
#include "RenderTypes.h"

// Chunk light on the GPU, in two buffers.
//
//   index (binding 6): uint ring width, then one uint per ring cell:
//       top bit clear  -> slot number in the data buffer
//       top bit set    -> the whole chunk has the light value in the low 16 bits
//       NO_LIGHT       -> nothing uploaded
//   data (binding 7): one slot per non-uniform chunk, 32^3 16-bit cells. Grows as needed.
//
// The lookup that reads them is in chunk.frag.
// As with meshes, all chunks with light must be within the radius of one centre.
class LightBuffer
{
    public:
        static constexpr uint32_t UNIFORM_BIT = 0x80000000u;
        static constexpr uint32_t NO_LIGHT    = 0xFFFFFFFFu; // reads as full light in the shader
        static constexpr GLsizeiptr SLOT_BYTES = LightMap::VOLUME * sizeof(Light);

        LightBuffer(uint32_t initialSlots, uint32_t maxSlots, int radius);

        // Uploads or replaces a chunk's light. False if it needed a new slot and none
        // could be made: try again after something has been removed.
        bool Set(const glm::ivec3& chunk, const LightMap& light);
        void Remove(const glm::ivec3& chunk);

        // Resizes the ring. Removes all light; the data buffer keeps its size.
        void SetRadius(int radius);

        void BindBase(GLuint indexBinding, GLuint dataBinding);
        void Delete();

        uint32_t SlotsUsed() const    { return m_nextSlot - static_cast<uint32_t>(m_freeSlots.size()); }
        uint32_t SlotCapacity() const { return m_capacity; }

    private:
        static bool IsDense(uint32_t entry) { return (entry & UNIFORM_BIT) == 0; }

        bool TakeSlot(uint32_t& slot);
        bool Grow();
        void ReleaseSlot(uint32_t cell);              // the caller writes a new entry afterwards
        void WriteEntry(uint32_t cell, uint32_t entry);

        ChunkRing m_ring;
        SSBO      m_index;
        SSBO      m_data;

        std::vector<uint32_t> m_entries;   // CPU copy of the ring
        std::vector<uint64_t> m_owners;    // chunk ID per cell, if its entry isn't NO_LIGHT
        std::vector<uint32_t> m_freeSlots; // all slots are the same size, so no fragmentation
        uint32_t m_nextSlot = 0;           // slots from here up have never been used
        uint32_t m_capacity = 0;           // slots the data buffer holds
        uint32_t m_limit = 0;              // slots it may grow to
        bool     m_reportedFull = false;
};

#endif
