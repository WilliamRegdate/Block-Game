#include "world/BlockLoader.h"

#include <iostream>
#include <utility>

#include "ResourceJson.h"

using json = nlohmann::json;
using ResourceJson::ReadJsonFile;
using ResourceJson::StringField;

bool BlockLoader::Load(const std::string& filePath, BlockBlueprint& block, std::vector<std::string>& textures)
{
    json root;
    if (!ReadJsonFile(filePath, root) || !root.is_object())
    {
        std::cerr << "Block file missing or invalid: " << filePath << std::endl;
        return false;
    }

    if (!root.contains("id") || !root["id"].is_number_unsigned())
    {
        std::cerr << "Block file has no \"id\": " << filePath << std::endl;
        return false;
    }
    block.id   = root["id"].get<uint32_t>();
    block.name = StringField(root, "name");

    textures.clear();
    if (root.contains("textureIDs") && root["textureIDs"].is_array())
        for (const auto& entry : root["textureIDs"])
            textures.push_back(entry.is_string() ? entry.get<std::string>() : std::string());

    const std::pair<const char*, uint32_t*> faces[] = {
        { "x_plus", &block.mat_x_plus }, { "x_minus", &block.mat_x_minus },
        { "y_plus", &block.mat_y_plus }, { "y_minus", &block.mat_y_minus },
        { "z_plus", &block.mat_z_plus }, { "z_minus", &block.mat_z_minus },
    };
    for (const auto& [key, index] : faces)
    {
        if (!root.contains(key) || !root[key].is_number_unsigned() || root[key].get<uint32_t>() >= textures.size())
        {
            std::cerr << "Block file has a bad \"" << key << "\": " << filePath << std::endl;
            return false;
        }
        *index = root[key].get<uint32_t>();
    }
    if (root.contains("light") && root["light"].is_array() && root["light"].size() == 3)
    {
        block.light.SetLight(
            root["light"][0].get<uint8_t>(),
            root["light"][1].get<uint8_t>(),
            root["light"][2].get<uint8_t>(),
            0
        );
    }
            
    return true;
}
