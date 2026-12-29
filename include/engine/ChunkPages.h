#ifndef CHUNK_PAGES_H
#define CHUNK_PAGES_H

#include <memory>
#include <vector>

#include "FreeList.h"
#include "RenderTypes.h"

// How big each page of chunk geometry is, and how many there may be.
struct ChunkPageConfig
{
    uint32_t vertices = 0; // per page
    uint32_t indices  = 0; // per page, rounded down to whole triangles
    uint32_t maxPages = 0;
};

// Storage for chunk meshes, split into pages. A page is a vertex buffer, an index
// buffer and a triangle-material buffer. A mesh lives entirely inside one page, and
// a new page is created when none of the existing ones has room. Pages are kept
// once created, so their space gets reused.
//
// One multi-draw can only read one set of buffers, so the renderer draws page by page.
class ChunkPages
{
    public:
        explicit ChunkPages(const ChunkPageConfig& config);

        // Reserves space and fills in handle.page, vertexRange and indexRange.
        // indexCount must be a multiple of 3. False (handle untouched) if the mesh is
        // bigger than a page, or everything is full and no more pages are allowed.
        bool Allocate(uint32_t vertexCount, uint32_t indexCount, ChunkHandle& handle);

        // Gives the handle's mesh space back and marks its ranges invalid.
        void Free(ChunkHandle& handle);

        // Writes a mesh into the space Allocate reserved. Sizes come from the handle.
        void Upload(const ChunkHandle& handle, const ChunkVertex* vertices,
                    const uint32_t* indices, const uint32_t* triangleMaterials);

        uint32_t Count() const { return static_cast<uint32_t>(m_pages.size()); }
        VBO&     Vertices(uint32_t page)  { return m_pages[page]->vertices; }
        EBO&     Indices(uint32_t page)   { return m_pages[page]->indices; }
        SSBO&    Materials(uint32_t page) { return m_pages[page]->materials; } // one MaterialHandle per triangle

        void Delete();

    private:
        struct Page
        {
            Page(uint32_t vertexCount, uint32_t indexCount);

            VBO  vertices;
            EBO  indices;
            // Has no free list: it mirrors the index buffer, so a mesh whose indices
            // start at i has its triangle materials at i / 3.
            SSBO materials;

            std::vector<EmptySlot> freeVertices;
            std::vector<EmptySlot> freeIndices;
        };

        bool AllocateIn(uint32_t page, uint32_t vertexCount, uint32_t indexCount, ChunkHandle& handle);
        bool AddPage();

        ChunkPageConfig m_config;
        std::vector<std::unique_ptr<Page>> m_pages; // pointers, so buffers never move
        bool m_reportedFull = false;
};

#endif
