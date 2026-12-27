#include "ResourceController.h"

#include <algorithm>
#include <filesystem>
#include <functional>
#include <iostream>

#include "ResourceJson.h"

using json = nlohmann::json;
using ResourceJson::ReadJsonFile;
using ResourceJson::StringField;

namespace
{
    uint32_t Hash(const char* string)
    {
        return static_cast<uint32_t>(std::hash<std::string>{}(string));
    }
}

ResourceController::ResourceController(Renderer &renderer)
    : renderer(renderer)
{
    LoadAtlas();
    LoadBlocks();
}

ResourceController::~ResourceController()
{
    for (auto& mesh : meshContainer)
    {
        delete(mesh.second);
    }
}

// ============================================================
// Entities
// ============================================================

Entity ResourceController::LoadEntity(std::string ID, bool& failed)
{
    EntityBlueprint blueprint;
    if (!GetBlueprint(ID, blueprint))
    {
        failed = true;
        return Entity();
    }
    return CreateEntity(blueprint, failed);
}

Entity ResourceController::CreateEntity(const EntityBlueprint& blueprint, bool& failed)
{
    failed = false;

    Entity entity;

    //load/ find model
    const std::string meshFile = resourcePath + modeldir + blueprint.meshID + "/model.gltf";
    Mesh* mesh = GetMesh(Hash(meshFile.c_str()));
    if (mesh == nullptr)
    {
        mesh = meshLoader.Load(meshFile.c_str());
        if (mesh == nullptr)
        {
            std::cerr << "EntityLoader: mesh failed to load: " << meshFile << "\n";
            failed = true;
            return Entity();
        }
        //register the mesh
        AddMesh(mesh);
    }
    entity.instance.mesh = mesh;

    //load/ find material (an unknown one is logged and drawn magenta)
    entity.instance.material = GetMaterial(blueprint.materialID);

    //load animation clips from mesh
    if (mesh->isSkinned)
    {
        SkinnedMesh* skinned = static_cast<SkinnedMesh*>(mesh);
        for (auto& clip : skinned->animations)
        {
            entity.instance.animationPlayer.AddClip(clip.name, &clip);
        }
    }

    entity.transform = Transform();
    entity.instance.ID = Hash(blueprint.id.c_str());
    return entity;
}

bool ResourceController::GetBlueprint(const std::string& ID, EntityBlueprint& out)
{
    json root;
    if (!ReadJsonFile(EntityFilePath(), root))
    {
        std::cerr << "EntityLoader: could not read " << EntityFilePath() << "\n";
        return false;
    }

    if (!root.contains("entities") || !root["entities"].is_array())
    {
        std::cerr << "EntityLoader: no \"entities\" array in " << EntityFilePath() << "\n";
        return false;
    }

    for (const auto& entry : root["entities"])
    {
        if (StringField(entry, "id") != ID)
            continue;

        out.id         = ID;
        out.meshID     = StringField(entry, "meshID");
        out.materialID = StringField(entry, "materialID");
        return true;
    }

    std::cerr << "EntityLoader: no entity blueprint found with id: " << ID << "\n";
    return false;
}

// ============================================================
// Containers
// ============================================================

Mesh* ResourceController::GetMesh(uint32_t ID)
{
    auto it = meshContainer.find(ID);
    return it != meshContainer.end() ? it->second : nullptr;
}
// ============================================================
// Atlas, materials and blocks
// ============================================================

void ResourceController::LoadAtlas()
{
    if (!atlas.Build(resourcePath + texturePath) || !renderer.LoadAtlas(atlas.Data()))
        std::cerr << "ResourceController: no texture atlas, nothing will be textured\n";
    atlas.ReleasePixels();
}

uint32_t ResourceController::TextureIndex(const std::string& path) const
{
    return path.empty() ? NO_TEXTURE : atlas.Find(path);
}

MaterialHandle ResourceController::Register(const std::string& name, const MaterialDescriptor& descriptor)
{
    const MaterialHandle handle = renderer.RegisterMaterial(descriptor);
    materials.emplace(name, handle);
    return handle;
}

MaterialHandle ResourceController::GetMaterial(const std::string& name)
{
    auto it = materials.find(name);
    if (it != materials.end())
        return it->second;

    // Failures aren't remembered, so a file added while running is still found.
    MaterialBlueprint blueprint;
    if (!materialLoader.Load(MaterialFilePath(name), blueprint))
        return MISSING_MATERIAL;

    MaterialDescriptor descriptor;
    descriptor.albedoTexIndex = TextureIndex(blueprint.albedoPath);
    descriptor.normalTexIndex = TextureIndex(blueprint.normalPath);
    descriptor.emissiveTexIndex    = TextureIndex(blueprint.emissivePath);
    descriptor.flags = (blueprint.albedoPath.empty() ? 0 : MATERIAL_HAS_ALBEDO)
                     | (blueprint.normalPath.empty() ? 0 : MATERIAL_HAS_NORMAL)
                     | (blueprint.emissivePath.empty()    ? 0 : MATERIAL_HAS_ORM);
    return Register(name, descriptor);
}

MaterialHandle ResourceController::BlockMaterial(const std::string& name)
{
    auto it = materials.find(name);
    if (it != materials.end())
        return it->second;

    if (std::filesystem::exists(MaterialFilePath(name)))
        return GetMaterial(name);

    MaterialDescriptor descriptor;
    descriptor.albedoTexIndex = atlas.Find("blocks/" + name + ".png");
    return Register(name, descriptor);
}

void ResourceController::LoadBlocks()
{
    namespace fs = std::filesystem;
    const fs::path folder = resourcePath + blockPath;
    if (!fs::is_directory(folder))
    {
        std::cerr << "ResourceController: no block folder: " << folder << "\n";
        return;
    }

    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(folder))
        if (entry.is_regular_file() && entry.path().extension() == ".json")
            files.push_back(entry.path());
    std::sort(files.begin(), files.end()); // same material slots every run

    constexpr uint32_t MAX_BLOCK_ID = 0xFFFF; // the table is indexed by ID

    for (const fs::path& file : files)
    {
        BlockBlueprint block;
        std::vector<std::string> textures;
        if (!blockLoader.Load(file.string(), block, textures))
            continue;
        if (block.id > MAX_BLOCK_ID)
        {
            std::cerr << "ResourceController: block id too large: " << file << "\n";
            continue;
        }

        std::vector<MaterialHandle> handles;
        for (const std::string& name : textures)
            handles.push_back(BlockMaterial(name));

        // each face is converted exactly once, from "index into textureIDs" to material
        for (uint32_t* face : { &block.mat_x_plus, &block.mat_x_minus, &block.mat_y_plus,
                                &block.mat_y_minus, &block.mat_z_plus, &block.mat_z_minus })
            *face = handles[*face];

        if (block.id >= blocks.size())
            blocks.resize(block.id + 1);
        blocks[block.id] = block;
    }
}

const BlockBlueprint* ResourceController::GetBlock(uint32_t ID) const
{
    return ID < blocks.size() && blocks[ID] ? &*blocks[ID] : nullptr;
}

bool ResourceController::AddMesh(Mesh* mesh)
{
    if (mesh == nullptr) return false;
    auto pair = meshContainer.emplace(mesh->ID, mesh);
    return pair.second;
}
