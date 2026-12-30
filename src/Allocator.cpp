#include "Allocator.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cfloat>
#include <iostream>
#include "AABB.h"
#include "world/ChunkHelpers.h"

namespace
{

    template<typename VertexT>
    AABB ComputeBounds(const std::vector<VertexT>& vertices)
    {
        glm::vec3 mn(FLT_MAX);
        glm::vec3 mx(-FLT_MAX);
        for (const VertexT& v : vertices)
        {
            mn = glm::min(mn, v.position);
            mx = glm::max(mx, v.position);
        }
        return AABB{ mn, mx };
    }

} // namespace


// ============================================================
// Construction
// ============================================================

Allocator::Allocator(RenderConfig config, RenderManager* manager)
// Members are constructed in declaration order, so this list matches
// the order in Allocator.h. Each buffer is created at its full size.
: entityManager(manager),
    staticVBO(config.staticVertexCapacityBytes),
    staticEBO(config.staticIndexCapacityBytes),
    staticMeshDescriptorSSBO(config.maxMeshTypes * sizeof(MeshDescriptor)),
    staticInstanceDataSSBO(config.maxEntities * sizeof(InstanceData)),
    skinnedVBO(config.skinnedVertexCapacityBytes),
    skinnedEBO(config.skinnedIndexCapacityBytes),
    skinnedMeshDescriptorSSBO(config.maxMeshTypes * sizeof(MeshDescriptor)),
    skinnedInstanceDataSSBO(config.maxEntities * sizeof(InstanceData)),
    bonePoseSSBO(config.poseBufferCapacityBytes),
    materialDescriptorSSBO(config.maxMaterials * sizeof(MaterialDescriptor)),
    materialCapacity(config.maxMaterials),
    atlasEntrySSBO(config.maxAtlasEntries * sizeof(AtlasEntry)),
    atlasEntryCapacity(config.maxAtlasEntries),
    animationDescriptorSSBO(config.maxAnimations * sizeof(AnimationDescriptor)),
    chunkPages(config.chunkPages),
    chunkRing{ config.chunkRadius },
    chunkInstanceSSBO(static_cast<GLsizeiptr>(chunkRing.SlotCount() * sizeof(ChunkInstanceData))),
    chunkSlotOwner(chunkRing.SlotCount()),
    chunkLight(config.initialLightSlots, config.maxLightSlots, config.chunkRadius)
{
    // Start every buffer as one big empty range.
    SeedSlots(staticVBO.emptySlots, static_cast<uint32_t>(config.staticVertexCapacityBytes / sizeof(StaticVertex)));
    SeedSlots(staticEBO.emptySlots, static_cast<uint32_t>(config.staticIndexCapacityBytes / sizeof(uint32_t)));
    SeedSlots(staticMeshDescriptorSSBO.emptySlots, config.maxMeshTypes);
    SeedSlots(staticInstanceDataSSBO.emptySlots, config.maxEntities);

    SeedSlots(skinnedVBO.emptySlots, static_cast<uint32_t>(config.skinnedVertexCapacityBytes / sizeof(SkinnedVertex)));
    SeedSlots(skinnedEBO.emptySlots, static_cast<uint32_t>(config.skinnedIndexCapacityBytes / sizeof(uint32_t)));
    SeedSlots(skinnedMeshDescriptorSSBO.emptySlots, config.maxMeshTypes);
    SeedSlots(skinnedInstanceDataSSBO.emptySlots, config.maxEntities);


    SeedSlots(bonePoseSSBO.emptySlots, static_cast<uint32_t>(config.poseBufferCapacityBytes / sizeof(glm::mat4)));

    SeedSlots(animationDescriptorSSBO.emptySlots, config.maxAnimations);

}

// ============================================================
// Allocate
// ============================================================

