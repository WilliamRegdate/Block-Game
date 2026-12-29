#include <algorithm>
#include <chrono>
#include <cmath>
#include <random>

#include "Renderer.h"
#include "world/ChunkHelpers.h"

// ---------------- File-local GL helpers ----------------

// Uniform location in whichever program is currently active.
static GLint Loc(const char* name)
{
    GLint program = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    return glGetUniformLocation(static_cast<GLuint>(program), name);
}

static void BindTex(int unit, GLuint tex)
{
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, tex);
}

static void MakeTex(GLuint& tex, int w, int h, GLint internal, GLenum fmt, GLenum type, GLint filter)
{
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, internal, w, h, 0, fmt, type, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

// Framebuffer with one colour texture. Leaves the framebuffer bound.
static void MakeTarget(GLuint& fbo, GLuint& tex, int w, int h,
                       GLint internal, GLenum fmt, GLenum type, GLint filter)
{
    MakeTex(tex, w, h, internal, fmt, type, filter);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
}

Renderer::Renderer(Camera* camera)
    : m_camera(camera)
{
    Init();
}

Renderer::~Renderer()
{
    Shutdown();
}

void Renderer::Init()
{
    //setup config
    RenderConfig config;
    config.staticVertexCapacityBytes  = 64 * 1024 * 1024;
    config.staticIndexCapacityBytes   = 32 * 1024 * 1024;
    config.skinnedVertexCapacityBytes = 32 * 1024 * 1024;
    config.skinnedIndexCapacityBytes  = 16 * 1024 * 1024;
    config.poseBufferCapacityBytes    = 16 * 1024 * 1024;
    config.maxEntities  = 65536;
    config.maxMeshTypes = 1024;
    config.maxMaterials = 600;

    // Chunk geometry comes in pages, created as needed. Per page: 2M vertices (16 MiB),
    // 3M indices (12 MiB, the 1.5 indices per vertex that quads use) and one material
    // per triangle (4 MiB), so 32 MiB a page and up to 1 GiB in all.
    config.chunkPages.vertices = 2 * 1024 * 1024;
    config.chunkPages.indices  = 3 * 1024 * 1024;
    config.chunkPages.maxPages = 32;

    // WorldManager changes this to suit its render distance.
    config.chunkRadius = 17;

    config.maxAtlasEntries = 4096;

    config.maxAnimations = 1024;

    // Manager first: the Allocator keeps a pointer to it.
    m_renderManager = std::make_unique<RenderManager>();
    m_allocator     = std::make_unique<Allocator>(config, m_renderManager.get());

    // Slot 0, so anything with an unknown material shows up magenta.
    m_allocator->AddMaterial(MaterialDescriptor{});

    // setup shaders
    m_staticShader = std::make_unique<Shader>("../resources/shaders/static.vert", "../resources/shaders/static.frag");
    m_animatedShader = std::make_unique<Shader>("../resources/shaders/skinned.vert", "../resources/shaders/skinned.frag");
    m_chunkShader = std::make_unique<Shader>("../resources/shaders/chunk.vert", "../resources/shaders/chunk.frag");

    m_staticIndirect       = std::make_unique<IndirectBuffer>(config.maxMeshTypes * sizeof(DrawIndexedIndirectCommand));
    m_staticVisibleIndices = std::make_unique<SSBO>(config.maxEntities * sizeof(uint32_t));
    m_staticVAO            = std::make_unique<VAO>();

    m_animatedIndirect     = std::make_unique<IndirectBuffer>(config.maxMeshTypes * sizeof(DrawIndexedIndirectCommand));
    m_animatedVisibleIndices = std::make_unique<SSBO>(config.maxEntities * sizeof(uint32_t));
    m_animatedVAO            = std::make_unique<VAO>();

    // Sized by ResizeChunkLists below. The VAOs are made per page, as pages appear.
    m_chunkIndirect       = std::make_unique<IndirectBuffer>(0);
    m_chunkVisibleIndices = std::make_unique<SSBO>(0);
    ResizeChunkLists();

    VBO& staticVbo = m_allocator->StaticVBO();
    GLsizeiptr staticStride = sizeof(StaticVertex);

    m_staticVAO->LinkAttrib(staticVbo, 0, 3, GL_FLOAT,staticStride, (void*)offsetof(StaticVertex, position));
    m_staticVAO->LinkAttrib(staticVbo, 1, 3, GL_FLOAT,staticStride, (void*)offsetof(StaticVertex, normal));
    m_staticVAO->LinkAttrib(staticVbo, 2, 2, GL_FLOAT,staticStride, (void*)offsetof(StaticVertex, uv));
    m_staticVAO->LinkAttrib(*m_staticVisibleIndices, 3, 1, GL_UNSIGNED_INT,sizeof(uint32_t), (void*)0, 1);

    // The element buffer binding is VAO state, and LinkAttrib doesn't set it.
    m_staticVAO->Bind();
    m_allocator->StaticEBO().Bind();
    m_staticVAO->Unbind();   // unbind the VAO first, so EBO::Unbind() can't clear this binding

    m_staticCommands.assign(config.maxMeshTypes, DrawIndexedIndirectCommand{});
    m_staticCursor.assign(config.maxMeshTypes, 0);
    m_staticVisible.assign(config.maxEntities, 0);

    VBO& animatedVbo = m_allocator->AnimatedVBO();
    GLsizeiptr animatedStride = sizeof(SkinnedVertex);

    m_animatedVAO->LinkAttrib(animatedVbo, 0, 3, GL_FLOAT,animatedStride, (void*)offsetof(SkinnedVertex, position));
    m_animatedVAO->LinkAttrib(animatedVbo, 1, 3, GL_FLOAT,animatedStride, (void*)offsetof(SkinnedVertex, normal));
    m_animatedVAO->LinkAttrib(animatedVbo, 2, 2, GL_FLOAT,animatedStride, (void*)offsetof(SkinnedVertex, uv));
    m_animatedVAO->LinkAttrib(animatedVbo, 3, 4, GL_UNSIGNED_INT,animatedStride, (void*)offsetof(SkinnedVertex, boneIndices));
    m_animatedVAO->LinkAttrib(animatedVbo, 4, 4, GL_FLOAT,animatedStride, (void*)offsetof(SkinnedVertex, boneWeights));
    m_animatedVAO->LinkAttrib(*m_animatedVisibleIndices, 5, 1, GL_UNSIGNED_INT,sizeof(uint32_t), (void*)0, 1);

    m_animatedVAO->Bind();
    m_allocator->AnimatedEBO().Bind();
    m_animatedVAO->Unbind();

    m_animatedCommands.assign(config.maxMeshTypes, DrawIndexedIndirectCommand{});
    m_animatedCursor.assign(config.maxMeshTypes, 0);
    m_animatedVisible.assign(config.maxEntities, 0);


    m_skyShader = std::make_unique<Shader>("../resources/shaders/sky.vert", "../resources/shaders/sky.frag");
    m_skyVAO    = std::make_unique<VAO>();  

    // SSAO shaders + noise texture. Needs m_skyVAO (reused as the empty VAO for fullscreen passes).
    InitSSAO();
    InitPostFX();

    // A fresh GL context's viewport is the window's framebuffer size, so use it to create the
    // offscreen targets now. Call Resize() again later if the window can change size.
    GLint vp[4];
    glGetIntegerv(GL_VIEWPORT, vp);
    Resize(vp[2], vp[3]);
}

void Renderer::Shutdown()
{
    if (m_allocator)
        m_allocator->Shutdown(); // delete GL objects while the context is still alive

    if (m_staticVAO)            m_staticVAO->Delete();
    if (m_staticIndirect)       m_staticIndirect->Delete();
    if (m_staticVisibleIndices) m_staticVisibleIndices->Delete();

    if (m_animatedVAO)            m_animatedVAO->Delete();
    if (m_animatedIndirect)       m_animatedIndirect->Delete();
    if (m_animatedVisibleIndices) m_animatedVisibleIndices->Delete();

    for (auto& vao : m_chunkVAOs) vao->Delete();
    m_chunkVAOs.clear();
    if (m_chunkIndirect)       m_chunkIndirect->Delete();
    if (m_chunkVisibleIndices) m_chunkVisibleIndices->Delete();


    // Allocator before manager, since the allocator points at the manager.
    m_allocator.reset();
    m_renderManager.reset();

    //free shaders
    if (m_staticShader)
        m_staticShader->Delete();
    if (m_animatedShader)
        m_animatedShader->Delete();
    if (m_chunkShader)
        m_chunkShader->Delete();

    if (m_skyVAO)    m_skyVAO->Delete();
    if (m_skyShader) m_skyShader->Delete();

    // SSAO. Each of these is safe to run twice (Shutdown is called from the destructor too).
    DestroyTargets();
    if (m_ssaoShader)      m_ssaoShader->Delete();
    if (m_kernelSSBO) m_kernelSSBO->Delete();
    ShutdownPostFX();
}

// ============================================================
// Materials
// ============================================================

bool Renderer::LoadAtlas(const AtlasData& atlas)
{
    return m_allocator && m_allocator->LoadAtlas(atlas);
}

MaterialHandle Renderer::RegisterMaterial(const MaterialDescriptor& material)
{
    return m_allocator ? m_allocator->AddMaterial(material) : MISSING_MATERIAL;
}

// ============================================================
// Entities
// ============================================================

bool Renderer::AddInstance(VisualInstance& instance)
{
    if (!m_allocator || instance.mesh == nullptr)
        return false;

    const bool meshIsNew = (m_renderManager->GetMesh(instance.mesh->ID) == nullptr);
    std::vector<bool> areAnimationsNew;
    std::vector<BakedAnimationClip*> animations = instance.animationPlayer.GetClips();
    for (unsigned int i = 0; i < animations.size(); i++)
    {
        areAnimationsNew.push_back(m_renderManager->GetAnimation(animations[i]->ID) == nullptr);
    }

    InstanceTracker tracker = m_allocator->Allocate(instance);
    if (!tracker.handle.IsValid())
        return false;

    bool ok = true;
    if (meshIsNew)     ok = ok && m_allocator->UploadMeshData(*instance.mesh);
    for (unsigned int i = 0; i < animations.size(); i++)
    {
        if (areAnimationsNew[i]) ok = ok && m_allocator->UploadAnimationData(*animations[i]);
    }

    ok = ok && m_allocator->UploadInstanceData(instance);

    if (!ok)
    {
        // Deallocate drops the user counts and frees the new mesh,
        // since this entity was their only user.
        m_allocator->Deallocate(instance);
        return false;
    }
    m_listsDirty = true;
    return true;
}

void Renderer::UpdateInstance(VisualInstance& instance)
{
    if (!m_allocator)
        return;
    m_dirtyInstances.push_back(&instance);
}

void Renderer::RemoveInstance(VisualInstance& instance)
{
    if (!m_allocator)
        return;
    m_listsDirty = true;
    m_allocator->Deallocate(instance);
}

// ============================================================
// Chunks
// ============================================================
bool Renderer::SetChunkMesh(const glm::ivec3& coord, RenderLayer layer, const ChunkMeshData& mesh)
{
    if (!m_allocator) return false;

    const uint64_t id  = ChunkCoord::ToID(coord);
    const bool     has = m_renderManager->GetChunk(layer, id) != nullptr;

    if (mesh.indices.empty())
    {
        if (has) { m_allocator->DeallocateChunk(layer, id); m_chunkListDirty = true; }
        return true;
    }

    if (!has)
    {
        if (!m_allocator->AllocateChunk(layer, coord).handle.IsValid())
            return false;
        m_chunkListDirty = true;
    }

    if (!m_allocator->UploadChunkMesh(layer, id, mesh.vertices, mesh.indices, mesh.triangleMaterials))
    {
        if (!has) m_allocator->DeallocateChunk(layer, id);   // nothing half-registered
        return false;
    }
    m_chunkListDirty = true;
    return true;
}

void Renderer::RemoveChunkMesh(const glm::ivec3& coord, RenderLayer layer)
{
    if (!m_allocator) return;
    m_allocator->DeallocateChunk(layer, ChunkCoord::ToID(coord));
    m_chunkListDirty = true;
}

void Renderer::RemoveChunk(const glm::ivec3& coord)
{
    for (size_t l = 0; l < RENDER_LAYER_COUNT; ++l)
        RemoveChunkMesh(coord, static_cast<RenderLayer>(l));
}

void Renderer::SetChunkRadius(int radius)
{
    if (!m_allocator || radius == m_allocator->ChunkRadius())
        return;

    m_allocator->SetChunkRadius(radius);
    ResizeChunkLists();
}

uint32_t Renderer::ChunkPageCount() const
{
    return m_allocator ? m_allocator->Chunks().Count() : 0;
}

void Renderer::ResizeChunkLists()
{
    const uint32_t slots = m_allocator->ChunkSlotCount();

    m_chunkIndirect->Reallocate(static_cast<GLsizeiptr>(slots) * sizeof(DrawIndexedIndirectCommand));
    m_chunkVisibleIndices->Reallocate(static_cast<GLsizeiptr>(slots) * sizeof(uint32_t));
    m_chunkCommands.assign(slots, DrawIndexedIndirectCommand{});
    m_chunkVisible.assign(slots, 0);

    for (auto& batches : m_chunkBatches)
        batches.clear();
    m_chunkListDirty = true;
}

// ChunkVertex is 8 packed bytes, so every attribute is read as unsigned BYTES (a
// GL_UNSIGNED_INT read here would pull 4 bytes per component from the wrong offsets).
// The shader declares them as uint / uint / uvec3 / uvec3, so LinkAttrib must use
// glVertexAttribIPointer for integer types - the float path would convert them.
void Renderer::CreateChunkVAOs()
{
    ChunkPages& pages = m_allocator->Chunks();
    while (m_chunkVAOs.size() < pages.Count())
    {
        const uint32_t page = static_cast<uint32_t>(m_chunkVAOs.size());
        VBO& vbo = pages.Vertices(page);
        const GLsizeiptr stride = sizeof(ChunkVertex);

        auto vao = std::make_unique<VAO>();
        vao->LinkAttrib(vbo, 0, 1, GL_UNSIGNED_BYTE, stride, (void*)offsetof(ChunkVertex, normalLight));
        vao->LinkAttrib(vbo, 1, 1, GL_UNSIGNED_BYTE, stride, (void*)offsetof(ChunkVertex, uvLight));
        vao->LinkAttrib(vbo, 2, 3, GL_UNSIGNED_BYTE, stride, (void*)offsetof(ChunkVertex, position));
        vao->LinkAttrib(vbo, 3, 3, GL_UNSIGNED_BYTE, stride, (void*)offsetof(ChunkVertex, color));
        // Per-instance: the chunk's slot in the chunk instance SSBO. Each command draws one
        // instance, and its baseInstance indexes this list.
        vao->LinkAttrib(*m_chunkVisibleIndices, 4, 1, GL_UNSIGNED_INT, sizeof(uint32_t), (void*)0, 1);

        // The element buffer binding is VAO state, and LinkAttrib doesn't set it.
        vao->Bind();
        pages.Indices(page).Bind();
        vao->Unbind();   // unbind the VAO first, so EBO::Unbind() can't clear this binding

        m_chunkVAOs.push_back(std::move(vao));
    }
}

// ============================================================
// Per-frame
// ============================================================

void Renderer::Render()
{
    // No offscreen targets yet (Resize() hasn't run or got a 0-size viewport).
    if (m_sceneFBO == 0)
        return;

    m_camera->updateMatrix(90, kNear, kFar);
    FlushDirty();// CullPass();

    // Scene goes into the offscreen FBO so SSAO can read its depth.
    glBindFramebuffer(GL_FRAMEBUFFER, m_sceneFBO);
    glViewport(0, 0, m_width, m_height);
    glDepthMask(GL_TRUE);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    DrawSky();
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
    DrawStatic();
    DrawAnimated();
    DrawChunks();

    DrawPostProcess();   // SSAO, bloom, godrays; leaves the default framebuffer bound
}
void Renderer::UploadCameraMatrix(Shader& shader)
{
    if (m_camera == nullptr)
        return;

    shader.SetMat4("viewProjection", m_camera->cameraMatrix);
}

void Renderer::CullPass()    { /* TODO(cull) */ }

glm::vec3 Renderer::GetSunDirection() const
{
    const float a = m_timeOfDay * glm::two_pi<float>();
    return glm::normalize(glm::vec3(std::cos(a), std::sin(a), 0.25f));
}

void Renderer::DrawSky()
{
    if (!m_skyShader || !m_skyVAO || !m_camera)
        return;

    static const auto start = std::chrono::steady_clock::now();
    const float time = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();

    // Sky is a fullscreen triangle drawn first, so it needs no depth test or culling.
    const GLboolean depthWasOn = glIsEnabled(GL_DEPTH_TEST);
    const GLboolean cullWasOn  = glIsEnabled(GL_CULL_FACE);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);

    m_skyShader->Activate();
    m_skyShader->SetMat4("uInvViewProj", glm::inverse(m_camera->cameraMatrix));
    m_skyShader->SetVec3("uSunDir", GetSunDirection());
    m_skyShader->SetFloat("uTime", time);

    m_skyVAO->Bind();
    glDrawArrays(GL_TRIANGLES, 0, 3);
    m_skyVAO->Unbind();

    if (depthWasOn) glEnable(GL_DEPTH_TEST);
    if (cullWasOn)  glEnable(GL_CULL_FACE);
}

