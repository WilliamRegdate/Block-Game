#ifndef MATERIALLOADER_H
#define MATERIALLOADER_H

#include <string>

// One materials/<name>.json file. The name is the file's path under materials/
// without ".json". An empty path means that map is not used (a material can have
// any of the three textures, or none). Texture paths are relative to textures/:
// "chicken.png", "items/pickaxe.png".
struct MaterialBlueprint
{
    std::string id;
    std::string albedoPath;
    std::string normalPath;
    std::string emissivePath;
};

// Reads a material file into a plain struct. Knows nothing about atlases or OpenGL.
class MaterialLoader
{
    public:
        // Fills everything but "id". False (and logs) if the file can't be read.
        bool Load(const std::string& filePath, MaterialBlueprint& out);
};

#endif
