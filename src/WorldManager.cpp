#include "world/WorldManager.h"
#include "world/SphereEdge.h"

#include <climits>


#include "RenderTypes.h"

constexpr int CHUNK_BITS = 5;
constexpr int CHUNK_MASK = Chunk::SIZE - 1;

namespace
{
    int DistanceSq(const glm::ivec3& a, const glm::ivec3& b)
    {
        const glm::ivec3 d = a - b;
        return d.x * d.x + d.y * d.y + d.z * d.z;
    }
}

WorldManager::WorldManager(Renderer &renderer, ResourceController& manager)
    : renderer(renderer), resourceController(manager), mesher(manager)
{
}

WorldManager::~WorldManager()
{
}

Chunk WorldManager::LoadChunk(glm::ivec3 chunkPos)
{
    //try loading the chunk first
    if (std::optional<Chunk> saved = ChunkIO::LoadChunk(chunkPos))
        return std::move(*saved);

    //generate a new chunk
    Chunk chunk = Chunk(Voxel()); //init with air
    glm::ivec3 pos;
    for (pos.x = 0; pos.x < Chunk::SIZE; pos.x++)
    for (pos.y = 0; pos.y < Chunk::SIZE; pos.y++)
    for (pos.z = 0; pos.z < Chunk::SIZE; pos.z++)
    {
        chunk.SetVoxel(pos.x, pos.y, pos.z,
            generator.GetBlockAt(chunkPos.x * Chunk::SIZE + pos.x,
                                 chunkPos.y * Chunk::SIZE + pos.y,
                                 chunkPos.z * Chunk::SIZE + pos.z));
    }
    chunk.position = chunkPos;
    return chunk;
}

void WorldManager::Update(const glm::ivec3& center)
{
    ApplyRenderDistance();
    LoadChunks(center);
    DrainSaved();
    RetireChunks();
    DrainGenerated();
    SubmitGeneration();
    ScheduleMeshing();
    DrainMeshed();
    UploadMeshed();
}

// Tells the renderer how far apart chunk meshes can be. A change resizes its chunk
// ring, which drops every mesh, so they're all marked to be meshed again.
void WorldManager::ApplyRenderDistance()
{
    if (KeepRadius() == appliedKeepRadius)
        return;
    appliedKeepRadius = KeepRadius();

    renderer.SetChunkRadius(appliedKeepRadius);
    storage.ForEach([&](const glm::ivec3&, ChunkEntry& entry)
    {
        entry.onGPU = false;
        if (entry.state == ChunkState::Uploaded)
            entry.state = ChunkState::Generated;
    });
    failedUploads.clear();
    hasCenter = false;   // every distance band changed: LoadChunks checks everything
}

void WorldManager::LoadChunks(const glm::ivec3& center)
{
    if (hasCenter && center == lastCenter)
        return;

    const glm::ivec3  previous = lastCenter;
    const glm::ivec3* old      = hasCenter ? &previous : nullptr;
    lastCenter = center;
    hasCenter  = true;

    const int meshSq   = static_cast<int>(renderDistance) * static_cast<int>(renderDistance);
    const int unloadSq = UnloadRadius() * UnloadRadius();

    // 1. What dropped out of range.
    if (old)
    {
        ForEachInSphereButNot(previous, &center, KeepRadius(),
                              [&](const glm::ivec3& c) { Demote(c); });
        ForEachInSphereButNot(previous, &center, UnloadRadius(),
                              [&](const glm::ivec3& c) { Unload(c); });
    }
    else
    {
        // First call, or the render distance changed: the one time everything is checked.
        std::vector<glm::ivec3> outside;
        storage.ForEach([&](const glm::ivec3& c, ChunkEntry&)
        {
            if (DistanceSq(c, center) > unloadSq) outside.push_back(c);
        });
        retiring.clear();
        for (const glm::ivec3& c : outside)
            Unload(c);
    }

    // 2. Put what's still waiting in order around the new centre.
    pendingGeneration.Recentre(center, [&](const glm::ivec3&, int64_t distanceSq)
    {
        return distanceSq <= unloadSq;
    });
    meshQueue.Recentre(center, [&](const glm::ivec3& c, int64_t distanceSq)
    {
        if (distanceSq <= meshSq) return true;
        if (ChunkEntry* e = storage.Find(c)) e->queuedForMesh = false;
        return false;
    });

    // 3. What came into range.
    ForEachInSphereButNot(center, old, KeepRadius(), [&](const glm::ivec3& c)
    {
        if (storage.TryInsert(c).second)
            pendingGeneration.Push(c);
    });
    ForEachInSphereButNot(center, old, static_cast<int>(renderDistance),
                          [&](const glm::ivec3& c) { QueueForMeshing(c); });

    // 4. Moving may have freed room for meshes that didn't fit.
    for (const glm::ivec3& c : failedUploads)
        QueueForMeshing(c);
    failedUploads.clear();
}

