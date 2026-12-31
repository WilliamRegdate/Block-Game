#ifndef CHUNK_MANAGER_H
#define CHUNK_MANAGER_H

#include "WorldGenerator.h"
#include "ChunkMesher.h"
#include "ResourceController.h"
#include "ChunkStorage.h"
#include "NearestQueue.h"
#include "JobSystem.h"


#include "AABB.h"

#include "ChunkIO.h"

#include <deque>



class WorldManager
{
    public:
        uint32_t renderDistance = 32;
        
        explicit WorldManager(Renderer& renderer, ResourceController& manager);
        ~WorldManager();
        
        //gets a chunk from either storage or loaded from storage
        Chunk LoadChunk(glm::ivec3 chunkPos);

        Renderer& renderer;
        ResourceController& resourceController;
        /*
        threaded loads chunks around center at a radius of renderDistance
        @param center
        CHUNKCOORDS at which chunks are loaded around
        */
        void Update(const glm::ivec3& center);   // call once per frame, main thread

        //fills the overlapping vector with AABBs  that overlap with the given area
        //nothing is added if the area is unloaded
        

        //TODO get collisions
        // collision functionality should be defined in the block's json file
        // for example  if a block is a regular solid 
        // of if a block has another function like applying an effect/ damage to the player
        
        const std::vector<AABB>& GetShapeAt(int x, int y, int z) const;

        void RegisterShape(uint32_t voxelType, std::vector<AABB> shape);
        //decides whether to get from storage of generate new
        const Voxel& GetBlockAt(int x, int y, int z);
        const Voxel& GetBlockAt(const glm::ivec3& pos);

        bool SetBlockAt(const glm::ivec3& pos, const Voxel& voxel);   // false if the chunk isn't loaded
       
    private:
       
        ChunkStorage storage;
        ChunkMesher mesher;
        WorldGenerator generator;
        
        std::unordered_map<uint32_t, std::vector<AABB>> shapeColliders;
        void MarkDirty(const glm::ivec3& chunkCoord, ChunkEntry& entry);
        std::vector<glm::ivec3> dirtyChunks;   // coords awaiting a priority remesh
       
        
        //chunk load specific attributes
        struct GenResult
        {
           glm::ivec3 coord;
           std::shared_ptr<const Chunk> chunk;
        };
        
        
        // Distances in chunks from the centre:
        //   renderDistance   chunks are meshed
        //   KeepRadius       chunks are generated, and meshes stay on the GPU
        //   UnloadRadius     chunk data is kept
        // The renderer's chunk ring relies on no mesh being beyond KeepRadius.
        int KeepRadius() const   { return static_cast<int>(renderDistance) + 1; }
        int UnloadRadius() const { return static_cast<int>(renderDistance) + 2; }
        int appliedKeepRadius = 0;   // what the renderer was last told
        void ApplyRenderDistance();

        //loading and unloading: only looks at the chunks whose distance band changed
        void LoadChunks(const glm::ivec3& center);
        void Demote(const glm::ivec3& coord);   // left KeepRadius: take its mesh off the GPU
        void Unload(const glm::ivec3& coord);   // left UnloadRadius: forget it, saving first if edited

        glm::ivec3 lastCenter{ 0 };
        bool       hasCenter = false;           // false: nothing to compare against, check everything

        //generation
        NearestQueue pendingGeneration;          // requested chunks waiting for a worker
        void DrainGenerated();
        void SubmitGeneration();

        //saving
        struct SaveResult { glm::ivec3 coord; uint32_t version; bool ok; };
        ResultQueue<SaveResult> saveResults;
        std::vector<glm::ivec3> retiring;        // beyond UnloadRadius, waiting to be saved
        void RetireChunks();
        void DrainSaved();

        //meshing
        struct MeshResult
        {
            glm::ivec3       coord;
            uint32_t         version;
            bool             edit;               // from a block change: uploads ahead of loading
            ChunkLayerMeshes data;
        };

        ChunkNeighbourhood BuildNeighbourhood(const glm::ivec3& c);
        NearestQueue meshQueue;                  // chunks that are ready to be meshed
        void QueueForMeshing(const glm::ivec3& coord);   // does nothing unless it's ready
        void SubmitMesh(const glm::ivec3& coord, ChunkEntry& entry, bool edit);
        void ScheduleMeshing();
        void DrainMeshed();

        //lighting: independent of meshing. Kept on the GPU for every chunk with data inside KeepRadius
        struct LightResult
        {
            glm::ivec3                      coord;
            std::shared_ptr<const Chunk>    source;     // what it was built from
            std::shared_ptr<const LightMap> lightMap;
        };

        std::shared_ptr<const LightMap> BuildLightMap(const ChunkNeighbourhood& nb, const glm::ivec3& coord);  // runs on a worker
        NearestQueue lightQueue;                 // chunks waiting for a worker
        std::deque<glm::ivec3>  lightUploads;    // chunks with a light map to send, oldest first
        std::vector<glm::ivec3> failedLightUploads; // light buffer full: retried when the centre moves
        void QueueForLighting(const glm::ivec3& coord);  // does nothing unless it needs light
        void ScheduleLighting();
        void DrainLit();
        void UploadLightMaps();

        //uploading
        std::deque<glm::ivec3>  readyToUpload;   // meshed chunks, oldest first
        std::vector<glm::ivec3> failedUploads;   // no room on the GPU: retried when the centre moves
        void UploadMeshed();

        int                    generatingInFlight = 0;
        int                    meshingInFlight = 0;
        int                    lightingInFlight = 0;

        static inline const unsigned WORKERS = std::max(1u, std::thread::hardware_concurrency() - 1);
        const int   MAX_MESH_IN_FLIGHT = WORKERS *2;
        const int   MAX_GEN_IN_FLIGHT = WORKERS *2;
        const int   MAX_LIGHT_IN_FLIGHT = WORKERS *2;

        // Meshing pauses while this many are in flight or waiting to upload, so
        // meshes can't pile up faster than they reach the GPU.
        const int   MAX_MESH_BACKLOG = std::max(64, MAX_MESH_IN_FLIGHT * 2);

        static constexpr int   MAX_UPLOADS_PER_FRAME = 4;   // chunks with geometry
        static constexpr int   MAX_LIGHT_UPLOADS_PER_FRAME = 1024;  // uniform ones are 4 bytes each
        static constexpr int   MAX_DENSE_LIGHT_UPLOADS_PER_FRAME = 32; // 64 KiB each

        ResultQueue<GenResult>  genResults; //generation results output from workers
        ResultQueue<MeshResult> meshResults; // mesh results output from workers
        ResultQueue<LightResult> lightResults; // light maps output from workers
        ThreadPool              pool{ WORKERS };  // keep LAST

};




#endif