void Renderer::DrawStatic()
{
    if (!m_staticShader || !m_allocator || !m_staticVAO || m_staticDrawCount == 0)
        return;

    m_staticShader->Activate();
    UploadCameraMatrix(*m_staticShader);                         // needs the program active

    m_staticShader->SetVec3("uSunDir", GetSunDirection());

    // Shared by every draw - bound once, not per mesh/material.
    m_allocator->StaticInstanceSSBO().BindBase(0);      // layout(std430, binding = 0) in the vert shader
    m_allocator->BindMaterials(1);                      // materials at 1, atlas entries at 5, pages on unit 0

    m_staticVAO->Bind();          // static VBO + EBO + visible-index attribute
    m_staticIndirect->Bind();     // GL_DRAW_INDIRECT_BUFFER is global state, not VAO state

    // One command per mesh type. Each command's baseInstance offsets into the
    // visible-index buffer via the divisor-1 attribute, so the shader never sees it.
    glMultiDrawElementsIndirect(GL_TRIANGLES, GL_UNSIGNED_INT, nullptr,
                                static_cast<GLsizei>(m_staticDrawCount),
                                0); // stride 0 = tightly packed (DrawIndexedIndirectCommand is 20 bytes)

    m_staticIndirect->Unbind();
    m_staticVAO->Unbind();
}