InstanceTracker Allocator::Allocate(VisualInstance& instance)
{
    // Value-initialised: invalid handle and null mesh/material pointers,
    // which is what the caller gets back if allocation fails.
    InstanceTracker tracker{};

    if (instance.mesh == nullptr)
        return tracker;

    Mesh& mesh = *instance.mesh;
    const bool skinned = mesh.isSkinned;

    // 1. Find the mesh, or register it if this is the first entity using it.
    MeshTracker* meshTracker = entityManager->GetMesh(mesh.ID);
    const bool meshIsNew = (meshTracker == nullptr);
    if (meshIsNew)
    {
        MeshTracker fresh;
        if (!AllocateMesh(mesh, fresh))
            return tracker; // no buffer space, can't fit the mesh

        if (!entityManager->AddMesh(mesh, fresh))
        {
            // Someone else registered this asset ID between the GetMesh
            // check above and here. Give back what AllocateMesh just
            // reserved rather than leaking it.
            FreeMeshRanges(fresh);
            return tracker;
        }

        // AddMesh only reports success/failure, not a pointer to the
        // stored copy, so fetch it now that it's actually in the map.
        meshTracker = entityManager->GetMesh(mesh.ID);
    }

    // 2. Find the animations, or register them if this is the first entity
    // using the animation. no animation is also allowed; 
    if (skinned)
    {
        std::vector<AnimationTracker*> grantedThisCall;
        std::vector<BakedAnimationClip*> clips = instance.animationPlayer.GetClips();

        auto rollbackAnimations = [&]()
        {
            for (AnimationTracker* granted : grantedThisCall)
            {
                granted->users--;
                if (granted->users == 0)
                    DeallocateAnimation(*granted);   // assumed name, mirrors DeallocateMesh/DeallocateMaterial -
                                                    // adjust if Allocator.h declares it differently
            }
        };

        for (BakedAnimationClip* clip : clips)
        {
            AnimationTracker* animationTracker = entityManager->GetAnimation(clip->ID);
            const bool animationIsNew = (animationTracker == nullptr);

            if (animationIsNew)
            {
                AnimationTracker fresh;

                if (!AllocateAnimation(*clip, fresh))
                {
                    rollbackAnimations();
                    if (meshIsNew)
                        DeallocateMesh(*meshTracker);
                    return tracker;
                }

                if (!entityManager->AddAnimation(*clip, fresh))
                {
                    FreeAnimationRanges(fresh);
                    rollbackAnimations();
                    if (meshIsNew)
                        DeallocateMesh(*meshTracker);
                    return tracker;
                }

                animationTracker = entityManager->GetAnimation(clip->ID);
            }

            animationTracker->users++;
            grantedThisCall.push_back(animationTracker);
        }
    }

    // 3. One slot in the instance buffer for this entity.
    BufferTracker<SSBO>& instances = skinned ? skinnedInstanceDataSSBO : staticInstanceDataSSBO;

    // Gives back the animation users taken above, if the instance can't be added.
    auto releaseAnimations = [&]()
    {
        if (!skinned)
            return;
        for (BakedAnimationClip* clip : instance.animationPlayer.GetClips())
        {
            AnimationTracker* animationTracker = entityManager->GetAnimation(clip->ID);
            animationTracker->users--;
            if (!AnimationHasUser(*animationTracker))
                DeallocateAnimation(*animationTracker);
        }
    };

    const uint32_t slot = AllocRange(instances.emptySlots, 1);
    if (slot == INVALID_RANGE)
    {
        // Don't leave a mesh or animation registered that nothing ended up using.
        if (meshIsNew)
            DeallocateMesh(*meshTracker);
        releaseAnimations();
        return tracker;
    }

    tracker.handle.isSkinned     = skinned;
    tracker.handle.instanceRange = BufferRange{ slot, 1 };
    tracker.meshTracker          = meshTracker;

    meshTracker->users++;

    if (!entityManager->AddInstance(instance, tracker))
    {
        // This exact Entity was already registered. Undo the slot and the
        // user-count bumps so state stays consistent with what's actually
        // stored in entityManager.
        meshTracker->users--;
        FreeRange(instances.emptySlots, slot, 1);
        if (meshIsNew && !MeshHasUser(*meshTracker))
            DeallocateMesh(*meshTracker);
        releaseAnimations();

        return InstanceTracker{};
    }

    return tracker;
}

