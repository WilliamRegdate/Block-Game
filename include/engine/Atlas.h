#ifndef ATLAS_H
#define ATLAS_H

#include <string>
#include <unordered_map>

#include "AtlasData.h"

// Packs every image under a folder into atlas pages. No OpenGL in here.
class AtlasLibrary
{
    public:
        // Keys are paths relative to textureDir, e.g. "blocks/stone.png".
        // False if the folder is missing or everything doesn't fit in maxPages.
        bool Build(const std::string& textureDir, uint32_t pageSize = 2048, uint32_t maxPages = 8);

        // Index into Data().entries. ATLAS_MISSING (and a log line) if there is no such texture.
        uint32_t Find(const std::string& key) const;

        const AtlasData& Data() const { return data; }

        // Drops the pixels once they're on the GPU. Find still works.
        void ReleasePixels();

        // Optional, for looking at the result: 0.png, 1.png, ... Call before ReleasePixels.
        bool WriteDebugImages(const std::string& outputDir) const;

    private:
        AtlasData data;
        std::unordered_map<std::string, uint32_t> indexMap;
};

#endif
