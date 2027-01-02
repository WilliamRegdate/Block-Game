#ifndef HEIGHTMAP_H
#define HEIGHTMAP_H

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <unordered_map>

#include "Chunk.h"
#include "WorldGenerator.h"

// The highest solid block of every (x, z) column, shared by all the chunks stacked in it.
//
// A column starts as the generator's surface and from then on only block edits change it.
// Changed columns are saved, and the saved file wins over the generator.
class HeightMap
{
public:
    static constexpr int SIZE = Chunk::SIZE;
    using Heights = std::array<int16_t, SIZE * SIZE>;   // world y: 2048 bytes

    static int Index(int x, int z) { return x + SIZE * z; }     // 0..SIZE-1

    // Any thread. The column from memory, its file, or the generator.
    std::shared_ptr<const Heights> Load(int chunkX, int chunkZ, const WorldGenerator& generator)
    {
        const uint64_t key = Key(chunkX, chunkZ);
        {
            std::lock_guard lock(m_mutex);
            if (auto it = m_columns.find(key); it != m_columns.end())
                return it->second.heights;
        }

        auto heights = std::make_shared<Heights>();
        if (!Read(PathFor(chunkX, chunkZ), *heights))
        {
            for (int x = 0; x < SIZE; ++x)
            for (int z = 0; z < SIZE; ++z)
                (*heights)[Index(x, z)] = static_cast<int16_t>(std::clamp(
                    generator.HeightAt(chunkX * SIZE + x, chunkZ * SIZE + z), INT16_MIN + 0, INT16_MAX + 0));
        }

        std::lock_guard lock(m_mutex);
        return m_columns.try_emplace(key, Column{ std::move(heights) }).first->second.heights;
    }

    // A chunk of this column is now loaded: keep the column in memory while it is.
    void Acquire(int chunkX, int chunkZ, const std::shared_ptr<const Heights>& loaded)
    {
        std::lock_guard lock(m_mutex);
        ++m_columns.try_emplace(Key(chunkX, chunkZ), Column{ loaded }).first->second.chunks;
    }

    // One of its chunks was unloaded. The last one out saves and forgets the column.
    void Release(int chunkX, int chunkZ)
    {
        std::lock_guard lock(m_mutex);
        const auto it = m_columns.find(Key(chunkX, chunkZ));
        if (it == m_columns.end() || --it->second.chunks > 0) return;

        if (!it->second.dirty || Write(chunkX, chunkZ, *it->second.heights))
            m_columns.erase(it);
    }

    // Snapshot for a worker: never modified once handed out. Null if the column isn't loaded.
    std::shared_ptr<const Heights> Get(int chunkX, int chunkZ) const
    {
        std::lock_guard lock(m_mutex);
        const auto it = m_columns.find(Key(chunkX, chunkZ));
        return it == m_columns.end() ? nullptr : it->second.heights;
    }

    // Changes one column height, given in world x and z.
    void Set(int x, int z, int height)
    {
        std::lock_guard lock(m_mutex);
        const auto it = m_columns.find(Key(x >> 5, z >> 5));
        if (it == m_columns.end()) return;

        auto copy = std::make_shared<Heights>(*it->second.heights);     // workers keep the old one
        (*copy)[Index(x & (SIZE - 1), z & (SIZE - 1))] = static_cast<int16_t>(height);
        it->second.heights = std::move(copy);
        it->second.dirty = true;
    }

    // Writes the column if an edit has changed it. Call when its chunks are saved.
    void Save(int chunkX, int chunkZ)
    {
        std::lock_guard lock(m_mutex);
        const auto it = m_columns.find(Key(chunkX, chunkZ));
        if (it != m_columns.end() && it->second.dirty && Write(chunkX, chunkZ, *it->second.heights))
            it->second.dirty = false;
    }

private:
    struct Column
    {
        std::shared_ptr<const Heights> heights;
        int  chunks = 0;        // loaded chunks using it
        bool dirty  = false;    // differs from what's on disk
    };

    static constexpr const char* DIRECTORY = "world/heights";

    static uint64_t Key(int x, int z)
    {
        return (static_cast<uint64_t>(static_cast<uint32_t>(x)) << 32) | static_cast<uint32_t>(z);
    }

    static std::filesystem::path PathFor(int x, int z)
    {
        return std::filesystem::path(DIRECTORY) / (std::to_string(x) + "_" + std::to_string(z) + ".hgt");
    }

    static bool Read(const std::filesystem::path& path, Heights& out)
    {
        std::ifstream file(path, std::ios::binary);
        return file && file.read(reinterpret_cast<char*>(out.data()), sizeof(Heights));
    }

    static bool Write(int x, int z, const Heights& heights)
    {
        std::error_code ec;
        std::filesystem::create_directories(DIRECTORY, ec);

        const std::filesystem::path path = PathFor(x, z);
        std::filesystem::path temp = path;
        temp += ".tmp";
        {
            std::ofstream file(temp, std::ios::binary | std::ios::trunc);
            if (!file || !file.write(reinterpret_cast<const char*>(heights.data()), sizeof(Heights)))
                return false;
        }
        std::filesystem::rename(temp, path, ec);
        return !ec;
    }

    mutable std::mutex m_mutex;
    std::unordered_map<uint64_t, Column> m_columns;
};

#endif