// Reserves vertex, index and descriptor space for one mesh.
// Either everything is reserved and `out` is filled, or nothing is taken.
bool Allocator::AllocateMesh(Mesh& mesh, MeshTracker& out)
{
    const bool skinned = mesh.isSkinned;

    BufferTracker<VBO>&  vbo         = skinned ? skinnedVBO : staticVBO;
    BufferTracker<EBO>&  ebo         = skinned ? skinnedEBO : staticEBO;
    BufferTracker<SSBO>& descriptors = skinned ? skinnedMeshDescriptorSSBO : staticMeshDescriptorSSBO;

    // Vertices live in the derived class, so the cast depends on the flag.
    const uint32_t vertexCount = skinned
        ? static_cast<uint32_t>(static_cast<SkinnedMesh&>(mesh).vertices.size())
        : static_cast<uint32_t>(static_cast<StaticMesh&>(mesh).vertices.size());
    const uint32_t indexCount = static_cast<uint32_t>(mesh.indices.size());

    // A zero-sized range would be "successfully" allocated and then never freed.
    if (vertexCount == 0 || indexCount == 0)
        return false;

    const uint32_t vertexStart = AllocRange(vbo.emptySlots, vertexCount);
    if (vertexStart == INVALID_RANGE)
        return false;

    const uint32_t indexStart = AllocRange(ebo.emptySlots, indexCount);
    if (indexStart == INVALID_RANGE)
    {
        FreeRange(vbo.emptySlots, vertexStart, vertexCount);
        return false;
    }

    const uint32_t descriptorSlot = AllocRange(descriptors.emptySlots, 1);
    if (descriptorSlot == INVALID_RANGE)
    {
        FreeRange(vbo.emptySlots, vertexStart, vertexCount);
        FreeRange(ebo.emptySlots, indexStart, indexCount);
        return false;
    }

    out.handle.isSkinned      = skinned;
    out.handle.vertexRange     = BufferRange{ vertexStart, vertexCount };
    out.handle.indexRange      = BufferRange{ indexStart,  indexCount };
    out.handle.descriptorRange = BufferRange{ descriptorSlot, 1 };
    out.assetID = mesh.ID;
    out.users   = 0;

    return true;
}

bool Allocator::AllocateAnimation(const BakedAnimationClip& clip, AnimationTracker& out)
{
    if (clip.boneCount == 0 || clip.frameCount == 0)
        return false;
    if (clip.poses.size() != static_cast<size_t>(clip.frameCount) * clip.boneCount)
        return false; // boneCount doesn't match what this clip was actually baked against

    const uint32_t poseCount = clip.frameCount * clip.boneCount;

    const uint32_t poseStart = AllocRange(bonePoseSSBO.emptySlots, poseCount);
    if (poseStart == INVALID_RANGE)
        return false;

    const uint32_t descriptorSlot = AllocRange(animationDescriptorSSBO.emptySlots, 1);
    if (descriptorSlot == INVALID_RANGE)
    {
        FreeRange(bonePoseSSBO.emptySlots, poseStart, poseCount);
        return false;
    }

    out.handle.poseRange       = BufferRange{ poseStart, poseCount };
    out.handle.descriptorRange = BufferRange{ descriptorSlot, 1 };
    out.assetID = clip.ID;
    out.users   = 0;

    return true;
}

// ============================================================
// Deallocate
// ============================================================

void Allocator::Deallocate(VisualInstance& instance)
{
    InstanceTracker* tracker = entityManager->GetInstance(instance);
    if (tracker == nullptr || !tracker->handle.IsValid())
        return;

    // Captured before DeallocateInstance erases the map entry `tracker` points into.
    MeshTracker* mesh = tracker->meshTracker;

    DeallocateInstance(instance);

    if (mesh != nullptr)
    {
        mesh->users--;

        // Mesh goes last: it removes the MeshTracker that `mesh` refers to.
        if (!MeshHasUser(*mesh))
            DeallocateMesh(*mesh);
    }

    //removes users or deallocates for each animation used
    AnimationTracker* animationTracker;
    std::vector<BakedAnimationClip*> clips = instance.animationPlayer.GetClips();
    for (BakedAnimationClip* clip : clips)
    {
        animationTracker = entityManager->GetAnimation(clip->ID);
        animationTracker->users--;
        if(!AnimationHasUser(*animationTracker))
        {
            DeallocateAnimation(*animationTracker);
        }
    }
}

// Frees the entity's instance slot and forgets the entity.
// Does not touch the mesh - Deallocate decides that.
void Allocator::DeallocateInstance(VisualInstance& instance)
{
    InstanceTracker* tracker = entityManager->GetInstance(instance);
    if (tracker == nullptr)
        return;

    BufferTracker<SSBO>& instances = tracker->handle.isSkinned ? skinnedInstanceDataSSBO : staticInstanceDataSSBO;
    FreeRange(instances.emptySlots, tracker->handle.instanceRange.start, tracker->handle.instanceRange.size);

    entityManager->RemoveInstance(instance);
}

