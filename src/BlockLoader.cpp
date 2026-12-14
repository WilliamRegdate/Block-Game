#include "world/BlockLoader.h"

#include <fstream>
#include <iostream>

#include "utils/FileHelpers.h" 

BlockBlueprint BlockLoader::Load(const char *filePath, std::vector<std::string>& textures)
{
    BlockBlueprint block;
    if (!fh::fileExists(filePath))
    {
        std::cerr << "Materials file not found: " << filePath << std::endl;
        return BlockBlueprint();
    }

    json JSON = json::parse(fh::get_file_contents(filePath));

    if (!JSON.contains("id"))
    {
        std::cerr << "block file has no \"id\": " << filePath << std::endl;
        return BlockBlueprint();
    }

    block.id = JSON["id"];
    block.name = JSON["name"];
    textures.reserve(JSON["textureIDs"].size());
    for (const auto& entry : JSON["textureIDs"])
        textures.push_back(entry);
    block.tex_x_plus = JSON["x_plus"];
    block.tex_x_minus = JSON["x_minus"];
    block.tex_y_plus = JSON["y_plus"];
    block.tex_y_minus = JSON["y_minus"];
    block.tex_z_plus = JSON["z_plus"];
    block.tex_z_minus = JSON["z_minus"];

    return block;
}