void WorldManager::Demote(const glm::ivec3& coord)
{
    ChunkEntry* e = storage.Find(coord);
    if (!e) return;

    if (e->onGPU)
    {
        renderer.RemoveChunk(coord);
        e->onGPU = false;
    }
    else if (e->state != ChunkState::Meshed && e->state != ChunkState::Uploaded)
        return;

    e->pendingMesh.reset();
    e->state = ChunkState::Generated;
}

void WorldManager::Unload(const glm::ivec3& coord)
{
    ChunkEntry* e = storage.Find(coord);
    if (!e) return;

    if (e->saveState != SaveState::Clean)
    {
        retiring.push_back(coord);      // RetireChunks saves it, then comes back here
        return;
    }

    if (e->onGPU) renderer.RemoveChunk(coord);
    if (e->HasData()) heights.Release(coord.x, coord.z);
    storage.Erase(coord);
}

// The only chunks looked at every frame: ones out of range with unsaved edits.
void WorldManager::RetireChunks()
{
    const int unloadSq = UnloadRadius() * UnloadRadius();

    std::vector<glm::ivec3> waiting;
    waiting.swap(retiring);

    for (const glm::ivec3& coord : waiting)
    {
        ChunkEntry* e = storage.Find(coord);
        if (!e || DistanceSq(coord, lastCenter) <= unloadSq)
            continue;                   // gone, or back in range

        if (e->saveState == SaveState::Clean)
        {
            Unload(coord);
            continue;
        }

        if (e->saveState == SaveState::Changed && e->chunk)
        {
            e->saveState = SaveState::Saving;
            heights.Save(coord.x, coord.z);     // the file on disk has to match the chunk
            std::shared_ptr<const Chunk> snapshot = e->chunk;   // immutable, safe to read on the worker
            const uint32_t version = e->version;

            pool.Submit([this, coord, snapshot = std::move(snapshot), version]
            {
                const bool ok = ChunkIO::SaveChunk(*snapshot);
                saveResults.Push({ coord, version, ok });
            });
        }
        retiring.push_back(coord);
    }
}

void WorldManager::DrainSaved()
{
    std::vector<SaveResult> results;
    saveResults.Drain(results);

    for (const SaveResult& r : results)
    {
        ChunkEntry* e = storage.Find(r.coord);
        if (!e || e->saveState != SaveState::Saving) continue;

        if (r.ok && e->version == r.version)
            e->saveState = SaveState::Clean;     // now it can be unloaded
        else
            e->saveState = SaveState::Changed;   // failed, or edited mid-save: save again
    }
}

void WorldManager::SubmitGeneration()
{
    while (generatingInFlight < MAX_GEN_IN_FLIGHT && !pendingGeneration.Empty())
    {
        const glm::ivec3 coord = pendingGeneration.Pop();

        ChunkEntry* entry = storage.Find(coord);
        if (entry == nullptr || entry->state != ChunkState::Requested)
            continue;                       // unloaded, or already handled

        entry->state = ChunkState::Generating;
        ++generatingInFlight;

        pool.Submit([this, coord]
        {
            auto chunk = std::make_shared<const Chunk>(LoadChunk(coord));
            genResults.Push({ coord, std::move(chunk), heights.Load(coord.x, coord.z, generator) });
        });
    }
}

