#ifndef CHUNKSTORAGE_H
#define CHUNKSTORAGE_H

#include <memory>
#include <unordered_map>
#include "ChunkHelpers.h"
#include "Chunk.h"
#include "Light.h"

#include "ChunkMeshes.h"




enum class ChunkDirty : uint8_t
{
    Clean,
    Dirty     // voxel data changed (or a border neighbour's did); needs a remesh
};
// Order matters: everything >= Generated has voxel data available.
enum class ChunkState : uint8_t
{
    Requested,   // registered, job queued
    Generating,  // a worker is generating it
    Generated,   // voxel data ready, not meshed (also where shell chunks stay)
    Meshing,     // a worker is meshing it
    Meshed,      // mesh ready, waiting for GL upload
    Uploaded     // in the renderer; leaving radius R goes back to Generated
};
enum class SaveState : uint8_t 
{
    Clean, Changed, Saving 
};

struct ChunkEntry
{
    SaveState saveState = SaveState::Clean;
    ChunkState state   = ChunkState::Requested;
    ChunkDirty dirty   = ChunkDirty::Clean;
    uint32_t   version = 0;
    bool       onGPU   = false;   // a mesh for this chunk currently lives in the renderer
    bool       queuedForMesh = false;   // waiting in the mesh queue
    std::shared_ptr<const Chunk> chunk;
    std::shared_ptr<const LightMap> lightMap = nullptr;
    std::unique_ptr<ChunkLayerMeshes> pendingMesh;

    bool HasData() const { return state >= ChunkState::Generated && chunk != nullptr; }
};

// MAIN THREAD ONLY. Workers get coordinates or shared_ptr snapshots, never this object.
class ChunkStorage
{
    public:
        // Returns the entry and true if newly inserted, or the existing entry and false.
        std::pair<ChunkEntry*, bool> TryInsert(const glm::ivec3& coord)
        {
            auto [it, inserted] = m_chunks.try_emplace(ChunkCoord::ToID(coord));
            return { &it->second, inserted };
        }

        ChunkEntry* Find(const glm::ivec3& coord)
        {
            auto it = m_chunks.find(ChunkCoord::ToID(coord));
            return it != m_chunks.end() ? &it->second : nullptr;
        }
        const ChunkEntry* Find(const glm::ivec3& coord) const
        {
            auto it = m_chunks.find(ChunkCoord::ToID(coord));
            return it != m_chunks.end() ? &it->second : nullptr;
        }

        bool Contains(const glm::ivec3& coord) const { return Find(coord) != nullptr; }
        bool Erase(const glm::ivec3& coord)          { return m_chunks.erase(ChunkCoord::ToID(coord)) > 0; }
        size_t Size() const                          { return m_chunks.size(); }

        // True if all 26 neighbours exist and have voxel data. This is the gate for meshing:
        // light can arrive from any of them, including the diagonal ones.
        bool NeighboursReady(const glm::ivec3& coord) const
        {
            for (int dz = -1; dz <= 1; ++dz)
            for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
            {
                const ChunkEntry* e = Find(coord + glm::ivec3(dx, dy, dz));
                if (e == nullptr || !e->HasData())
                    return false;
            }
            return true;
        }

        // Calls func(coord, entry) for every chunk.
        template<typename Func>
        void ForEach(Func&& func)
        {
            for (auto& [id, entry] : m_chunks)
                func(ChunkCoord::FromID(id), entry);
        }

        // Erases every chunk where pred(coord, entry) is true; calls onErase(coord, entry) first
        // so the caller can e.g. renderer.RemoveChunk for Uploaded chunks.
        template<typename Pred, typename OnErase>
        void EraseIf(Pred&& pred, OnErase&& onErase)
        {
            for (auto it = m_chunks.begin(); it != m_chunks.end(); )
            {
                const glm::ivec3 coord = ChunkCoord::FromID(it->first);
                if (pred(coord, it->second))
                {
                    onErase(coord, it->second);
                    it = m_chunks.erase(it);
                }
                else ++it;
            }
        }

    private:
        std::unordered_map<uint64_t, ChunkEntry> m_chunks;
};

#endif