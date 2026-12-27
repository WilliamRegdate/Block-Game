#include "MaterialLoader.h"

#include <iostream>

#include "ResourceJson.h"

using json = nlohmann::json;
using ResourceJson::ReadJsonFile;
using ResourceJson::StringField;

bool MaterialLoader::Load(const std::string& filePath, MaterialBlueprint& out)
{
    json root;
    if (!ReadJsonFile(filePath, root) || !root.is_object())
    {
        std::cerr << "Material file missing or invalid: " << filePath << std::endl;
        return false;
    }

    out.albedoPath =   StringField(root, "albedoPath");
    out.normalPath =   StringField(root, "normalPath");
    out.emissivePath = StringField(root, "emissivePath");
    return true;
}