void Renderer::DrawAnimated()
{
    if (!m_animatedShader || !m_allocator || !m_animatedVAO || m_animatedDrawCount == 0)
        return;

    m_animatedShader->Activate();
    UploadCameraMatrix(*m_animatedShader);

    m_animatedShader->SetVec3("uSunDir", GetSunDirection());

    // Shared by every draw - bound once, not per mesh/material.
    m_allocator->AnimatedInstanceSSBO().BindBase(0);      // layout(std430, binding = 0) in the vert shader
    m_allocator->BindMaterials(1);                        // materials at 1, atlas entries at 5, pages on unit 0
    m_allocator->AnimationDescriptorSSBO().BindBase(2);   // layout(std430, binding = 2) in the vert shader
    m_allocator->BonePoseSSBO().BindBase(3);              // layout(std430, binding = 3) in the vert shader

    m_animatedVAO->Bind();
    m_animatedIndirect->Bind();

    // One command per mesh type. Each command's baseInstance offsets into the
    // visible-index buffer via the divisor-1 attribute, so the shader never sees it.
    glMultiDrawElementsIndirect(GL_TRIANGLES, GL_UNSIGNED_INT, nullptr,
                                static_cast<GLsizei>(m_animatedDrawCount),
                                0); // stride 0 = tightly packed (DrawIndexedIndirectCommand is 20 bytes)

    m_animatedIndirect->Unbind();
    m_animatedVAO->Unbind();
}


