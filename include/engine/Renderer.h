#ifndef RENDERER_H
#define RENDERER_H

#include<glad/glad.h>
#include<glm/glm.hpp>
#include<memory>
#include<vector>
#include<cstdint>
#include <array>
#include <cmath>
#include <glm/gtc/constants.hpp>

#include "VisualInstance.h"
#include "Allocator.h"
#include "RenderManager.h"
#include "RenderTypes.h"
#include "Shader.h"
#include "Camera.h"
#include "world/ChunkMeshes.h"




class Renderer
{
    public:
        Renderer(Camera* camera);   // was Renderer(); you wanted the constructor to take a camera
        ~Renderer();

        void Init();
        void Shutdown();

        void SetCamera(Camera* camera) { m_camera = camera; }
        void Resize(int w, int h);          // call at startup and from the window resize callback


        // ---------------- Materials ----------------
        bool           LoadAtlas(const AtlasData& atlas);
        MaterialHandle RegisterMaterial(const MaterialDescriptor& material); // MISSING_MATERIAL if full

        // ---------------- Entities ----------------
        bool         AddInstance(VisualInstance& instance);
        void         UpdateInstance(VisualInstance& instance);
        void         RemoveInstance(VisualInstance& instance);

        // ---------------- Chunks ----------------

        bool SetChunkMesh(const glm::ivec3& chunkCoord, RenderLayer layer, const ChunkMeshData& mesh);
        void RemoveChunkMesh(const glm::ivec3& chunkCoord, RenderLayer layer);
        void RemoveChunk(const glm::ivec3& chunkCoord);   // every mesh layer, and the light

        // Uploads or replaces a chunk's light; it doesn't need a mesh. False if the
        // light buffer is full: try again after other chunks are removed.
        bool SetChunkLight(const glm::ivec3& chunkCoord, const LightMap& light);
        void RemoveChunkLight(const glm::ivec3& chunkCoord);
        uint32_t LightSlotsUsed() const;

        // All chunks with a mesh or light must be within `radius` chunks of one centre
        // (see ChunkRing). Changing it removes every chunk mesh and all light.
        void SetChunkRadius(int radius);
        uint32_t ChunkPageCount() const;

        // ---------------- Per-frame ----------------
        void Render();

        void SetTimeOfDay(float t) { m_timeOfDay = t - std::floor(t); }   // 0..1
        glm::vec3 GetSunDirection() const;                                // unit vector pointing TOWARD the sun

    protected:

        void FlushDirty();          // push DirtyTracker's entries to their GPU buffers
        void CullPass();            // dispatch compute cull -> visible-index buffers
        void DrawSky();
        void DrawStatic();          // bind static pipeline, issue multidraw indirect
        void DrawAnimated();        // bind animated pipeline, issue multidraw indirect
        void DrawChunks();          // bind the chunk pipeline, issue multidraw indirect
        void DrawPostProcess();     // post processiong render pass

        void UploadCameraMatrix(Shader& shader);

        void BuildDrawLists();
        void BuildChunkDrawList();  // one command per chunk that has a mesh; only does work when m_chunkListDirty

        void DrawChunkRange(uint32_t first, uint32_t count);
        void ResizeChunkLists();    // command buffers, to match the number of ring slots

    private:
        static constexpr float kNear = 0.1f;
        static constexpr float kFar  = 5000.0f;

        // ---------------- Bookkeeping ----------------

        std::unique_ptr<Shader>        m_staticShader; // shader program for the static entity draws
        std::unique_ptr<Shader>        m_animatedShader; // shader program for skinned entity draws
        std::unique_ptr<Shader>        m_chunkShader; // shader program for chunk draws

        std::unique_ptr<RenderManager> m_renderManager;
        std::unique_ptr<Allocator>     m_allocator;

        std::unique_ptr<VAO>           m_staticVAO;
        std::unique_ptr<IndirectBuffer> m_staticIndirect;      // DrawIndexedIndirectCommand[maxMeshTypes], indexed by mesh descriptor slot
        std::unique_ptr<SSBO>          m_staticVisibleIndices; // uint32 instance slots, maxEntities long
        uint32_t                       m_staticDrawCount = 0;  // commands to issue; set by whatever fills the buffers

