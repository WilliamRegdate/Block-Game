#include "VoxelShapeLoader.h"
#include <cmath>
#include <fstream>
#include <iostream>

namespace
{
    constexpr uint8_t N = Voxel::PRECISION;

    std::string get_file_contents(const char* filename)
    {
        std::FILE* fp = std::fopen(filename, "rb");
        if (!fp)
            throw std::runtime_error(std::string("Could not open file: ") + filename);

        std::string contents;
        std::fseek(fp, 0, SEEK_END);
        contents.resize(static_cast<size_t>(std::ftell(fp)));
        std::rewind(fp);
        std::fread(&contents[0], 1, contents.size(), fp);
        std::fclose(fp);
        return contents;
    }
    bool fileExists(const std::string& fileName)
    {
        std::ifstream infile(fileName);
        return infile.good();
    }

    // "y+" -> FACE_Y_POS etc. Returns false for anything unrecognised (including sloped faces).
    bool ParseDir(const json& j, uint8_t& flag, int& axis, bool& positive)
    {
        if (!j.is_string()) return false;
        const std::string s = j.get<std::string>();
        if (s.size() != 2) return false;

        switch (s[0]) { case 'x': axis = 0; break; case 'y': axis = 1; break; case 'z': axis = 2; break; default: return false; }
        if (s[1] != '+' && s[1] != '-') return false;
        positive = (s[1] == '+');

        static const uint8_t flags[3][2] = {
            { FACE_X_NEG, FACE_X_POS }, { FACE_Y_NEG, FACE_Y_POS }, { FACE_Z_NEG, FACE_Z_POS } };
        flag = flags[axis][positive];
        return true;
    }

    glm::ivec2 AutoUV(uint8_t dir, const glm::ivec3& p)
    {
        switch (dir)
        {
            case FACE_X_POS: return { N - p.z, p.y };
            case FACE_X_NEG: return { p.z,     p.y };
            case FACE_Y_POS: return { p.x,     N - p.z };
            case FACE_Y_NEG: return { p.x,     p.z };
            case FACE_Z_NEG: return { N - p.x, p.y };
            default:         return { p.x,     p.y };     // Z+
        }
    }

    // Derives the cull flags from the geometry.
    //  CULLABLE: every vertex lies on the block boundary on the face's axis (a neighbour can hide it).
    //  CULL:     cullable AND the face covers the whole N x N square, measured by AREA, so a half
    //            triangle with a full bounding box doesn't wrongly hide its neighbour.
    void Classify(VoxelFace& f, int axis, bool positive)
    {
        const int boundary = positive ? N : 0;
        for (const ChunkVertex& v : f.vertices)
            if (int(v.position[axis]) != boundary)
                return;                                   // not flush: neither flag

        f.cullingFlags |= FACE_CULLABLE;

        const int a = (axis + 1) % 3, b = (axis + 2) % 3;
        float area = 0.0f;
        for (size_t i = 0; i + 2 < f.indices.size(); i += 3)
        {
            const glm::vec2 p0(f.vertices[f.indices[i    ]].position[a], f.vertices[f.indices[i    ]].position[b]);
            const glm::vec2 p1(f.vertices[f.indices[i + 1]].position[a], f.vertices[f.indices[i + 1]].position[b]);
            const glm::vec2 p2(f.vertices[f.indices[i + 2]].position[a], f.vertices[f.indices[i + 2]].position[b]);
            const glm::vec2 u = p1 - p0, v = p2 - p0;
            area += 0.5f * std::abs(u.x * v.y - u.y * v.x);
        }
        if (std::abs(area - float(N * N)) < 0.001f)
            f.cullingFlags |= FACE_CULL;
    }

    bool InGrid(const glm::ivec3& p)
    {
        return p.x >= 0 && p.y >= 0 && p.z >= 0 && p.x <= N && p.y <= N && p.z <= N;
    }

    VoxelFace BuildFace(uint8_t flag, int axis, bool positive, const std::vector<glm::ivec3>& pts, const std::vector<int>& idx)
    {
        //create face object, calculate its uvs
        VoxelFace face;
        for (const glm::ivec3& p : pts)
        {
            glm::ivec2 uv = AutoUV(flag, p);
            uv /= Voxel::PRECISION;
            ChunkVertex v{};
            v.position = glm::u8vec3(p);
            v.SetUV(uint8_t(uv.x), uint8_t(uv.y));
            v.color = glm::u8vec3(255);
            face.vertices.push_back(v);
        }
        for (int i : idx)
        {
            face.indices.push_back(static_cast<decltype(face.indices)::value_type>(i));
        }

        face.cullingFlags = flag;
        Classify(face, axis, positive);
        return face;
    }