void WorldManager::DrainGenerated()
{
    std::vector<GenResult> results;
    genResults.Drain(results);

    for (GenResult& r : results)
    {
        --generatingInFlight;               // every job pushes exactly one result, stale or not

        ChunkEntry* entry = storage.Find(r.coord);
        if (entry == nullptr || entry->state != ChunkState::Generating)
            continue;                       // erased while the worker ran: drop it

        entry->chunk = std::move(r.chunk);
        entry->state = ChunkState::Generated;
        heights.Acquire(r.coord.x, r.coord.z, r.heights);

        // this chunk may be ready to mesh, and may be what a neighbour was waiting for
        for (int dz = -1; dz <= 1; ++dz)
        for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx)
            QueueForMeshing(r.coord + glm::ivec3(dx, dy, dz));
    }
}

#include <array>
#include <bit>

std::shared_ptr<const LightMap> WorldManager::BuildLightMap(const ChunkNeighbourhood& nb, const glm::ivec3& coord,
                                                            const HeightSnapshot& columns)
{
    constexpr int PAD = 15, N = 32 + 2 * PAD;
    const glm::ivec3 origin = coord * 32;
    auto index = [](int x, int y, int z) { return x + N * (y + N * z); };

    Light opaque{}, skyOnly{};
    opaque.SetLight(1, 0, 0, 0);
    skyOnly.SetLight(0, 0, 0, 15);

    // Shortcuts for the common cases: 27 chunks of one unlit block each.
    bool allAir = true, allSolid = true;
    for (const auto& chunk : nb.chunks)
    {
        if (!chunk || !chunk->IsEmpty()) { allAir = allSolid = false; break; }
        const Voxel& voxel = chunk->GetVoxel(0, 0, 0);
        const BlockBlueprint* block = resourceController.GetBlock(voxel.ID);
        const bool emits = block && block->light.Packed() != 0;
        allAir   = allAir   && voxel.IsAir() && !emits;
        allSolid = allSolid && voxel.GetLayer() == VoxelLayer::Solid && !emits;
    }
    if (allSolid)
        return std::make_shared<const LightMap>(opaque);

    std::vector<int> surface(N * N);
    int highest = INT_MIN;
    for (int x = 0; x < N; x++)
    for (int z = 0; z < N; z++)
    {
        const int lx = x - PAD, lz = z - PAD;
        const auto& column = columns[((lx >> 5) + 1) + 3 * ((lz >> 5) + 1)];
        const int h = (*column)[HeightMap::Index(lx & 31, lz & 31)];
        surface[x + N * z] = h;
        highest = std::max(highest, h);
    }
    if (allAir && origin.y + (N - 1) - PAD > highest)   // open sky everywhere
        return std::make_shared<const LightMap>(skyOnly);

    using Levels = std::array<uint8_t, 4>;            // r, g, b, sun
    std::vector<Levels> levels(N * N * N, Levels{});
    std::vector<uint8_t> solid(N * N * N, 0);
    std::vector<glm::ivec3> queue;

    // 1. read blocks, seed sunlight and light sources
    for (int x = 0; x < N; x++)
    for (int z = 0; z < N; z++)
    {
        const int height = surface[x + N * z];
        bool open = origin.y + (N - 1) - PAD > height;

        for (int y = N - 1; y >= 0; y--)
        {
            const glm::ivec3 p = glm::ivec3(x, y, z) - PAD;
            const glm::ivec3 c = (p >> 5) + 1;
            const auto& chunk = nb.chunks[c.x + 3 * c.y + 9 * c.z];

            const int i = index(x, y, z);
            uint16_t emitted = 0;

            if (chunk)
            {
                const auto& voxel = chunk->GetVoxel(p.x & 31, p.y & 31, p.z & 31);
                solid[i] = voxel.GetLayer() == VoxelLayer::Solid;
                if (const auto* block = resourceController.GetBlock(voxel.ID))
                    emitted = block->light.Packed();
            }
            else
                solid[i] = origin.y + p.y <= height;

            if (solid[i]) open = false;

            for (int ch = 0; ch < 4; ch++)
                levels[i][ch] = (emitted >> (ch * 4)) & 15;
            if (open)
                levels[i][3] = 15;

            if (emitted || open)
                queue.push_back({ x, y, z });
        }
    }

    // 2. flood fill, each channel losing one level per block
    const glm::ivec3 dirs[6] = { {1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1} };

    for (size_t head = 0; head < queue.size(); head++)
    {
        const glm::ivec3 p = queue[head];
        const Levels from = levels[index(p.x, p.y, p.z)];

        for (const glm::ivec3& d : dirs)
        {
            const glm::ivec3 q = p + d;
            if (q.x < 0 || q.y < 0 || q.z < 0 || q.x >= N || q.y >= N || q.z >= N) continue;

            const int i = index(q.x, q.y, q.z);
            if (solid[i]) continue;

            bool changed = false;
            for (int ch = 0; ch < 4; ch++)
            {
                if (from[ch] > levels[i][ch] + 1)
                {
                    levels[i][ch] = from[ch] - 1;
                    changed = true;
                }
            }
            if (changed) queue.push_back(q);
        }
    }

    // 3. copy out the middle chunk
    auto cellAt = [&](int x, int y, int z)
    {
        const int i = index(x + PAD, y + PAD, z + PAD);
        const Levels& l = levels[i];
        const bool lit = l[0] || l[1] || l[2] || l[3];

        Light light{};
        light.SetLight(l[0], l[1], l[2], l[3]);

        // solid light sources keep their light; other solids are marked opaque
        return solid[i] && !lit ? opaque : light;
    };

    // Filled with the first cell's value, so a chunk that is the same throughout
    // never allocates its 64 KiB array.
    auto map = std::make_shared<LightMap>(cellAt(0, 0, 0));
    for (int x = 0; x < 32; x++)
    for (int y = 0; y < 32; y++)
    for (int z = 0; z < 32; z++)
        map->Set(x, y, z, cellAt(x, y, z));
    return map;
}

