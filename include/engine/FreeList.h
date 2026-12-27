#ifndef FREE_LIST_H
#define FREE_LIST_H

// Range allocation inside a fixed-size buffer. Counts elements, not bytes, and
// has no GL dependency. Used by the Allocator and by ChunkPages.

#include <algorithm>
#include <cstdint>
#include <vector>

struct EmptySlot
{
    uint32_t start;
    uint32_t size;
};

constexpr uint32_t INVALID_RANGE = 0xFFFFFFFFu;

inline void SeedSlots(std::vector<EmptySlot>& slots, uint32_t count)
{
    if (count > 0)
        slots.push_back(EmptySlot{ 0, count });
}

// First-fit. Returns the start of a free range of `size` elements,
// or INVALID_RANGE if no free range is big enough.
inline uint32_t AllocRange(std::vector<EmptySlot>& slots, uint32_t size)
{
    for (size_t i = 0; i < slots.size(); ++i)
    {
        if (slots[i].size < size)
            continue;

        const uint32_t start = slots[i].start;
        slots[i].start += size;
        slots[i].size  -= size;

        if (slots[i].size == 0)
            slots.erase(slots.begin() + i);
        return start;
    }
    return INVALID_RANGE;
}

// Returns a range to the free list, keeping the list sorted by start
// and merging with any free neighbours so space doesn't fragment.
inline void FreeRange(std::vector<EmptySlot>& slots, uint32_t start, uint32_t size)
{
    auto it = std::lower_bound(slots.begin(), slots.end(), start,
        [](const EmptySlot& s, uint32_t value) { return s.start < value; });

    const size_t i = static_cast<size_t>(it - slots.begin());
    slots.insert(it, EmptySlot{ start, size });

    // merge with the slot after
    if (i + 1 < slots.size() && slots[i].start + slots[i].size == slots[i + 1].start)
    {
        slots[i].size += slots[i + 1].size;
        slots.erase(slots.begin() + i + 1);
    }

    // merge with the slot before
    if (i > 0 && slots[i - 1].start + slots[i - 1].size == slots[i].start)
    {
        slots[i - 1].size += slots[i].size;
        slots.erase(slots.begin() + i);
    }
}

#endif