// Frees the mesh's geometry and descriptor slot and unregisters it.
// `mesh` must not be used after this call.
void Allocator::DeallocateMesh(MeshTracker& mesh)
{
    FreeMeshRanges(mesh);
    entityManager->RemoveMesh(mesh.assetID); // erases the MeshTracker, `mesh` dangles after this
}

// Just the buffer-side free for a mesh's ranges - no entityManager call.
// Shared by DeallocateMesh and by Allocate's rollback path, where a
// freshly reserved MeshTracker never made it into entityManager at all.
void Allocator::FreeMeshRanges(MeshTracker& mesh)
{
    const bool skinned = mesh.handle.isSkinned;

    BufferTracker<VBO>&  vbo         = skinned ? skinnedVBO : staticVBO;
    BufferTracker<EBO>&  ebo         = skinned ? skinnedEBO : staticEBO;
    BufferTracker<SSBO>& descriptors = skinned ? skinnedMeshDescriptorSSBO : staticMeshDescriptorSSBO;

    FreeRange(vbo.emptySlots, mesh.handle.vertexRange.start, mesh.handle.vertexRange.size);
    FreeRange(ebo.emptySlots, mesh.handle.indexRange.start,  mesh.handle.indexRange.size);
    FreeRange(descriptors.emptySlots, mesh.handle.descriptorRange.start, mesh.handle.descriptorRange.size);
}

// Frees the animation's pose range and descriptor slot and unregisters it.
// `animation` must not be used after this call. Mirrors DeallocateMesh.
void Allocator::DeallocateAnimation(AnimationTracker& animation)
{
    FreeAnimationRanges(animation);
    entityManager->RemoveAnimation(animation.assetID);
}

// Just the buffer-side free for an animation's ranges - no entityManager
// call. Same reasoning as FreeMeshRanges.
void Allocator::FreeAnimationRanges(AnimationTracker& animation)
{
    FreeRange(bonePoseSSBO.emptySlots, animation.handle.poseRange.start, animation.handle.poseRange.size);
    FreeRange(animationDescriptorSSBO.emptySlots, animation.handle.descriptorRange.start, animation.handle.descriptorRange.size);
}

bool Allocator::UploadMeshData(Mesh& mesh)
{
    MeshTracker* tracker = entityManager->GetMesh(mesh.ID);
    if (tracker == nullptr || !tracker->handle.IsValid())
        return false;

    const MeshHandle& h = tracker->handle;
    const bool skinned = h.isSkinned;

    BufferTracker<VBO>&  vbo         = skinned ? skinnedVBO : staticVBO;
    BufferTracker<EBO>&  ebo         = skinned ? skinnedEBO : staticEBO;
    BufferTracker<SSBO>& descriptors = skinned ? skinnedMeshDescriptorSSBO : staticMeshDescriptorSSBO;

    // The reserved ranges were sized from the mesh at Allocate time. If the
    // mesh has changed size since, writing would spill into a neighbour's range.
    if (mesh.indices.size() != h.indexRange.size)
        return false;

    MeshDescriptor descriptor;
    descriptor.firstIndex = h.indexRange.start;
    descriptor.indexCount = h.indexRange.size;
    descriptor.baseVertex = static_cast<int32_t>(h.vertexRange.start);
    descriptor.materialID = 0; // meshes don't know their material; InstanceData supplies it
    descriptor.skeletonID = 0; // TODO: no skeleton registry yet - SkinnedMesh::skeleton isn't tracked
                                // by ID anywhere, only the one animation currently playing is (via
                                // InstanceData.animationID, set in BuildInstanceData below)
    descriptor.isAnimated = skinned ? 1u : 0u;
    if (skinned)
    {
        SkinnedMesh& m = static_cast<SkinnedMesh&>(mesh);
        if (m.vertices.size() != h.vertexRange.size)
            return false;

        vbo.buffer.Upload(static_cast<GLintptr>(h.vertexRange.start) * sizeof(SkinnedVertex),
                          m.vertices.data(),
                          static_cast<GLsizeiptr>(m.vertices.size() * sizeof(SkinnedVertex)));
                          
        AABB aabb = ComputeBounds(m.vertices);
        descriptor.boundsMin = aabb.min;
        descriptor.boundsMax = aabb.max;
    }
    else
    {
        StaticMesh& m = static_cast<StaticMesh&>(mesh);
        if (m.vertices.size() != h.vertexRange.size)
            return false;

        vbo.buffer.Upload(static_cast<GLintptr>(h.vertexRange.start) * sizeof(StaticVertex),
                          m.vertices.data(),
                          static_cast<GLsizeiptr>(m.vertices.size() * sizeof(StaticVertex)));
        AABB aabb = ComputeBounds(m.vertices);
        descriptor.boundsMin = aabb.min;
        descriptor.boundsMax = aabb.max;
    }

    // Indices stay relative to the mesh's own vertices. baseVertex in the
    // descriptor shifts them to the mesh's place in the shared VBO at draw time.
    ebo.buffer.Upload(static_cast<GLintptr>(h.indexRange.start) * sizeof(uint32_t),
                      mesh.indices.data(),
                      static_cast<GLsizeiptr>(mesh.indices.size() * sizeof(uint32_t)));

    descriptors.buffer.Upload(static_cast<GLintptr>(h.descriptorRange.start) * sizeof(MeshDescriptor),
                              &descriptor, sizeof(MeshDescriptor));
    return true;
}

