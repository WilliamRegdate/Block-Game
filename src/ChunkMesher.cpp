#include "world/ChunkMesher.h"
#include "world/ChunkNeighbourhood.h"

#include <cstdlib>

namespace
{
    // False for diagonal (sloped) normals.
    bool IsAxisAligned(const glm::ivec3& n)
    {
        return std::abs(n.x) + std::abs(n.y) + std::abs(n.z) == 1;
    }
}

ChunkMesher::ChunkMesher(ResourceController& controller)
    : resourceController(controller)
{
    GetBlockBlueprints();
}

RenderLayer ChunkMesher::LayerFor(const Voxel& voxel)
{
    // Adjust to your VoxelLayer values (0 is air, never meshed).
    switch (voxel.GetLayer())
    {
        case VoxelLayer::Liquid:   // example names
        case VoxelLayer::Transparent:
            return RenderLayer::Transparent;
        default:
            return RenderLayer::Opaque;
    }
}

void ChunkMesher::MeshChunk(const ChunkNeighbourhood& nb, ChunkLayerMeshes& out)
{
    const Chunk& center = nb.Center();
    if (center.IsEmpty())
        return;

    // only the opaque layer is pre-sized; transparent is usually tiny or empty
    ChunkMeshData& opaque = out[size_t(RenderLayer::Opaque)];
    opaque.vertices.reserve(8192);
    opaque.indices.reserve(12288);          // 6 indices per 4 vertices
    opaque.triangleTextures.reserve(4096);

    for (int x = 0; x < 32; x++)
    for (int y = 0; y < 32; y++)
    for (int z = 0; z < 32; z++)
    {
        const Voxel& voxel = center.GetVoxel(x, y, z);
        if (!voxel.IsAir())
            GetVoxelMesh(nb, voxel, glm::uvec3(x, y, z), out);
    }
}

void ChunkMesher::GetVoxelMesh(const ChunkNeighbourhood& nb, const Voxel& voxel,
                               glm::uvec3 position, ChunkLayerMeshes& out)
{
    ChunkMeshData& mesh = out[size_t(LayerFor(voxel))];

    const VoxelType& type = GetVoxelType(voxel);
    const BlockBlueprint* blockType = resourceController.GetOrLoadBlockBlueprint(voxel.ID);

    // the voxel's rotation as an integer matrix, so no rounding is needed per vertex
    const glm::mat3& rot = voxel.GetRotationMat();
    const glm::mat<3, 3, int> turn(glm::ivec3(glm::round(rot[0])),
                                      glm::ivec3(glm::round(rot[1])),
                                      glm::ivec3(glm::round(rot[2])));
    const glm::ivec3 half(Voxel::PRECISION / 2);

    for (const VoxelFace& face : type.faces)
    {
        if (IsSideOccluded(nb, voxel, face, position))
            continue;

        const uint32_t base = static_cast<uint32_t>(mesh.vertices.size());

        const glm::ivec3 localN = face.vertices[0].GetNormal();
        const glm::ivec3 worldN = turn * localN;

        for (size_t i = 0; i < face.vertices.size(); ++i)
        {
            ChunkVertex vertex = face.vertices[i];
            const glm::ivec3 rel = glm::ivec3(vertex.position) - half;   // unrotated

            vertex.position = glm::u8vec3(turn * rel + half + glm::ivec3(position) * int(Voxel::PRECISION));
            vertex.SetNormal(worldN);
            vertex.SetLight(15);

            // plain white; multiply in the base tint here if you add biome tints
            vertex.color = glm::u8vec3(255);

            mesh.vertices.push_back(vertex);
        }

        for (uint8_t idx : face.indices)
            mesh.indices.push_back(base + idx);

        // one texture entry per triangle
        mesh.triangleTextures.insert(mesh.triangleTextures.end(), face.indices.size() / 3,
                                     GetFaceTexture(blockType, face));
    }
}

uint32_t ChunkMesher::GetFaceTexture(const BlockBlueprint* type, const VoxelFace& face)
{
    // Read-only lookup: workers must never trigger a load (cache write = data race).
    // All block types are preloaded on the main thread before meshing starts.
    if (type == nullptr)
        return UINT32_MAX; // TODO: return a reserved "missing texture" layer instead

    switch (face.cullingFlags & FACE_DIR_MASK)
    {
        case FACE_X_POS: return type->tex_x_plus;
        case FACE_X_NEG: return type->tex_x_minus;
        case FACE_Y_POS: return type->tex_y_plus;
        case FACE_Y_NEG: return type->tex_y_minus;
        case FACE_Z_POS: return type->tex_z_plus;
        case FACE_Z_NEG: return type->tex_z_minus;
    }
    return UINT32_MAX;
}

bool ChunkMesher::IsSideOccluded(const ChunkNeighbourhood& nb, const Voxel& voxel,
                                 const VoxelFace& face, glm::ivec3 position)
{
    if (!face.IsCullable())
        return false;

    const glm::ivec3 localDir = face.vertices[0].GetNormal();
    if (!IsAxisAligned(localDir))
        return false;

    const glm::ivec3 offset = glm::ivec3(glm::round(voxel.GetRotationMat() * glm::vec3(localDir)));

    // -1..32 is valid: out-of-chunk lookups are routed to the neighbouring chunk.
    const glm::ivec3 n = position + offset;
    const Voxel& neighbour = nb.GetVoxel(n.x, n.y, n.z);

    if (neighbour.GetLayer() != voxel.GetLayer())
        return false;

    const glm::ivec3 neighbourLocalDir =
        glm::ivec3(glm::round(glm::vec3(-offset) * neighbour.GetRotationMat()));

    return GetVoxelType(neighbour).GetFace(neighbourLocalDir).IsCullFace();
}

const VoxelType& ChunkMesher::GetVoxelType(const Voxel& voxel)
{
    switch (voxel.GetType())
    {
        case 0: return cube;
        case 1: return ramp;
        case 2: return triangleRamp;
    }
    static const VoxelType empty{};   // must outlive the call: we return a reference
    return empty;
}

void ChunkMesher::GetBlockBlueprints()
{
    cube         = VoxelShapeloader::LoadShape("../resources/blueprints/block_shapes/Cube.json");
    ramp         = VoxelShapeloader::LoadShape("../resources/blueprints/block_shapes/Ramp.json");
    triangleRamp = VoxelShapeloader::LoadShape("../resources/blueprints/block_shapes/RampCornerTriangle.json");
}