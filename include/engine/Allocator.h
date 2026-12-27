#ifndef ALLOCATOR_H
#define ALLOCATOR_H

#include <memory>
#include <vector>
#include <utility>
#include "VisualInstance.h"
#include "RenderTypes.h"
#include "RenderManager.h"
#include "Animation.h"

#include "world/Chunk.h" // only for chunk size

struct RenderConfig
{
    GLsizeiptr staticVertexCapacityBytes  = 0;
    GLsizeiptr staticIndexCapacityBytes   = 0;
    GLsizeiptr skinnedVertexCapacityBytes = 0;
    GLsizeiptr skinnedIndexCapacityBytes  = 0;
    GLsizeiptr poseBufferCapacityBytes    = 0;

    // ---- chunks ----
    GLsizeiptr chunkVertexCapacityBytes = 0;
    // The chunk quad SSBO is sized from this: one uint32 per 6 indices.
    // The usable index count is rounded down to a whole number of quads.
    GLsizeiptr chunkIndexCapacityBytes  = 0;
    GLsizeiptr chunkCapacity = 0; // max live chunks (instance slots)

    uint32_t maxEntities  = 0;
    uint32_t maxMeshTypes = 0;
    uint32_t maxMaterials = 0;

    uint32_t maxAtlasEntries = 0;

    uint32_t maxAnimations = 0;
};

struct EmptySlot
{
    uint32_t start;
    uint32_t size;
};
template<typename BufferT>
struct BufferTracker
{
    BufferT buffer;
    std::vector<EmptySlot> emptySlots;

    // Forwards whatever arguments BufferT's own constructor needs.
    template<typename... Args>
    BufferTracker(Args&&... args) : buffer(std::forward<Args>(args)...) {}
};

class Allocator
{
    public:

        // entityManager is not owned. It must outlive the Allocator.
        Allocator(RenderConfig config, RenderManager* entityManager);
        // Deletes every GL buffer/texture the allocator created. Safe to call twice.
        void Shutdown();

        // Creates the atlas texture and entry table. Replaces any previous atlas.
        bool LoadAtlas(const AtlasData& atlas);
        // Gives a material the next free slot. MISSING_MATERIAL if the table is full.
        // Materials live as long as the Allocator does.
        MaterialHandle AddMaterial(const MaterialDescriptor& material);
        // Binds what a shader needs to sample materials: the descriptor table at
        // materialBinding, the atlas entries at ATLAS_ENTRY_BINDING, the pages at unit 0.
        void BindMaterials(GLuint materialBinding);
        static constexpr GLuint ATLAS_ENTRY_BINDING = 5;

        // Reserves buffer space for an entity, its mesh and animations,
        // only allocates space if they dont already exist on the GPU
        InstanceTracker Allocate(VisualInstance& entity);

        // Releases the entity's space, and its mesh's space if this was the
        // last entity using it.
        void Deallocate(VisualInstance& entity);

        // Writes data into space that Allocate already reserved.
        bool UploadInstanceData(VisualInstance& entity);
        bool UploadMeshData(Mesh& mesh);
        bool UploadAnimationData(BakedAnimationClip& clip); //uploads a single animation


        ChunkTracker AllocateChunk(RenderLayer layer, uint64_t chunkID, const glm::vec3& worldPosition);
        void         DeallocateChunk(RenderLayer layer, uint64_t chunkID);
        bool         UploadChunkMesh(RenderLayer layer, uint64_t chunkID, const glm::vec3& worldPosition,
                                    const std::vector<ChunkVertex>& vertices,
                                    const std::vector<uint32_t>& indices,
                                    const std::vector<uint32_t>& triangleMaterials);
        bool         UploadChunkInstanceData(RenderLayer layer, const glm::ivec3& chunkPosition, uint64_t chunkID);
        bool         BuildChunkInstanceData(RenderLayer layer, const glm::ivec3& chunkPosition, uint64_t chunkID,
                                            ChunkInstanceData& out, ChunkHandle& handle);
        bool         BuildChunkDrawCommand(RenderLayer layer, uint64_t chunkID, DrawIndexedIndirectCommand& out);

        // public buffer object accessors:
        VBO&          StaticVBO()               { return staticVBO.buffer; }
        EBO&          StaticEBO()               { return staticEBO.buffer; }
        SSBO&         StaticInstanceSSBO()      { return staticInstanceDataSSBO.buffer; }

        VBO&          AnimatedVBO()             { return skinnedVBO.buffer; }
        EBO&          AnimatedEBO()             { return skinnedEBO.buffer; }
        SSBO&         AnimatedInstanceSSBO()    { return skinnedInstanceDataSSBO.buffer; }

