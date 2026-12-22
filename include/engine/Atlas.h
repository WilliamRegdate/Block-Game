#ifndef ATLAS_H
#define ATLAS_H

#include <cstdint>
#include <glm/glm.hpp>
#include <vector>
#include <string>
#include <unordered_map>

struct AtlasEntry
{
    glm::vec2 corner;   // normalized UV of top-left of the texture (padding excluded)
    glm::vec2 size;     // normalized UV size
    uint32_t atlasLayer;
};

class AtlasLibrary
{
    public:
        void BuildAtlas(const char *texturePath, const char *outputPath, uint32_t atlasSize);

        std::unordered_map<std::string, uint32_t> indexMap;
        std::vector<AtlasEntry> entries;
};

#endif