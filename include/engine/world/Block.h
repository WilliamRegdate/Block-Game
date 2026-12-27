#ifndef BLOCK_H
#define BLOCK_H

#include <cstdint>
#include <string>

//representation of a block type
struct BlockBlueprint
{
    uint32_t id = 0;
    std::string name;

    // One per face. BlockLoader fills these with indices into the file's
    // "textureIDs"; ResourceController swaps them for material handles.
    uint32_t mat_x_plus  = 0;
    uint32_t mat_x_minus = 0;
    uint32_t mat_y_plus  = 0;
    uint32_t mat_y_minus = 0;
    uint32_t mat_z_plus  = 0;
    uint32_t mat_z_minus = 0;
};


#endif