void Renderer::DrawChunks()
{
    bool anything = false;
    for (const auto& batches : m_chunkBatches) anything = anything || !batches.empty();
    if (!m_chunkShader || !m_allocator || !anything) return;

    CreateChunkVAOs();

    m_chunkShader->Activate();
    UploadCameraMatrix(*m_chunkShader);                         // needs the program active

    m_chunkShader->SetVec3("uSunDir", GetSunDirection());

    // optional fog
    m_chunkShader->SetVec3("uCameraPos", m_camera->position);   // use whatever your Camera calls its position
    m_chunkShader->SetFloat("uFogEnd", 32 * 32 - 32);                 // your view distance in blocks, or less

    m_allocator->ChunkInstanceSSBO().BindBase(0);       // layout(std430, binding = 0) in the vert shader
    m_allocator->BindMaterials(2);                      // materials at 2, atlas entries at 5, pages on unit 0

    m_chunkIndirect->Bind();     // GL_DRAW_INDIRECT_BUFFER is global state, not VAO state

    const GLboolean blendWasOn = glIsEnabled(GL_BLEND);
    const GLboolean cullWasOn  = glIsEnabled(GL_CULL_FACE);

    for (size_t l = 0; l < RENDER_LAYER_COUNT; ++l)
    {
        if (m_chunkBatches[l].empty()) continue;
        const LayerState& s = LAYER_STATE[l];

        if (s.blend) { glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); }
        else         glDisable(GL_BLEND);
        glDepthMask(s.depthWrite ? GL_TRUE : GL_FALSE);
        if (s.cullFaces) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);

        for (const ChunkBatch& batch : m_chunkBatches[l])
        {
            m_chunkVAOs[batch.page]->Bind();   // the page's vertices, indices and the visible-index attribute
            m_allocator->Chunks().Materials(batch.page).BindBase(1); // layout(std430, binding = 1) in the frag shader
            DrawChunkRange(batch.first, batch.count);
        }
    }

    glDepthMask(GL_TRUE);
    if (blendWasOn) glEnable(GL_BLEND);    else glDisable(GL_BLEND);
    if (cullWasOn)  glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);

    m_chunkIndirect->Unbind();
    glBindVertexArray(0);
}

