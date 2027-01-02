#include "LightBuffer.h"

#include <algorithm>
#include <iostream>

#include "world/ChunkHelpers.h"

LightBuffer::LightBuffer(uint32_t initialSlots, uint32_t maxSlots, int radius)
    : m_index(0), m_data(0)
{
    GLint64 maxBlockBytes = 0;
    glGetInteger64v(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &maxBlockBytes);

    m_limit    = static_cast<uint32_t>(std::min<GLint64>(maxSlots, maxBlockBytes / SLOT_BYTES));
    m_capacity = std::min(initialSlots, m_limit);
    m_data.Reallocate(static_cast<GLsizeiptr>(m_capacity) * SLOT_BYTES);

    SetRadius(radius);
}

void LightBuffer::SetRadius(int radius)
{
    m_ring.radius = radius;
    m_entries.assign(m_ring.CellCount(), NO_LIGHT);
    m_owners.assign(m_ring.CellCount(), 0);
    m_freeSlots.clear();
    m_nextSlot = 0;

    const uint32_t width = static_cast<uint32_t>(m_ring.Width());
    const GLsizeiptr entryBytes = static_cast<GLsizeiptr>(m_entries.size() * sizeof(uint32_t));
    m_index.Reallocate(static_cast<GLsizeiptr>(sizeof(uint32_t)) + entryBytes);
    m_index.Upload(0, &width, sizeof(width));
    m_index.Upload(sizeof(width), m_entries.data(), entryBytes);
}

bool LightBuffer::Set(const glm::ivec3& chunk, const LightMap& light)
{
    const uint32_t cell = m_ring.Cell(chunk);
    const uint64_t id   = ChunkCoord::ToID(chunk);

    if (light.IsUniform())
    {
        ReleaseSlot(cell);
        WriteEntry(cell, UNIFORM_BIT | light.Get(0, 0, 0).Packed());
        m_owners[cell] = id;
        return true;
    }

    uint32_t slot = m_entries[cell];
    if (!IsDense(slot) && !TakeSlot(slot))
    {
        // keep this chunk's old uniform value, but never another chunk's
        if (m_owners[cell] != id)
            WriteEntry(cell, NO_LIGHT);
        return false;
    }

    // data first, then the entry that points at it
    m_data.Upload(static_cast<GLintptr>(slot) * SLOT_BYTES, light.Data(), SLOT_BYTES);
    WriteEntry(cell, slot);
    m_owners[cell] = id;
    return true;
}

void LightBuffer::Remove(const glm::ivec3& chunk)
{
    const uint32_t cell = m_ring.Cell(chunk);
    if (m_entries[cell] == NO_LIGHT || m_owners[cell] != ChunkCoord::ToID(chunk))
        return; // nothing there, or the cell has since gone to another chunk

    ReleaseSlot(cell);
    WriteEntry(cell, NO_LIGHT);
}

bool LightBuffer::TakeSlot(uint32_t& slot)
{
    if (!m_freeSlots.empty())
    {
        slot = m_freeSlots.back();
        m_freeSlots.pop_back();
        return true;
    }
    if (m_nextSlot == m_capacity && !Grow())
        return false;

    slot = m_nextSlot++;
    return true;
}

// Doubles the data buffer, keeping what is in it.
bool LightBuffer::Grow()
{
    const uint32_t capacity = std::min(std::max(m_capacity * 2, 1u), m_limit);
    if (capacity > m_capacity)
    {
        if (m_data.Grow(static_cast<GLsizeiptr>(m_capacity) * SLOT_BYTES,
                        static_cast<GLsizeiptr>(capacity) * SLOT_BYTES))
        {
            m_capacity = capacity;
            return true;
        }
        m_limit = m_capacity; // out of GPU memory: stop asking
    }

    if (!m_reportedFull)
    {
        std::cerr << "LightBuffer: full at " << m_capacity << " slots\n";
        m_reportedFull = true;
    }
    return false;
}

void LightBuffer::ReleaseSlot(uint32_t cell)
{
    if (IsDense(m_entries[cell]))
        m_freeSlots.push_back(m_entries[cell]);
}

void LightBuffer::WriteEntry(uint32_t cell, uint32_t entry)
{
    if (m_entries[cell] == entry)
        return;
    m_entries[cell] = entry;
    m_index.Upload(static_cast<GLintptr>(cell + 1) * sizeof(uint32_t), &entry, sizeof(entry)); // +1: the width
}

void LightBuffer::BindBase(GLuint indexBinding, GLuint dataBinding)
{
    m_index.BindBase(indexBinding);
    m_data.BindBase(dataBinding);
}

void LightBuffer::Delete()
{
    m_index.Delete();
    m_data.Delete();
}
