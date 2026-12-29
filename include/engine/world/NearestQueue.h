#ifndef NEAREST_QUEUE_H
#define NEAREST_QUEUE_H

#include <algorithm>
#include <cstdint>
#include <vector>
#include <glm/glm.hpp>

// Chunk coordinates, handed out nearest to the centre first. A binary heap, so
// adding one doesn't mean re-sorting the lot.
class NearestQueue
{
    public:
        bool Empty() const { return m_heap.empty(); }

        void Push(const glm::ivec3& chunk)
        {
            m_heap.push_back({ DistanceSq(chunk), chunk });
            std::push_heap(m_heap.begin(), m_heap.end(), Farther);
        }

        // only call when not Empty()
        glm::ivec3 Pop()
        {
            std::pop_heap(m_heap.begin(), m_heap.end(), Farther);
            const glm::ivec3 chunk = m_heap.back().chunk;
            m_heap.pop_back();
            return chunk;
        }

        // Re-orders around a new centre, dropping whatever keep(chunk, distanceSq) rejects.
        // Costs as much as what's waiting, which is nothing once the world has loaded.
        template <typename Keep>
        void Recentre(const glm::ivec3& center, Keep&& keep)
        {
            m_center = center;
            size_t kept = 0;
            for (const Item& item : m_heap)
            {
                const int64_t distanceSq = DistanceSq(item.chunk);
                if (keep(item.chunk, distanceSq))
                    m_heap[kept++] = { distanceSq, item.chunk };
            }
            m_heap.resize(kept);
            std::make_heap(m_heap.begin(), m_heap.end(), Farther);
        }

    private:
        struct Item { int64_t distanceSq; glm::ivec3 chunk; };

        static bool Farther(const Item& a, const Item& b) { return a.distanceSq > b.distanceSq; }

        int64_t DistanceSq(const glm::ivec3& chunk) const
        {
            const int64_t x = chunk.x - m_center.x, y = chunk.y - m_center.y, z = chunk.z - m_center.z;
            return x * x + y * y + z * z;
        }

        std::vector<Item> m_heap;
        glm::ivec3        m_center{ 0 };
};

#endif