void Renderer::DrawChunkRange(uint32_t first, uint32_t count)
{
    if (count == 0) return;
    glMultiDrawElementsIndirect(GL_TRIANGLES, GL_UNSIGNED_INT,
        reinterpret_cast<const void*>(static_cast<uintptr_t>(first) * sizeof(DrawIndexedIndirectCommand)),
        static_cast<GLsizei>(count), 0);
}

void Renderer::BuildDrawLists()
{
    if (!m_listsDirty || !m_renderManager)
        return;
    m_listsDirty = false;

    std::fill(m_staticCommands.begin(), m_staticCommands.end(), DrawIndexedIndirectCommand{});
    std::fill(m_animatedCommands.begin(), m_animatedCommands.end(), DrawIndexedIndirectCommand{});

    // Pass 1: one command per mesh slot, counting its instances - static and
    // animated entities route into their own command/cursor arrays based on
    // handle.isSkinned, in the same walk rather than two separate full
    // iterations over every entity.
    m_renderManager->ForEachEntity([&](const InstanceTracker& t)
    {
        if (!t.handle.IsValid() || t.meshTracker == nullptr)
            return;

        const MeshHandle& mh = t.meshTracker->handle;
        DrawIndexedIndirectCommand& cmd = t.handle.isSkinned
            ? m_animatedCommands[mh.descriptorRange.start]
            : m_staticCommands[mh.descriptorRange.start];

        if (cmd.instanceCount == 0) // first instance of this mesh: fill the geometry fields
        {
            cmd.indexCount = mh.indexRange.size;
            cmd.firstIndex = mh.indexRange.start;
            cmd.baseVertex = static_cast<int32_t>(mh.vertexRange.start);
        }
        cmd.instanceCount++;
    });

    // Prefix sum: each mesh gets a contiguous run in its own pipeline's
    // visible-index buffer. Static and animated stay independent ranges -
    // they read from different InstanceData SSBOs, so there's no reason
    // for their baseInstance space to overlap or share one counter.
    auto prefixSum = [](std::vector<DrawIndexedIndirectCommand>& commands,
                         std::vector<uint32_t>& cursor) -> std::pair<uint32_t, uint32_t>
    {
        uint32_t total     = 0;
        uint32_t drawCount = 0; // highest used slot + 1, so trailing empty slots aren't submitted
        for (uint32_t i = 0; i < commands.size(); ++i)
        {
            DrawIndexedIndirectCommand& cmd = commands[i];
            cmd.baseInstance = total;
            cursor[i] = total;
            total += cmd.instanceCount;
            if (cmd.instanceCount > 0)
                drawCount = i + 1;
        }
        return { total, drawCount };
    };

    const auto [staticTotal, staticDrawCount]     = prefixSum(m_staticCommands, m_staticCursor);
    const auto [animatedTotal, animatedDrawCount] = prefixSum(m_animatedCommands, m_animatedCursor);

    // Pass 2: write each entity's instance slot into its mesh's run.
    m_renderManager->ForEachEntity([&](const InstanceTracker& t)
    {
        if (!t.handle.IsValid() || t.meshTracker == nullptr)
            return;

        const uint32_t slot = t.meshTracker->handle.descriptorRange.start;
        if (t.handle.isSkinned)
            m_animatedVisible[m_animatedCursor[slot]++] = t.handle.instanceRange.start;
        else
            m_staticVisible[m_staticCursor[slot]++] = t.handle.instanceRange.start;
    });

    m_staticDrawCount   = staticDrawCount;
    m_animatedDrawCount = animatedDrawCount;

    if (staticDrawCount > 0)
    {
        m_staticIndirect->Upload(0, m_staticCommands.data(),
                                 static_cast<GLsizeiptr>(staticDrawCount * sizeof(DrawIndexedIndirectCommand)));
        m_staticVisibleIndices->Upload(0, m_staticVisible.data(),
                                       static_cast<GLsizeiptr>(staticTotal * sizeof(uint32_t)));
    }

    if (animatedDrawCount > 0)
    {
        m_animatedIndirect->Upload(0, m_animatedCommands.data(),
                                   static_cast<GLsizeiptr>(animatedDrawCount * sizeof(DrawIndexedIndirectCommand)));
        m_animatedVisibleIndices->Upload(0, m_animatedVisible.data(),
                                         static_cast<GLsizeiptr>(animatedTotal * sizeof(uint32_t)));
    }
}

