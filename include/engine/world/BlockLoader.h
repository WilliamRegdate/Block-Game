#ifndef BLOCKLOADER_H
#define BLOCKLOADER_H

#include <string>
#include <vector>

#include "Block.h"

class BlockLoader
{
    public:
        // Reads one block file. False (and logs) if it's unreadable, has no id,
        // or a face points outside "textureIDs".
        bool Load(const std::string& filePath, BlockBlueprint& block, std::vector<std::string>& textures);
};

#endif
