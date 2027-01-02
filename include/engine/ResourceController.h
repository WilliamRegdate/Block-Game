#ifndef RESOURCE_CONTROLLER
#define RESOURCE_CONTROLLER

#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "Entity/Entity.h"
#include "MeshLoader.h"
#include "MaterialLoader.h"
#include "world/BlockLoader.h"
#include "Renderer.h"
#include "Atlas.h"

// One entry of entities.json. Only ids are stored, so swapping a mesh or
// material is just changing a string.
struct EntityBlueprint
{
    std::string id;
    std::string meshID;      // folder name under models/ (holds model.gltf)
    std::string materialID;  // a file in materials/, without ".json"
};

//takes care of resource storing and loading.
//materials
//animaitons
//meshes
//
// On construction it builds the texture atlas, hands it to the renderer, and
// loads every block; other materials
// are loaded the first time they are asked for, so it needs a live OpenGL context.
//
// This class only LOADS. Editing entities.json and material files lives in the
// derived ResourceEditor, which the entity editor uses.
class ResourceController
{
    public:
        explicit ResourceController(Renderer& renderer);
        // virtual: ResourceEditor derives from this
        virtual ~ResourceController();

        //loads an entity and links / loads its resources from a json file
        Entity LoadEntity(std::string ID, bool& failed);

        // Builds an entity straight from a blueprint (loading/caching its mesh
        // and material) without reading entities.json. LoadEntity uses this.
        Entity CreateEntity(const EntityBlueprint& blueprint, bool& failed);

        // Reads one entry of entities.json. False (and logs) if it isn't there.
        bool GetBlueprint(const std::string& ID, EntityBlueprint& out);

        std::string EntityFilePath() const { return resourcePath + entityPath; }
        std::string MaterialFilePath(const std::string& name) const { return resourcePath + materialPath + name + ".json"; }

        Mesh* GetMesh(uint32_t ID);

        // Handle for materials/<name>.json, loading it the first time.
        // MISSING_MATERIAL (magenta) if there's no such file.
        MaterialHandle GetMaterial(const std::string& name);

        // nullptr if there's no such block. Read-only, so mesh worker threads can
        // call it: every block is loaded in the constructor.
        const BlockBlueprint* GetBlock(uint32_t ID) const;

    protected:

        // protected so the derived editing class can find the same files
        const std::string resourcePath = "../resources/";
        const std::string entityPath = "blueprints/entities.json";
        const std::string modeldir = "models/";
        const std::string materialPath = "materials/";
        const std::string texturePath = "textures/";
        const std::string blockPath = "blocks/";

    private:

        MaterialLoader materialLoader;
        MeshLoader meshLoader;
        BlockLoader blockLoader;

        Renderer& renderer;
        AtlasLibrary atlas; // where each texture is; the pixels live on the GPU

        //resource containers
        std::unordered_map<uint32_t, Mesh*> meshContainer;
        std::unordered_map<uint32_t, BakedAnimationClip> animationContainer;
        std::unordered_map<std::string, MaterialHandle> materials;   // by name
        std::vector<std::optional<BlockBlueprint>> blocks;           // indexed by block ID

        bool AddMesh(Mesh* mesh);

        void LoadAtlas();
        void LoadBlocks();

        // The material a block's texture name refers to: materials/<name>.json if
        // there is one, otherwise textures/blocks/<name>.png.
        MaterialHandle BlockMaterial(const std::string& name);

        // Atlas entry for a material map; NO_TEXTURE if the path is empty.
        uint32_t TextureIndex(const std::string& path) const;
        MaterialHandle Register(const std::string& name, const MaterialDescriptor& descriptor);
};

#endif