// Uploads clip's baked poses into bonePoseSSBO and an AnimationDescriptor
// into animationDescriptorSSBO, at whatever ranges AllocateAnimation
// already reserved (tracker.handle). Mirrors UploadMeshData's shape.
bool Allocator::UploadAnimationData(BakedAnimationClip& clip)
{
    AnimationTracker* tracker = entityManager->GetAnimation(clip.ID);

    if (tracker == nullptr || !tracker->handle.IsValid())
        return false;

    // Same guard as UploadMeshData: the reserved range was sized from the
    // clip at AllocateAnimation time - if it's changed size since, writing
    // would spill into a neighbour's range.
    if (clip.poses.size() != tracker->handle.poseRange.size)
        return false;

    bonePoseSSBO.buffer.Upload(
        static_cast<GLintptr>(tracker->handle.poseRange.start) * sizeof(glm::mat4),
        clip.poses.data(),
        static_cast<GLsizeiptr>(clip.poses.size() * sizeof(glm::mat4)));

    const uint32_t boneCount = tracker->handle.poseRange.size / clip.frameCount;

    AnimationDescriptor descriptor;
    descriptor.poseStartIndex = tracker->handle.poseRange.start;
    descriptor.frameCount     = clip.frameCount;
    descriptor.boneCount      = boneCount;
    descriptor.duration       = clip.duration;

    animationDescriptorSSBO.buffer.Upload(
        static_cast<GLintptr>(tracker->handle.descriptorRange.start) * sizeof(AnimationDescriptor),
        &descriptor, sizeof(AnimationDescriptor));

    return true;
}

bool Allocator::BuildInstanceData(VisualInstance& instance, InstanceData& out, InstanceHandle& handle)
{
    InstanceTracker* tracker = entityManager->GetInstance(instance);
    if (tracker == nullptr || !tracker->handle.IsValid() || tracker->meshTracker == nullptr)
        return false;

    handle = tracker->handle;

    out.transform  = instance.transform->GetMatrix();
    out.meshID     = tracker->meshTracker->handle.descriptorRange.start;
    out.materialID = instance.material;

    out.animTime  = 0;
    out.animIndex = 0;

    if (handle.isSkinned)
    {
        BakedAnimationClip* current = instance.animationPlayer.GetCurrentClip();
        if (current != nullptr)
        {
            AnimationTracker* animTracker = entityManager->GetAnimation(current->ID);
            if (animTracker != nullptr && animTracker->handle.IsValid() && current->frameCount > 0)
            {
                out.animTime  = instance.animationPlayer.progress;
                out.animIndex = animTracker->handle.descriptorRange.start;
            }
        }
    }

    return true;
}