// Rebuilds the chunk commands: one per chunk that currently has a mesh, packed from index 0
// with no gaps (chunks with no mesh - empty or not meshed yet - are skipped, not drawn).
// Unlike entities there's no instancing to count, since every chunk is its own mesh, so there's
// no prefix sum: command i simply draws instance i, and m_chunkVisible[i] says which chunk.
//
// Commands are grouped into batches by page. Opaque chunks are sorted by page, giving one
// batch per page. Transparent chunks have to stay back to front, so a new batch starts
// whenever the page changes.
//
// TODO: CHUNK - this is where culling goes. CullPass would filter this list (frustum, then the
// occlusion/face-connectivity work) instead of every chunk with a mesh being added.
void Renderer::BuildChunkDrawList()
{
    if (!m_renderManager || !m_camera) return;

    constexpr float kResortDistance = 8.0f;   // blocks the camera may move before re-sorting
    const glm::vec3 camPos = m_camera->position;
    const bool needResort = !m_chunkBatches[size_t(RenderLayer::Transparent)].empty() &&
                            glm::distance(camPos, m_lastSortPos) > kResortDistance;

    if (!m_chunkListDirty && !needResort) return;
    m_chunkListDirty = false;
    m_lastSortPos    = camPos;

    uint32_t count = 0;
    for (size_t l = 0; l < RENDER_LAYER_COUNT; ++l)
    {
        const bool backToFront = LAYER_STATE[l].sortBackToFront;

        m_sortScratch.clear();
        m_renderManager->ForEachChunk(static_cast<RenderLayer>(l), [&](const ChunkTracker& t)
        {
            if (!t.handle.IsValid() || !t.handle.HasMesh()) return;

            const glm::vec3 d = t.center - camPos;
            const float key = backToFront ? -glm::dot(d, d)                      // farthest first
                                          : static_cast<float>(t.handle.page);   // by page
            m_sortScratch.emplace_back(key, &t);
        });
        std::sort(m_sortScratch.begin(), m_sortScratch.end(),
                  [](const auto& a, const auto& b) { return a.first < b.first; });

        std::vector<ChunkBatch>& batches = m_chunkBatches[l];
        batches.clear();

        for (const auto& entry : m_sortScratch)
        {
            const ChunkHandle& h = entry.second->handle;

            DrawIndexedIndirectCommand& cmd = m_chunkCommands[count];
            cmd.indexCount    = h.indexRange.size;
            cmd.instanceCount = 1;
            cmd.firstIndex    = h.indexRange.start;
            cmd.baseVertex    = static_cast<int32_t>(h.vertexRange.start);
            cmd.baseInstance  = count;               // position in m_chunkVisible, across all layers
            m_chunkVisible[count] = h.instanceRange.start;

            if (batches.empty() || batches.back().page != h.page)
                batches.push_back(ChunkBatch{ h.page, count, 0 });
            ++batches.back().count;
            ++count;
        }
    }

    if (count > 0)
    {
        m_chunkIndirect->Upload(0, m_chunkCommands.data(),
                                static_cast<GLsizeiptr>(count * sizeof(DrawIndexedIndirectCommand)));
        m_chunkVisibleIndices->Upload(0, m_chunkVisible.data(),
                                      static_cast<GLsizeiptr>(count * sizeof(uint32_t)));
    }
}

void Renderer::FlushDirty()
{
    if (m_allocator && !m_dirtyInstances.empty())
    {
        // Build the new InstanceData for everything marked dirty. Entities removed
        // since being marked aren't registered any more, so Build fails and they're skipped.
        m_dirtyStaging.clear();
        for (VisualInstance* e : m_dirtyInstances)
        {
            DirtyInstance d;
            InstanceHandle handle;
            if (!m_allocator->BuildInstanceData(*e, d.data, handle))
                continue;
            d.skinned = handle.isSkinned;
            d.slot    = handle.instanceRange.start;
            m_dirtyStaging.push_back(d);
        }
        m_dirtyInstances.clear();

        // Sort by (pool, slot), then drop duplicates (same entity updated twice).
        auto keyLess = [](const DirtyInstance& a, const DirtyInstance& b)
        {
            return a.skinned != b.skinned ? a.skinned < b.skinned : a.slot < b.slot;
        };
        std::sort(m_dirtyStaging.begin(), m_dirtyStaging.end(), keyLess);
        m_dirtyStaging.erase(
            std::unique(m_dirtyStaging.begin(), m_dirtyStaging.end(),
                [](const DirtyInstance& a, const DirtyInstance& b)
                { return a.skinned == b.skinned && a.slot == b.slot; }),
            m_dirtyStaging.end());

        // One upload per run of consecutive slots in the same pool.
        const size_t n = m_dirtyStaging.size();
        size_t i = 0;
        while (i < n)
        {
            size_t j = i + 1;
            while (j < n &&
                   m_dirtyStaging[j].skinned == m_dirtyStaging[i].skinned &&
                   m_dirtyStaging[j].slot    == m_dirtyStaging[j - 1].slot + 1)
                ++j;

            m_runScratch.clear();
            for (size_t k = i; k < j; ++k)
                m_runScratch.push_back(m_dirtyStaging[k].data);

            m_allocator->UploadInstanceRange(m_dirtyStaging[i].skinned, m_dirtyStaging[i].slot,
                                             m_runScratch.data(), static_cast<uint32_t>(j - i));
            i = j;
        }
    }

    BuildDrawLists();
    BuildChunkDrawList();
}

