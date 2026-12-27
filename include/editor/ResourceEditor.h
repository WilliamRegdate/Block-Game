#ifndef RESOURCE_EDITOR
#define RESOURCE_EDITOR

#include <string>
#include <vector>

#include "ResourceController.h"

// A ResourceController that can also browse the resource folders and edit
// entities.json and material files. Only the entity editor needs this; the game
// itself can use the plain ResourceController, which only loads. Because it
// derives from ResourceController, it can be passed anywhere one is expected.
class ResourceEditor : public ResourceController
{
    public:
        ResourceEditor(Renderer& renderer);
        // ---- entities.json ----
        std::vector<std::string> ListEntityIDs();
        // Replaces the entry with the same "id", or appends a new one. Other
        // keys in an existing entry and every other entry are left untouched.
        bool SaveBlueprint(const EntityBlueprint& blueprint);

        // ---- asset discovery (for pickers) ----
        std::vector<std::string> ListMeshIDs();      // folders in models/ containing model.gltf
        std::vector<std::string> ListMaterialIDs();  // files in materials/, without ".json"
        std::vector<std::string> ListTextureFiles(); // image files under textures/, relative to TextureDir()

        // ---- materials/<id>.json ----
        bool GetMaterialBlueprint(const std::string& ID, MaterialBlueprint& out);
        // Creates or updates the file (and any folders in the id). Empty paths
        // are removed from it; other keys are left untouched.
        // Note: a new material is picked up straight away, but one that is already
        // registered keeps its old textures until the program restarts. So do new
        // image files, which have to be packed into the atlas.
        bool SaveMaterialBlueprint(const MaterialBlueprint& material);

        std::string TextureDir() const { return resourcePath + texturedir; }  // "../resources/textures/"

    private:
        const std::string texturedir = "textures/";
};

#endif