void WorldManager::QueueForMeshing(const glm::ivec3& coord)
{
    const int r = static_cast<int>(renderDistance);

    ChunkEntry* e = storage.Find(coord);
    if (!e || e->queuedForMesh || e->state != ChunkState::Generated) return;
    if (DistanceSq(coord, lastCenter) > r * r) return;    // only mesh inside radius R
    if (!storage.NeighboursReady(coord)) return;          // needs all 26 neighbours generated

    e->queuedForMesh = true;
    meshQueue.Push(coord);
}

void WorldManager::SubmitMesh(const glm::ivec3& coord, ChunkEntry& entry, bool edit)
{
    entry.state = ChunkState::Meshing;
    ++meshingInFlight;

    ChunkNeighbourhood nb = BuildNeighbourhood(coord);   // main thread: snapshot of 27 shared_ptrs
    const uint32_t version = entry.version;
    if (edit) ++editsInFlight;

    HeightSnapshot columns;
    for (int x = -1; x <= 1; ++x)
    for (int z = -1; z <= 1; ++z)
        columns[(x + 1) + 3 * (z + 1)] = heights.Get(coord.x + x, coord.z + z);

    pool.Submit([this, coord, nb = std::move(nb), columns = std::move(columns), version, edit]
    {
        MeshResult res{ coord, version, edit, {}, BuildLightMap(nb, coord, columns) };
        mesher.MeshChunk(nb, res.data);
        meshResults.Push(std::move(res));
    }, edit);   // edits jump the queue
}

