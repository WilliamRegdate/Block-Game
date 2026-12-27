#ifndef CHUNKMESHER_H
#define CHUNKMESHER_H

#include <vector>
#include "VoxelTypes.h"
#include "RenderTypes.h"
#include "Chunk.h"
#include "ResourceController.h"
#include "ChunkNeighbourhood.h"
#include "VoxelShapeLoader.h"

#include "ChunkMeshes.h"


class ChunkMesher
{
    public:
        ChunkMesher(ResourceController& controller);
        //turns a chunk into a list of renderable vertices and indices
        void MeshChunk(const ChunkNeighbourhood& nb, ChunkLayerMeshes& out);
    private:
        //gets gets the mesh for all visible faces in this voxel. (indices are relative to the vertex index.)
        // it is permitted for vertices, indices and triangleMaterials to have values in them already
        
        void GetVoxelMesh(const ChunkNeighbourhood& nb, const Voxel& voxel, glm::uvec3 position,
                  ChunkLayerMeshes& out);

        bool IsSideOccluded(const ChunkNeighbourhood& nb, const Voxel& voxel,
                            const VoxelFace& face, glm::ivec3 position);

        MaterialHandle GetFaceMaterial(const BlockBlueprint* type, const VoxelFace& face);
        static RenderLayer LayerFor(const Voxel& voxel);

        //returns the voxels type
        const VoxelType& GetVoxelType(const Voxel&);

        //TODO add the rest of the block types
        void GetBlockBlueprints();
        
        VoxelType cube;

        VoxelType stair;
        VoxelType stairInside;
        VoxelType stairOutside;

        VoxelType ramp;
        VoxelType insideCornerRamp;
        VoxelType outsideCornerRamp;
        VoxelType triangleRamp;

        VoxelType slab;
        VoxelType pillar;

        VoxelType pole;

        VoxelType leaf;

        //1 more to choose
        // panel (glass pane)
        // plant/grass
        //


        //custom?


        

        ResourceController& resourceController;

};


#endif