// ============================================================
// Post processing: setup
// ============================================================

void Renderer::InitSSAO()
{
    m_ssaoShader      = std::make_unique<Shader>("../resources/shaders/post.vert", "../resources/shaders/ssao.frag");

    // 4x4 tile of random rotation angles (0..1), R8. The sample kernel itself lives in ssao.frag.
    std::mt19937 rng(1337);
    std::uniform_real_distribution<float> rnd(0.0f, 1.0f);
    unsigned char noise[16];
    for (auto& n : noise)
        n = static_cast<unsigned char>(rnd(rng) * 255.0f);

    std::vector<glm::vec4> kernel(32);
    std::uniform_real_distribution<float> rnd2(0.0f, 1.0f);
    for (int i = 0; i < 32; ++i)
    {
        glm::vec3 s(rnd2(rng) * 2.0f - 1.0f, rnd2(rng) * 2.0f - 1.0f, rnd2(rng));
        s = glm::normalize(s) * rnd2(rng);
        float scale = float(i) / 32.0f;
        scale = 0.1f + 0.9f * scale * scale;      // lerp(0.1, 1.0, scale^2)
        kernel[i] = glm::vec4(s * scale, 0.0f);
    }
    m_kernelSSBO = std::make_unique<SSBO>(kernel.size() * sizeof(glm::vec4));
    m_kernelSSBO->Upload(0, kernel.data(), kernel.size() * sizeof(glm::vec4));
}

void Renderer::InitPostFX()
{
    const char* vert = "../resources/shaders/post.vert";
    m_bloomShader  = std::make_unique<Shader>(vert, "../resources/shaders/bloom.frag");
    m_godrayShader = std::make_unique<Shader>(vert, "../resources/shaders/godrays.frag");
    m_compositeShader  = std::make_unique<Shader>(vert, "../resources/shaders/composite.frag");
}

void Renderer::ShutdownPostFX()
{
    if (m_bloomShader)  m_bloomShader->Delete();
    if (m_godrayShader) m_godrayShader->Delete();
    if (m_compositeShader)  m_compositeShader->Delete();
}

void Renderer::Resize(int w, int h)
{
    if (w <= 0 || h <= 0 || (w == m_width && h == m_height))
        return;
    CreateTargets(w, h);
}

void Renderer::DestroyTargets()
{
    // glDelete* ignores zeros, so this is safe to run twice.
    const GLuint fbos[] = { m_sceneFBO, m_ssaoFBO, m_godrayFBO };
    const GLuint texs[] = { m_sceneColor, m_sceneDepth, m_ssaoTex, m_godrayTex };
    if (m_sceneFBO)
    {
        glDeleteFramebuffers(3, fbos);
        glDeleteTextures(4, texs);
        glDeleteFramebuffers(kBloomLevels, m_bloomFBO.data());
        glDeleteTextures(kBloomLevels, m_bloomTex.data());
    }
    m_sceneFBO = m_ssaoFBO = m_godrayFBO = 0;
    m_sceneColor = m_sceneDepth = m_ssaoTex = m_godrayTex = 0;
    m_bloomFBO.fill(0);
    m_bloomTex.fill(0);
}

void Renderer::CreateTargets(int w, int h)
{
    DestroyTargets();
    m_width  = w;
    m_height = h;

    // Scene: color + depth texture (the depth texture is what SSAO and godrays read)
    MakeTarget(m_sceneFBO, m_sceneColor, w, h, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR);
    MakeTex(m_sceneDepth, w, h, GL_DEPTH_COMPONENT32F, GL_DEPTH_COMPONENT, GL_FLOAT, GL_NEAREST);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, m_sceneDepth, 0);

    // Raw SSAO output
    MakeTarget(m_ssaoFBO, m_ssaoTex, w, h, GL_R8, GL_RED, GL_UNSIGNED_BYTE, GL_NEAREST);

    // Bloom chain: 1/2, 1/4, 1/8 ...
    glm::ivec2 size(w, h);
    for (int i = 0; i < kBloomLevels; ++i)
    {
        size = glm::max(size / 2, glm::ivec2(1));
        m_bloomSize[i] = size;
        MakeTarget(m_bloomFBO[i], m_bloomTex[i], size.x, size.y, GL_RGBA16F, GL_RGBA, GL_FLOAT, GL_LINEAR);
    }

    // Godrays at half res
    MakeTarget(m_godrayFBO, m_godrayTex, m_bloomSize[0].x, m_bloomSize[0].y,
               GL_RGBA16F, GL_RGBA, GL_FLOAT, GL_LINEAR);

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

// ============================================================
// Post processing: per-frame
// ============================================================