void Allocator::UploadInstanceRange(bool skinned, uint32_t firstSlot, const InstanceData* data, uint32_t count)
{
    BufferTracker<SSBO>& instances = skinned ? skinnedInstanceDataSSBO : staticInstanceDataSSBO;
    instances.buffer.Upload(static_cast<GLintptr>(firstSlot) * sizeof(InstanceData),
                            data, static_cast<GLsizeiptr>(count) * sizeof(InstanceData));
}

bool Allocator::UploadInstanceData(VisualInstance& instance)
{
    InstanceData data;
    InstanceHandle handle;
    if (!BuildInstanceData(instance, data, handle))
        return false;

    UploadInstanceRange(handle.isSkinned, handle.instanceRange.start, &data, 1);
    return true;
}


// ============================================================
// Chunks
// ============================================================

ChunkTracker Allocator::AllocateChunk(RenderLayer layer, const glm::ivec3& coord)
{
    const uint64_t chunkID = ChunkCoord::ToID(coord);
    if (entityManager->GetChunk(layer, chunkID) != nullptr)
        return ChunkTracker{};

    const uint32_t slot = chunkRing.Slot(layer, coord);

    // Only happens if the caller keeps chunks further apart than the ring allows.
    // The new chunk wins, as the one already there is the one left behind.
    if (chunkSlotOwner[slot])
    {
        std::cerr << "Allocator: chunk ring collision, is the chunk radius too small?\n";
        DeallocateChunk(layer, *chunkSlotOwner[slot]);
    }

    ChunkTracker tracker{};
    tracker.chunkID              = chunkID;
    tracker.coord                = coord;
    tracker.center               = (glm::vec3(coord) + 0.5f) * float(Chunk::SIZE);
    tracker.handle.instanceRange = BufferRange{ slot, 1 };

    if (!entityManager->AddChunk(layer, chunkID, tracker))
        return ChunkTracker{};

    chunkSlotOwner[slot] = chunkID;
    UploadChunkInstanceData(tracker);
    return tracker;
}

void Allocator::DeallocateChunk(RenderLayer layer, uint64_t chunkID)
{
    ChunkTracker* tracker = entityManager->GetChunk(layer, chunkID);
    if (tracker == nullptr || !tracker->handle.IsValid())
        return;

    chunkPages.Free(tracker->handle);

    // Zero the GPU slot first so a stale indirect command that still points at it
    // draws nothing instead of the old chunk.
    const uint32_t slot = tracker->handle.instanceRange.start;
    const ChunkInstanceData empty{};
    chunkInstanceSSBO.Upload(static_cast<GLintptr>(slot) * sizeof(ChunkInstanceData),
                             &empty, sizeof(ChunkInstanceData));
    chunkSlotOwner[slot].reset();

    entityManager->RemoveChunk(layer, chunkID);
}

bool Allocator::UploadChunkMesh(RenderLayer layer, uint64_t chunkID,
                                const std::vector<ChunkVertex>& vertices,
                                const std::vector<uint32_t>& indices,
                                const std::vector<uint32_t>& triangleMaterials)
{
    ChunkTracker* tracker = entityManager->GetChunk(layer, chunkID);
    if (tracker == nullptr || !tracker->handle.IsValid())
        return false;

    ChunkHandle& h = tracker->handle;

    if (indices.empty())
    {
        chunkPages.Free(h);
        UploadChunkInstanceData(*tracker);
        return true;
    }

    const uint32_t vertexCount = static_cast<uint32_t>(vertices.size());
    const uint32_t indexCount  = static_cast<uint32_t>(indices.size());

    if (indexCount % CHUNK_INDICES_PER_TRI != 0) return false;                   // whole triangles only
    if (triangleMaterials.size() != indexCount / CHUNK_INDICES_PER_TRI) return false; // one material per triangle

    const bool reuseRanges = h.HasMesh()
                          && h.indexRange.size  == indexCount
                          && h.vertexRange.size == vertexCount;
    if (!reuseRanges)
    {
        // Reserve the new space before freeing the old, so a failure keeps the old mesh.
        // The new space may be in a different page.
        ChunkHandle moved = h;
        if (!chunkPages.Allocate(vertexCount, indexCount, moved))
            return false;

        chunkPages.Free(h);
        h = moved;
    }

    chunkPages.Upload(h, vertices.data(), indices.data(), triangleMaterials.data());
    UploadChunkInstanceData(*tracker);
    return true;
}