void WorldManager::ScheduleMeshing()
{
    //do dirty chunks first: edits don't wait for the backlog
    std::vector<glm::ivec3> deferred;
    while (!dirtyChunks.empty())
    {
        const glm::ivec3 coord = dirtyChunks.back();
        dirtyChunks.pop_back();

        ChunkEntry* e = storage.Find(coord);
        if (!e || e->dirty != ChunkDirty::Dirty) continue;
        if (!e->HasData() || !storage.NeighboursReady(coord)) { deferred.push_back(coord); continue; }

        e->dirty = ChunkDirty::Clean;
        SubmitMesh(coord, *e, true);
    }
    // neighbours weren't ready: keep them queued, or the edit is never meshed
    dirtyChunks.insert(dirtyChunks.end(), deferred.begin(), deferred.end());

    // then new chunks, nearest first
    while (!meshQueue.Empty() &&
           meshingInFlight < MAX_MESH_IN_FLIGHT &&
           meshingInFlight + static_cast<int>(readyToUpload.size()) < MAX_MESH_BACKLOG)
    {
        const glm::ivec3 coord = meshQueue.Pop();

        ChunkEntry* e = storage.Find(coord);
        if (!e) continue;
        e->queuedForMesh = false;
        if (e->state != ChunkState::Generated || !storage.NeighboursReady(coord)) continue;

        SubmitMesh(coord, *e, false);
    }
}

void WorldManager::DrainMeshed()
{
    std::vector<MeshResult> results;
    meshResults.Drain(results);

    for (MeshResult& r : results)
    {
        --meshingInFlight;
        if (r.edit) --editsInFlight;        // stale or not
        ChunkEntry* e = storage.Find(r.coord);
        if (e == nullptr || e->state != ChunkState::Meshing || e->version != r.version)
            continue;

        e->pendingMesh = std::make_unique<ChunkLayerMeshes>(std::move(r.data));
        e->lightMap = std::move(r.lightMap);
        e->state = ChunkState::Meshed;

        if (r.edit) editBatch.push_back(r.coord);
        else        readyToUpload.push_back(r.coord);
    }

    if (editsInFlight == 0 && !editBatch.empty())
    {
        readyToUpload.insert(readyToUpload.begin(), editBatch.begin(), editBatch.end());
        urgentUploads += static_cast<int>(editBatch.size());
        editBatch.clear();
    }
}

void WorldManager::UploadMeshed()
{
    int uploaded = 0;
    while (!readyToUpload.empty() && (urgentUploads > 0 || uploaded < MAX_UPLOADS_PER_FRAME))
    {
        if (urgentUploads > 0) --urgentUploads;

        const glm::ivec3 c = readyToUpload.front();   // oldest first, so nothing gets buried
        readyToUpload.pop_front();

        ChunkEntry* e = storage.Find(c);
        if (e == nullptr || e->state != ChunkState::Meshed || !e->pendingMesh)
            continue;

        // The centre can move while a mesh is being built. Uploading one that's now
        // too far away could land it in the same ring slot as a near chunk.
        if (DistanceSq(c, lastCenter) > KeepRadius() * KeepRadius())
        {
            e->pendingMesh.reset();
            e->state = ChunkState::Generated;
            continue;
        }

        // Light first, in the same frame as the mesh. Without room for it the mesh waits too.
        if (!renderer.SetChunkLight(c, *e->lightMap))
        {
            e->pendingMesh.reset();
            e->state = ChunkState::Generated;
            failedUploads.push_back(c);
            continue;
        }
        e->onGPU = true;                // RemoveChunk takes the light off as well

        bool allOk = true, hasGeometry = false;
        for (size_t l = 0; l < RENDER_LAYER_COUNT; ++l)
        {
            // an empty layer removes whatever was there, which is why every layer is always submitted
            const bool ok = renderer.SetChunkMesh(c, static_cast<RenderLayer>(l), (*e->pendingMesh)[l]);
            allOk = allOk && ok;
            hasGeometry = hasGeometry || !(*e->pendingMesh)[l].indices.empty();
        }

        if (allOk) e->state = ChunkState::Uploaded;
        else
        {
            e->state = ChunkState::Generated;
            failedUploads.push_back(c);
        }

        e->pendingMesh.reset();
        if (hasGeometry || !e->lightMap->IsUniform()) ++uploaded;    // the rest cost next to nothing
    }
}