    // Box corners: per axis, 0 = low bound, 1 = high bound. Same winding as the hand-written cube.
    struct DirDef { uint8_t flag; int axis; bool positive; glm::ivec3 corner[4]; };
    const DirDef BOX_DIRS[6] =
    {
        { FACE_X_POS, 0, true,  {{1,0,1},{1,0,0},{1,1,0},{1,1,1}} },
        { FACE_X_NEG, 0, false, {{0,0,0},{0,0,1},{0,1,1},{0,1,0}} },
        { FACE_Y_POS, 1, true,  {{0,1,0},{0,1,1},{1,1,1},{1,1,0}} },
        { FACE_Y_NEG, 1, false, {{0,0,1},{0,0,0},{1,0,0},{1,0,1}} },
        { FACE_Z_NEG, 2, false, {{1,0,0},{0,0,0},{0,1,0},{1,1,0}} },
        { FACE_Z_POS, 2, true,  {{0,0,1},{1,0,1},{1,1,1},{0,1,1}} },
    };
}

VoxelType VoxelShapeloader::LoadShape(const char* filePath)
{

    VoxelType shape;
    if (!fileExists(filePath))
    {
        std::cerr << "Shape file not found: " << filePath << std::endl;
        return VoxelType();
    }

    json JSON = json::parse(get_file_contents(filePath), nullptr, false);
    if (JSON.is_discarded() || !JSON.is_object())
    {
        std::cerr << "Shape file is not valid JSON: " << filePath << std::endl;
        return VoxelType();
    }
    if (!JSON.contains("faces") && !JSON.contains("boxes"))
    {
        std::cerr << "Shape file has neither \"faces\" nor \"boxes\": " << filePath << std::endl;
        return VoxelType();
    }

    // ---- boxes: [[min],[max]] -> six faces each ----
    if (JSON.contains("boxes"))
    {
        for (const json& b : JSON["boxes"])
        {
            const glm::ivec3 lo(b[0][0], b[0][1], b[0][2]);
            const glm::ivec3 hi(b[1][0], b[1][1], b[1][2]);
            if (!InGrid(lo) || !InGrid(hi) || lo.x >= hi.x || lo.y >= hi.y || lo.z >= hi.z)
            {
                std::cerr << filePath << ": invalid box skipped\n";
                continue;
            }

            for (const DirDef& d : BOX_DIRS)
            {
                std::vector<glm::ivec3> pts;
                for (int i = 0; i < 4; ++i)
                {
                    glm::ivec3 p;
                    for (int a = 0; a < 3; ++a)
                        p[a] = d.corner[i][a] ? hi[a] : lo[a];
                    pts.push_back(p);
                }
                shape.faces.push_back(BuildFace(d.flag, d.axis, d.positive, pts, { 0, 1, 2, 0, 2, 3 }));
            }
        }
    }

    // ---- faces: { dir, texture, vertices, indices } ----
    if (JSON.contains("faces"))
    {
        for (const json& f : JSON["faces"])
        {
            uint8_t flag; int axis; bool positive;
            if (!f.contains("dir") || !ParseDir(f["dir"], flag, axis, positive))
            {
                std::cerr << filePath << ": face with missing or non-axis \"dir\" skipped\n";
                continue;
            }

            // which of the block's six textures this face uses; defaults to its own direction
            uint8_t texFlag = flag; int ta; bool tp;
            if (f.contains("texture") && !ParseDir(f["texture"], texFlag, ta, tp))
                texFlag = flag;

            std::vector<glm::ivec3> pts;
            bool ok = true;
            for (const json& v : f["vertices"])
            {
                const glm::ivec3 p(int(std::lround(v[0].get<double>())),
                                   int(std::lround(v[1].get<double>())),
                                   int(std::lround(v[2].get<double>())));
                if (!InGrid(p)) ok = false;
                pts.push_back(p);
            }

            std::vector<int> idx;
            if (f.contains("indices"))
                idx = f["indices"].get<std::vector<int>>();
            else if (pts.size() == 4)
                idx = { 0, 1, 2, 0, 2, 3 };
            else if (pts.size() == 3)
                idx = { 0, 1, 2 };

            for (int i : idx)
                if (i < 0 || i >= int(pts.size())) ok = false;

            if (!ok || idx.size() < 3 || idx.size() % 3 != 0)
            {
                std::cerr << filePath << ": malformed face skipped\n";
                continue;
            }
            shape.faces.push_back(BuildFace(flag, axis, positive, pts, idx));
        }
    }

    return shape;
}