void Allocator::UploadChunkInstanceData(const ChunkTracker& chunk)
{
    const ChunkHandle& h = chunk.handle;

    ChunkInstanceData data{};   // zeroes the padding too
    data.position   = glm::vec3(chunk.coord);
    data.firstIndex = h.HasMesh() ? h.indexRange.start : 0;
    data.indexCount = h.HasMesh() ? h.indexRange.size  : 0;

    chunkInstanceSSBO.Upload(static_cast<GLintptr>(h.instanceRange.start) * sizeof(ChunkInstanceData),
                             &data, sizeof(ChunkInstanceData));
}

void Allocator::SetChunkRadius(int radius)
{
    for (size_t l = 0; l < RENDER_LAYER_COUNT; ++l)
    {
        const RenderLayer layer = static_cast<RenderLayer>(l);
        std::vector<uint64_t> live; // collected first: removing while iterating isn't safe
        entityManager->ForEachChunk(layer, [&](const ChunkTracker& t) { live.push_back(t.chunkID); });
        for (uint64_t id : live)
            DeallocateChunk(layer, id);
    }

    chunkRing.radius = radius;
    chunkSlotOwner.assign(chunkRing.SlotCount(), std::nullopt);
    chunkLight.SetRadius(radius);
    chunkInstanceSSBO.Reallocate(static_cast<GLsizeiptr>(chunkRing.SlotCount() * sizeof(ChunkInstanceData)));
}



void Allocator::Shutdown()
{
    staticVBO.buffer.Delete();
    staticEBO.buffer.Delete();
    staticMeshDescriptorSSBO.buffer.Delete();
    staticInstanceDataSSBO.buffer.Delete();

    skinnedVBO.buffer.Delete();
    skinnedEBO.buffer.Delete();
    skinnedMeshDescriptorSSBO.buffer.Delete();
    skinnedInstanceDataSSBO.buffer.Delete();
    bonePoseSSBO.buffer.Delete();

    materialDescriptorSSBO.Delete();
    atlasEntrySSBO.Delete();
    if (atlasPages)
        atlasPages->Delete();

    animationDescriptorSSBO.buffer.Delete();

    chunkPages.Delete();
    chunkInstanceSSBO.Delete();
    chunkLight.Delete();
}

// ============================================================
// Atlas and materials
// ============================================================

bool Allocator::LoadAtlas(const AtlasData& atlas)
{
    if (atlas.pages.empty() || atlas.entries.empty() || atlas.entries.size() > atlasEntryCapacity)
        return false;

    const size_t pageBytes = static_cast<size_t>(atlas.pageSize) * atlas.pageSize * 4;
    for (const auto& page : atlas.pages)
        if (page.size() != pageBytes)
            return false;

    if (atlasPages)
        atlasPages->Delete();
    atlasPages = std::make_unique<TextureArray>(atlas.pageSize, atlas.pageSize,
                                                static_cast<GLsizei>(atlas.pages.size()),
                                                ATLAS_MIP_LEVELS);
    for (size_t i = 0; i < atlas.pages.size(); ++i)
        atlasPages->UploadLayer(static_cast<GLint>(i), atlas.pages[i].data());
    atlasPages->GenerateMipmaps();

    atlasEntrySSBO.Upload(0, atlas.entries.data(),
                          static_cast<GLsizeiptr>(atlas.entries.size() * sizeof(AtlasEntry)));
    return true;
}

MaterialHandle Allocator::AddMaterial(const MaterialDescriptor& material)
{
    if (materialCount >= materialCapacity)
    {
        std::cerr << "Allocator: material table is full (" << materialCapacity << ")\n";
        return MISSING_MATERIAL;
    }

    materialDescriptorSSBO.Upload(static_cast<GLintptr>(materialCount) * sizeof(MaterialDescriptor),
                                  &material, sizeof(MaterialDescriptor));
    return materialCount++;
}

void Allocator::BindMaterials(GLuint materialBinding, GLuint atlasEntryBinding)
{
    materialDescriptorSSBO.BindBase(materialBinding);
    atlasEntrySSBO.BindBase(atlasEntryBinding);
    if (atlasPages)
        atlasPages->Bind(0);
}

bool Allocator::MeshHasUser(MeshTracker& mesh)
{
    return mesh.users > 0;
}

bool Allocator::AnimationHasUser(AnimationTracker& animation)
{
    return animation.users > 0;
}