ChunkNeighbourhood WorldManager::BuildNeighbourhood(const glm::ivec3& c)
{
    ChunkNeighbourhood nb;
    for (int dz = -1; dz <= 1; ++dz)
    for (int dy = -1; dy <= 1; ++dy)
    for (int dx = -1; dx <= 1; ++dx)
    {
        const ChunkEntry* e = storage.Find(c + glm::ivec3(dx, dy, dz));
        if (e && e->HasData())
            nb.chunks[(dx + 1) + 3 * (dy + 1) + 9 * (dz + 1)] = e->chunk;
    }
    return nb;
}


const std::vector<AABB>& WorldManager::GetShapeAt(int x, int y, int z) const
{
    static const std::vector<AABB> kNone;
    static const std::vector<AABB> kFull = { { glm::vec3(0.0f), glm::vec3(1.0f) } };

    const ChunkEntry* entry = storage.Find(glm::ivec3(x,y,z));
    if (!entry)
        return kFull;                    // unloaded counts as solid, so nobody falls through the world

    const Chunk* chunk = entry->chunk.get();

    auto it = shapeColliders.find(chunk->GetVoxel(x, y, z).voxelType);
    return  it == shapeColliders.end() ? kNone : it->second;
}


void WorldManager::RegisterShape(uint32_t voxelType, std::vector<AABB> shape)
{
    shapeColliders.emplace(voxelType, shape);
}
const Voxel& WorldManager::GetBlockAt(int x, int y, int z)
{
    static const Voxel AIR{};

    const glm::ivec3 chunkPos(x >> CHUNK_BITS, y >> CHUNK_BITS, z >> CHUNK_BITS);

    auto* entry = storage.Find(chunkPos); 
    if (!entry || !entry->chunk) return AIR;    // chunk not loaded

    return entry->chunk->GetVoxel(x & CHUNK_MASK, y & CHUNK_MASK, z & CHUNK_MASK);
}
bool WorldManager::SetBlockAt(const glm::ivec3& pos, const Voxel& voxel)
{
    const glm::ivec3 cc    = pos >> CHUNK_BITS;      // floor division, correct for negatives
    const glm::ivec3 local = pos &  CHUNK_MASK;

    ChunkEntry* entry = storage.Find(cc);
    if (!entry || !entry->HasData()) return false;
    entry->saveState = SaveState::Changed;

    // copy-on-write: workers may still be reading the old snapshot
    auto copy = std::make_shared<Chunk>(*entry->chunk);
    copy->SetVoxel(local.x, local.y, local.z, voxel);   // adjust to your Chunk API
    entry->chunk = std::move(copy);
    entry->version++;
    MarkDirty(cc, *entry);
    UpdateHeight(pos);

    // Light (and, on a border, faces) changes in every chunk within reach of the block,
    // including diagonal ones.
    const glm::ivec3 lo = (pos - LIGHT_REACH) >> CHUNK_BITS;
    const glm::ivec3 hi = (pos + LIGHT_REACH) >> CHUNK_BITS;
    for (int x = lo.x; x <= hi.x; ++x)
    for (int y = lo.y; y <= hi.y; ++y)
    for (int z = lo.z; z <= hi.z; ++z)
    {
        const glm::ivec3 nc(x, y, z);
        if (nc == cc) continue;
        ChunkEntry* n = storage.Find(nc);
        // chunks not meshed yet will pick up the change when they're meshed normally
        if (n && n->HasData() && n->state >= ChunkState::Meshing)
        {
            n->version++;
            MarkDirty(nc, *n);
        }
    }
    return true;
}