        std::unique_ptr<VAO>           m_animatedVAO;
        std::unique_ptr<IndirectBuffer> m_animatedIndirect;      // DrawIndexedIndirectCommand[maxMeshTypes], indexed by mesh descriptor slot
        std::unique_ptr<SSBO>          m_animatedVisibleIndices; // uint32 instance slots, maxEntities long
        uint32_t                       m_animatedDrawCount = 0;  // commands to issue; set by whatever fills the buffers

        std::vector<std::unique_ptr<VAO>> m_chunkVAOs; // one per chunk page
        std::unique_ptr<IndirectBuffer> m_chunkIndirect;      // DrawIndexedIndirectCommand per ring slot, one per drawn chunk, packed from index 0
        std::unique_ptr<SSBO>          m_chunkVisibleIndices; // uint32 chunk instance slot per command; entry i belongs to command i

        // A run of commands that can go in one multi-draw: same layer, same page.
        struct ChunkBatch
        {
            uint32_t page;
            uint32_t first;
            uint32_t count;
        };
        std::array<std::vector<ChunkBatch>, RENDER_LAYER_COUNT> m_chunkBatches;
        glm::vec3 m_lastSortPos{ 0.0f };
        std::vector<std::pair<float, const ChunkTracker*>> m_sortScratch;

        Camera* m_camera = nullptr;

        std::vector<DrawIndexedIndirectCommand> m_staticCommands;  // CPU copy, maxMeshTypes long
        std::vector<uint32_t>                   m_staticCursor;    // scratch, maxMeshTypes long
        std::vector<uint32_t>                   m_staticVisible;   // CPU copy, maxEntities long

        std::vector<DrawIndexedIndirectCommand> m_animatedCommands;  // CPU copy, maxMeshTypes long
        std::vector<uint32_t>                   m_animatedCursor;    // scratch, maxMeshTypes long
        std::vector<uint32_t>                   m_animatedVisible;   // CPU copy, maxEntities long

        std::vector<DrawIndexedIndirectCommand> m_chunkCommands;  // CPU copy, one per ring slot
        std::vector<uint32_t>                   m_chunkVisible;   // CPU copy, one per ring slot

        bool                                    m_listsDirty = true;
        bool                                    m_chunkListDirty = true; // set by Add/Update/RemoveChunk

        struct DirtyInstance
        {
            bool         skinned;
            uint32_t     slot;
            InstanceData data;
        };

        std::vector<VisualInstance*> m_dirtyInstances;  // marked by UpdateEntity, may contain duplicates
        std::vector<DirtyInstance> m_dirtyStaging;  // scratch, reused every frame
        std::vector<InstanceData>  m_runScratch;    // scratch, reused every frame


        //simple sky shader pass
        std::unique_ptr<Shader> m_skyShader;
        std::unique_ptr<VAO>    m_skyVAO;       // empty VAO: core profile needs one even with no attributes
        float m_timeOfDay = 0.25f;              // 0 = sunrise, 0.25 = noon, 0.5 = sunset, 0.75 = midnight

        // ---------------- SSAO ----------------
        void CreateTargets(int w, int h);
        void DestroyTargets();
        void InitSSAO();

        GLuint m_sceneFBO   = 0, m_sceneColor = 0, m_sceneDepth = 0;
        GLuint m_ssaoFBO    = 0, m_ssaoTex    = 0;
        int    m_width = 0, m_height = 0;

        std::unique_ptr<Shader> m_ssaoShader;
        std::unique_ptr<SSBO> m_kernelSSBO;

        float m_aoRadius   = 0.5f;   // world units (blocks)
        float m_aoBias     = 0.03f;
        float m_aoStrength = 0.9f;

        // ---------------- Bloom + godrays ----------------
        void InitPostFX();
        void ShutdownPostFX();
        void DrawBloom();
        void DrawGodrays();
        void DrawComposite();

        static constexpr int kBloomLevels = 6;

        GLuint m_godrayFBO = 0, m_godrayTex = 0;
        std::array<GLuint, kBloomLevels>     m_bloomFBO{};
        std::array<GLuint, kBloomLevels>     m_bloomTex{};
        std::array<glm::ivec2, kBloomLevels> m_bloomSize{};

        std::unique_ptr<Shader> m_bloomShader;
        std::unique_ptr<Shader> m_godrayShader;
        std::unique_ptr<Shader> m_compositeShader;

        float m_bloomThreshold  = 0.65f;
        float m_bloomKnee       = 0.1f;
        float m_bloomStrength   = 0.72f;
        float m_godrayIntensity = 1.0f;
};


#endif