void Renderer::DrawPostProcess()
{
    if (!m_ssaoShader || !m_bloomShader || !m_godrayShader ||
        !m_compositeShader || !m_skyVAO || !m_camera || m_sceneFBO == 0)
        return;

    const GLboolean depthWasOn = glIsEnabled(GL_DEPTH_TEST);
    const GLboolean cullWasOn  = glIsEnabled(GL_CULL_FACE);
    const GLboolean blendWasOn = glIsEnabled(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);

    m_skyVAO->Bind();   // empty VAO; post.vert builds the fullscreen triangle from gl_VertexID

    // --- SSAO ---
    glBindFramebuffer(GL_FRAMEBUFFER, m_ssaoFBO);
    glViewport(0, 0, m_width, m_height);

    m_ssaoShader->Activate();
    m_ssaoShader->SetMat4("uViewProj",    m_camera->cameraMatrix);
    m_ssaoShader->SetMat4("uInvViewProj", glm::inverse(m_camera->cameraMatrix));
    m_ssaoShader->SetVec3("uCameraPos",   m_camera->position);
    m_ssaoShader->SetFloat("uNear",       kNear);
    m_ssaoShader->SetFloat("uFar",        kFar);
    m_ssaoShader->SetFloat("uRadius",     m_aoRadius);
    m_ssaoShader->SetFloat("uBias",       m_aoBias);
    m_ssaoShader->SetFloat("uFadeStart",  60.0f);
    m_ssaoShader->SetFloat("uFadeEnd",    480.0f);
    m_kernelSSBO->BindBase(4);

    BindTex(0, m_sceneDepth);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    DrawBloom();
    DrawGodrays();
    DrawComposite();        // leaves the default framebuffer bound

    m_skyVAO->Unbind();
    glActiveTexture(GL_TEXTURE0);

    if (depthWasOn) glEnable(GL_DEPTH_TEST);
    if (cullWasOn)  glEnable(GL_CULL_FACE);
    if (blendWasOn) glEnable(GL_BLEND); else glDisable(GL_BLEND);
}

void Renderer::DrawBloom()
{
    m_bloomShader->Activate();
    m_bloomShader->SetFloat("uThreshold", m_bloomThreshold);
    m_bloomShader->SetFloat("uKnee",      m_bloomKnee);
    const GLint mode = Loc("uMode");

    // Down
    for (int i = 0; i < kBloomLevels; ++i)
    {
        glBindFramebuffer(GL_FRAMEBUFFER, m_bloomFBO[i]);
        glViewport(0, 0, m_bloomSize[i].x, m_bloomSize[i].y);
        glUniform1i(mode, i == 0 ? 0 : 1);
        BindTex(0, i == 0 ? m_sceneColor : m_bloomTex[i - 1]);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }

    // Up, adding each level onto the next larger one
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glUniform1i(mode, 2);
    for (int i = kBloomLevels - 2; i >= 0; --i)
    {
        glBindFramebuffer(GL_FRAMEBUFFER, m_bloomFBO[i]);
        glViewport(0, 0, m_bloomSize[i].x, m_bloomSize[i].y);
        BindTex(0, m_bloomTex[i + 1]);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    glDisable(GL_BLEND);
    glDisable(GL_BLEND);
}

void Renderer::DrawGodrays()
{
    glBindFramebuffer(GL_FRAMEBUFFER, m_godrayFBO);
    glViewport(0, 0, m_bloomSize[0].x, m_bloomSize[0].y);

    const glm::vec3 sun  = GetSunDirection();
    const glm::vec4 clip = m_camera->cameraMatrix * glm::vec4(sun, 0.0f);

    // Fade out as the sun sets or moves behind the camera.
    const float fade = glm::smoothstep(0.0f, 0.3f, clip.w)
                     * glm::smoothstep(-0.05f, 0.15f, sun.y);
    if (fade <= 0.0f)
    {
        const float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
        glClearBufferfv(GL_COLOR, 0, black);   // composite.frag still samples this texture
        return;
    }

    const glm::vec2 sunUV = glm::vec2(clip.x, clip.y) / clip.w * 0.5f + 0.5f;
    const glm::vec3 color = glm::mix(glm::vec3(1.0f, 0.5f, 0.25f), glm::vec3(1.0f, 0.93f, 0.8f),
                                     glm::smoothstep(0.0f, 0.4f, sun.y));

    m_godrayShader->Activate();
    glUniform2f(Loc("uSunUV"), sunUV.x, sunUV.y);
    m_godrayShader->SetVec3("uSunColor",   color);
    m_godrayShader->SetFloat("uIntensity", m_godrayIntensity * fade);
    m_godrayShader->SetFloat("uAspect",    float(m_width) / float(m_height));
    m_godrayShader->SetFloat("uDensity",   0.9f);
    m_godrayShader->SetFloat("uDecay",     0.97f);
    m_godrayShader->SetFloat("uSunRadius", 0.3f);

    BindTex(0, m_sceneDepth);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

void Renderer::DrawComposite()
{
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, m_width, m_height);

    m_compositeShader->Activate();
    m_compositeShader->SetFloat("uAOStrength", m_aoStrength);
    m_compositeShader->SetFloat("uNear", kNear);
    m_compositeShader->SetFloat("uFar",  kFar);
    // Divided by the level count because the upsample sums every level.
    m_compositeShader->SetFloat("uBloomStrength", m_bloomStrength / float(kBloomLevels));
    // uTonemap is left at its default (false): the scene is LDR.

    BindTex(0, m_sceneColor);
    BindTex(1, m_ssaoTex);
    BindTex(2, m_sceneDepth);
    BindTex(3, m_bloomTex[0]);
    BindTex(4, m_godrayTex);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}