        SSBO&         BonePoseSSBO()            { return bonePoseSSBO.buffer; }
        SSBO&         AnimationDescriptorSSBO() { return animationDescriptorSSBO.buffer; }

        //chunk buffers
        VBO&          ChunkVBO()                { return chunkVBO.buffer; }
        EBO&          ChunkEBO()                { return chunkEBO.buffer; }
        SSBO&         ChunkInstanceSSBO()       { return chunkInstanceDataSSBO.buffer; }
        SSBO&         ChunkTriMaterialSSBO()    { return chunkTriMaterialSSBO.buffer; }


        bool BuildInstanceData(VisualInstance& entity, InstanceData& out, InstanceHandle& handle);

        // Writes `count` consecutive InstanceData starting at `firstSlot` in one call.
        void UploadInstanceRange(bool skinned, uint32_t firstSlot, const InstanceData* data, uint32_t count);
    private:
        RenderManager* entityManager; // not owned, declared first: constructed first

        BufferTracker<VBO> staticVBO; // stores vertices for static meshes
        BufferTracker<EBO> staticEBO; // stores indices for static meshes

        BufferTracker<SSBO> staticMeshDescriptorSSBO; // stores information on how to render all static meshes
        BufferTracker<SSBO> staticInstanceDataSSBO;   // stores information about each static render instance


        BufferTracker<VBO> skinnedVBO; // stores vertices for animated meshes
        BufferTracker<EBO> skinnedEBO; // stores indices for animated meshes

        BufferTracker<SSBO> skinnedMeshDescriptorSSBO; // stores information on how to render all animated meshes
        BufferTracker<SSBO> skinnedInstanceDataSSBO;   // stores information about each animated render instance
        BufferTracker<SSBO> bonePoseSSBO;              // stores baked skinning matrices for every registered animation

        SSBO materialDescriptorSSBO;                // one MaterialDescriptor per material
        uint32_t materialCount = 0;                 // next free material slot
        uint32_t materialCapacity = 0;
        SSBO atlasEntrySSBO;                        // where each texture sits in the atlas
        uint32_t atlasEntryCapacity = 0;
        std::unique_ptr<TextureArray> atlasPages;   // one layer per page; null until LoadAtlas

        BufferTracker<SSBO> animationDescriptorSSBO; // stores pose-buffer location + frame/duration info for every animation

        //chunk buffers - declared after the animation buffers; the constructor's init list matches this order
        BufferTracker<VBO> chunkVBO; // stores chunk vertices (4 per quad)
        BufferTracker<EBO> chunkEBO; // stores chunk indices (6 per quad, chunk-local, allocated in whole quads)
        BufferTracker<SSBO> chunkInstanceDataSSBO; // stores per chunk data
        // One uint32 per triangle. Has NO free list of its own: it mirrors chunkEBO's
        // address space, so a chunk's triangles live at indexRange.start / 3.
        BufferTracker<SSBO> chunkTriMaterialSSBO; // one MaterialHandle per triangle

        // 0,1,2, 2,1,3, 4,5,6, 6,5,7, ... Every chunk's indices are chunk-local, so a
        // chunk with N quads uses the first N*6 entries. Grown on demand by UploadChunkMesh.
        std::vector<uint32_t> chunkIndexPattern;


        // Reserves vertex, index and descriptor space for a mesh and fills `out`.
        // Takes nothing on failure.
        bool AllocateMesh(Mesh& mesh, MeshTracker& out);

        void DeallocateInstance(VisualInstance& entity); // frees the instance slot, forgets the entity
        void DeallocateMesh(MeshTracker& mesh); // frees geometry + descriptor, unregisters the mesh

        // Just the buffer-side free for a mesh's ranges, no entityManager
        // call. Shared by DeallocateMesh and by Allocate's rollback when a
        // freshly reserved MeshTracker never makes it into entityManager.
        void FreeMeshRanges(MeshTracker& mesh);

        bool MeshHasUser(MeshTracker& mesh);

        //allocates space in the pose buffer and animation descriptor buffer for the animation
        bool AllocateAnimation(const BakedAnimationClip& clip, AnimationTracker& out);

        void DeallocateAnimation(AnimationTracker& animation); // frees pose range + descriptor, unregisters the animation
        void FreeAnimationRanges(AnimationTracker& animation); // buffer-side free only, same reasoning as FreeMeshRanges
        bool AnimationHasUser(AnimationTracker& animation);

        // Frees only the chunk's mesh ranges (vertices + indices) and marks them
        // invalid in the handle. The instance slot and the tracker are untouched.
        // Used by remesh (when the size changes), by empty meshes, and by DeallocateChunk.
        void FreeChunkMeshRanges(ChunkHandle& handle);

};

#endif