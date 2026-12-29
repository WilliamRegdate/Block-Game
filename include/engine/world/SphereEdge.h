#ifndef SPHERE_EDGE_H
#define SPHERE_EDGE_H

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <glm/glm.hpp>

// Calls fn for every chunk within `radius` of `center` that is NOT within `radius`
// of `*other`. With other == nullptr it visits the whole sphere.
//
// When the centre moves from A to B:
//   chunks that came into range:  ForEachInSphereButNot(B, &A, ...)
//   chunks that dropped out:      ForEachInSphereButNot(A, &B, ...)
//
// Each sphere is a set of columns along z, so only the ends of the columns that
// differ are visited, not the inside.
template <typename Fn>
void ForEachInSphereButNot(const glm::ivec3& center, const glm::ivec3* other, int radius, Fn&& fn)
{
    const int radiusSq = radius * radius;
    auto halfHeight = [](int rest) { return static_cast<int>(std::sqrt(static_cast<double>(rest))); };

    for (int x = -radius; x <= radius; ++x)
    for (int y = -radius; y <= radius; ++y)
    {
        const int rest = radiusSq - x * x - y * y;
        if (rest < 0)
            continue;

        glm::ivec3 chunk(center.x + x, center.y + y, 0);
        int       first = center.z - halfHeight(rest);
        const int last  = center.z + halfHeight(rest);

        if (other)
        {
            const int ox = chunk.x - other->x;
            const int oy = chunk.y - other->y;
            // the range checks also stop the squares overflowing after a long teleport
            if (std::abs(ox) <= radius && std::abs(oy) <= radius && ox * ox + oy * oy <= radiusSq)
            {
                const int half = halfHeight(radiusSq - ox * ox - oy * oy);

                // the part of this column below the other sphere...
                for (chunk.z = first; chunk.z <= std::min(last, other->z - half - 1); ++chunk.z)
                    fn(chunk);
                // ...then carry on above it
                first = std::max(first, other->z + half + 1);
            }
        }

        for (chunk.z = first; chunk.z <= last; ++chunk.z)
            fn(chunk);
    }
}

#endif