void WorldManager::UpdateHeight(const glm::ivec3& pos)
{
    const auto column = heights.Get(pos.x >> CHUNK_BITS, pos.z >> CHUNK_BITS);
    if (!column) return;

    const int  old   = (*column)[HeightMap::Index(pos.x & CHUNK_MASK, pos.z & CHUNK_MASK)];
    const bool solid = GetBlockAt(pos).GetLayer() == VoxelLayer::Solid;

    int height = old;
    if (solid && pos.y > old)        height = std::min(pos.y, INT16_MAX + 0);   // built on top
    else if (!solid && pos.y == old) height = HighestSolidBelow(pos);            // took the top off
    if (height == old) return;

    heights.Set(pos.x, pos.z, height);
    RelightColumn(pos.x, pos.z, std::min(old, height), std::max(old, height));
}

// Looks chunk by chunk: loaded blocks, else the saved file, else the generator.
int WorldManager::HighestSolidBelow(const glm::ivec3& pos)
{
    constexpr int MAX_DEPTH = 32 * Chunk::SIZE;     // give up in a column with nothing in it

    const glm::ivec3 local = pos & CHUNK_MASK;
    glm::ivec3 coord = pos >> CHUNK_BITS;
    std::shared_ptr<const Chunk> chunk;
    bool looked = false;

    for (int y = pos.y - 1; y > pos.y - MAX_DEPTH && y > INT16_MIN; --y)
    {
        if (!looked || (y >> CHUNK_BITS) != coord.y)
        {
            coord.y = y >> CHUNK_BITS;
            looked  = true;

            ChunkEntry* e = storage.Find(coord);
            if (e && e->HasData())
                chunk = e->chunk;
            else if (auto saved = ChunkIO::LoadChunk(coord))
                chunk = std::make_shared<const Chunk>(std::move(*saved));
            else
                chunk = nullptr;
        }

        const VoxelLayer layer = chunk
            ? chunk->GetVoxel(local.x, y & CHUNK_MASK, local.z).GetLayer()
            : generator.GetBlockAt(pos.x, y, pos.z).GetLayer();
        if (layer == VoxelLayer::Solid)
            return y;
    }
    return INT16_MIN;
}

// Every cell between the old and new height has gained or lost the sky, and that light
// reaches LIGHT_REACH further.
void WorldManager::RelightColumn(int x, int z, int lowY, int highY)
{
    const glm::ivec3 lo = glm::ivec3(x - LIGHT_REACH, lowY  - LIGHT_REACH, z - LIGHT_REACH) >> CHUNK_BITS;
    const glm::ivec3 hi = glm::ivec3(x + LIGHT_REACH, highY + LIGHT_REACH, z + LIGHT_REACH) >> CHUNK_BITS;

    for (int cx = lo.x; cx <= hi.x; ++cx)
    for (int cy = lo.y; cy <= hi.y; ++cy)
    for (int cz = lo.z; cz <= hi.z; ++cz)
    {
        const glm::ivec3 coord(cx, cy, cz);
        ChunkEntry* e = storage.Find(coord);
        if (e && e->HasData() && e->state >= ChunkState::Meshing)
        {
            e->version++;
            MarkDirty(coord, *e);
        }
    }
}

void WorldManager::MarkDirty(const glm::ivec3& coord, ChunkEntry& entry)
{
    if (entry.dirty == ChunkDirty::Dirty) return;   // already queued
    entry.dirty = ChunkDirty::Dirty;
    dirtyChunks.push_back(coord);
}

const Voxel &WorldManager::GetBlockAt(const glm::ivec3& pos)
{
    static const Voxel AIR{};
    constexpr int CHUNK_BITS = 5;
    constexpr int CHUNK_MASK = Chunk::SIZE - 1;

    const glm::ivec3 chunkPos(pos.x >> CHUNK_BITS, pos.y >> CHUNK_BITS, pos.z >> CHUNK_BITS);

    auto* entry = storage.Find(chunkPos); 
    if (!entry || !entry->chunk) return AIR;    // chunk not loaded

    return entry->chunk->GetVoxel(pos.x & CHUNK_MASK, pos.y & CHUNK_MASK, pos.z & CHUNK_MASK);
}
