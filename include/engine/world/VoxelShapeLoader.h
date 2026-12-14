#ifndef VOXELSHAPELOADER_H
#define VOXELSHAPELOADER_H

#include <json/json.h>
using json = nlohmann::json;

#include "VoxelTypes.h"
#include "Chunk.h"

//Loads voxel shapes from a file.
class VoxelShapeloader
{
    public:
        static VoxelType LoadShape(const char* path);
};

#endif