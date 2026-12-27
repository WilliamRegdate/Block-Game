#include "ChunkPages.h"

#include <iostream>

ChunkPages::Page::Page(uint32_t vertexCount, uint32_t indexCount)
    // Chunk meshes are rewritten on every remesh, so they're dynamic, not static.
    : vertices(static_cast<GLsizeiptr>(vertexCount) * sizeof(ChunkVertex), GL_DYNAMIC_DRAW),
      indices(static_cast<GLsizeiptr>(indexCount) * sizeof(uint32_t), GL_DYNAMIC_DRAW),
      materials(static_cast<GLsizeiptr>(indexCount / CHUNK_INDICES_PER_TRI) * sizeof(uint32_t))
{
    SeedSlots(freeVertices, vertexCount);
    SeedSlots(freeIndices, indexCount);
}

ChunkPages::ChunkPages(const ChunkPageConfig& config)
    : m_config(config)
{
    // Whole triangles only, so every index range starts on a multiple of 3.
    m_config.indices -= m_config.indices % CHUNK_INDICES_PER_TRI;
}

bool ChunkPages::Allocate(uint32_t vertexCount, uint32_t indexCount, ChunkHandle& handle)
{
    if (vertexCount == 0 || indexCount == 0 || indexCount % CHUNK_INDICES_PER_TRI != 0)
        return false;

    // Don't create a page for something that could never fit in one.
    if (vertexCount > m_config.vertices || indexCount > m_config.indices)
    {
        std::cerr << "ChunkPages: a mesh of " << vertexCount << " vertices and " << indexCount
                  << " indices is bigger than a page\n";
        return false;
    }

    for (uint32_t page = 0; page < Count(); ++page)
        if (AllocateIn(page, vertexCount, indexCount, handle))
            return true;

    return AddPage() && AllocateIn(Count() - 1, vertexCount, indexCount, handle);
}

bool ChunkPages::AllocateIn(uint32_t page, uint32_t vertexCount, uint32_t indexCount, ChunkHandle& handle)
{
    Page& p = *m_pages[page];

    const uint32_t vertexStart = AllocRange(p.freeVertices, vertexCount);
    if (vertexStart == INVALID_RANGE)
        return false;

    const uint32_t indexStart = AllocRange(p.freeIndices, indexCount);
    if (indexStart == INVALID_RANGE)
    {
        FreeRange(p.freeVertices, vertexStart, vertexCount);
        return false;
    }

    handle.page        = page;
    handle.vertexRange = BufferRange{ vertexStart, vertexCount };
    handle.indexRange  = BufferRange{ indexStart, indexCount };
    return true;
}

bool ChunkPages::AddPage()
{
    if (Count() >= m_config.maxPages)
    {
        if (!m_reportedFull) // meshing retries every frame, so only say this once
            std::cerr << "ChunkPages: all " << m_config.maxPages << " pages are full\n";
        m_reportedFull = true;
        return false;
    }

    auto page = std::make_unique<Page>(m_config.vertices, m_config.indices);
    if (glGetError() == GL_OUT_OF_MEMORY)
    {
        std::cerr << "ChunkPages: out of GPU memory creating page " << Count() << "\n";
        page->vertices.Delete();
        page->indices.Delete();
        page->materials.Delete();
        return false;
    }

    m_pages.push_back(std::move(page));
    return true;
}

void ChunkPages::Free(ChunkHandle& handle)
{
    if (handle.HasMesh())
    {
        Page& p = *m_pages[handle.page];
        FreeRange(p.freeVertices, handle.vertexRange.start, handle.vertexRange.size);
        FreeRange(p.freeIndices, handle.indexRange.start, handle.indexRange.size);
        m_reportedFull = false;
    }

    handle.page        = 0;
    handle.vertexRange = BufferRange{};
    handle.indexRange  = BufferRange{};
}

void ChunkPages::Upload(const ChunkHandle& handle, const ChunkVertex* vertices,
                        const uint32_t* indices, const uint32_t* triangleMaterials)
{
    Page& p = *m_pages[handle.page];

    p.vertices.Upload(static_cast<GLintptr>(handle.vertexRange.start) * sizeof(ChunkVertex),
                      vertices, static_cast<GLsizeiptr>(handle.vertexRange.size) * sizeof(ChunkVertex));
    p.indices.Upload(static_cast<GLintptr>(handle.indexRange.start) * sizeof(uint32_t),
                     indices, static_cast<GLsizeiptr>(handle.indexRange.size) * sizeof(uint32_t));
    p.materials.Upload(
        static_cast<GLintptr>(handle.indexRange.start / CHUNK_INDICES_PER_TRI) * sizeof(uint32_t),
        triangleMaterials,
        static_cast<GLsizeiptr>(handle.indexRange.size / CHUNK_INDICES_PER_TRI) * sizeof(uint32_t));
}

void ChunkPages::Delete()
{
    for (auto& page : m_pages)
    {
        page->vertices.Delete();
        page->indices.Delete();
        page->materials.Delete();
    }
    m_pages.clear();
}
