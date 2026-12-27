#include "Atlas.h"

#include <stb/stb_image.h>
#include <stb/stb_image_write.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <iostream>

namespace fs = std::filesystem;

namespace
{
    constexpr int PAD = static_cast<int>(ATLAS_PADDING);

    struct Image
    {
        std::string name; // the index map key
        int w = 0, h = 0;
        std::vector<uint8_t> pixels; // RGBA8
    };

    struct Shelf { int y, height, cursorX; };

    // Size of the cell an image occupies: the image plus its gutter, rounded up
    // so every cell starts and ends on a multiple of PAD (keeps the mips clean).
    int CellSize(int imageSize)
    {
        return (imageSize + 2 * PAD + PAD - 1) / PAD * PAD;
    }

    bool IsImageFile(const fs::path &p)
    {
        std::string ext = p.extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return std::tolower(c); });
        return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tga" || ext == ".bmp";
    }

    bool LoadImage(const fs::path &path, const std::string &key, Image &img)
    {
        int w, h, n;
        unsigned char *data = stbi_load(path.string().c_str(), &w, &h, &n, 4);
        if (!data)
        {
            std::cerr << "Atlas: failed to load " << path << "\n";
            return false;
        }
        img.name = key;
        img.w = w;
        img.h = h;
        img.pixels.assign(data, data + (size_t)w * h * 4);
        stbi_image_free(data);
        return true;
    }

    Image MissingImage()
    {
        Image img;
        img.w = img.h = 16;
        img.pixels.resize(16 * 16 * 4);
        for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++)
        {
            // small squares, so a model that only uses a corner of its texture still shows magenta
            const bool magenta = ((x / 2 + y / 2) % 2 == 0);
            uint8_t *p = &img.pixels[(size_t)(y * 16 + x) * 4];
            p[0] = magenta ? 255 : 0;
            p[1] = 0;
            p[2] = magenta ? 255 : 0;
            p[3] = 255;
        }
        return img;
    }

    struct Page
    {
        std::vector<Shelf> shelves;
        int nextShelfY = 0;
    };

    // Shelf packing. Returns the top-left of the cell, or false if it doesn't fit on this page.
    bool TryPlace(Page &page, int size, int cw, int ch, int &outX, int &outY)
    {
        for (Shelf &s : page.shelves)
        {
            if (ch <= s.height && s.cursorX + cw <= size)
            {
                outX = s.cursorX;
                outY = s.y;
                s.cursorX += cw;
                return true;
            }
        }
        if (page.nextShelfY + ch <= size && cw <= size)
        {
            page.shelves.push_back({page.nextShelfY, ch, cw});
            outX = 0;
            outY = page.nextShelfY;
            page.nextShelfY += ch;
            return true;
        }
        return false;
    }

    // Copies the image into its cell and extrudes its edge pixels to fill the rest of the cell.
    void Blit(std::vector<uint8_t> &page, int size, const Image &img, int cellX, int cellY)
    {
        const int cw = CellSize(img.w);
        const int ch = CellSize(img.h);
        for (int y = 0; y < ch; y++)
        {
            const int sy = std::clamp(y - PAD, 0, img.h - 1);
            for (int x = 0; x < cw; x++)
            {
                const int sx = std::clamp(x - PAD, 0, img.w - 1);
                const uint8_t *src = &img.pixels[((size_t)sy * img.w + sx) * 4];
                uint8_t *dst = &page[((size_t)(cellY + y) * size + (cellX + x)) * 4];
                std::copy(src, src + 4, dst);
            }
        }
    }
}

bool AtlasLibrary::Build(const std::string &textureDir, uint32_t pageSize, uint32_t maxPages)
{
    data = AtlasData{};
    data.pageSize = pageSize;
    indexMap.clear();

    const int size = (int)pageSize;
    const fs::path root(textureDir);

    if (!fs::is_directory(root))
    {
        std::cerr << "Atlas: texture path is not a directory: " << textureDir << "\n";
        return false;
    }

    // 1. load every image under the folder. key = path relative to it, with '/' separators
    std::vector<Image> images;
    for (const auto &entry : fs::recursive_directory_iterator(root))
    {
        if (!entry.is_regular_file() || !IsImageFile(entry.path())) continue;

        Image img;
        const std::string key = entry.path().lexically_relative(root).generic_string();
        if (!LoadImage(entry.path(), key, img)) continue;

        if (CellSize(img.w) > size || CellSize(img.h) > size)
        {
            std::cerr << "Atlas: " << key << " is larger than the atlas, skipping\n";
            continue;
        }
        images.push_back(std::move(img));
    }

    // 2. tallest first (much better shelf packing). The name tiebreak keeps it
    //    deterministic, since directory order is unspecified.
    std::sort(images.begin(), images.end(), [](const Image &a, const Image &b) {
        if (a.h != b.h) return a.h > b.h;
        if (a.w != b.w) return a.w > b.w;
        return a.name < b.name;
    });

    // The missing texture goes in first so it is always entry ATLAS_MISSING.
    images.insert(images.begin(), MissingImage());

    // 3. pack, opening a new page only when nothing fits on the existing ones
    std::vector<Page> pages;
    for (const Image &img : images)
    {
        const int cw = CellSize(img.w);
        const int ch = CellSize(img.h);
        int x = 0, y = 0;
        size_t layer = 0;

        while (layer < pages.size() && !TryPlace(pages[layer], size, cw, ch, x, y))
            layer++;

        if (layer == pages.size())
        {
            if (pages.size() >= maxPages)
            {
                std::cerr << "Atlas: textures don't fit in " << maxPages << " pages\n";
                return false;
            }
            pages.emplace_back();
            data.pages.emplace_back((size_t)size * size * 4, uint8_t(0));
            if (!TryPlace(pages.back(), size, cw, ch, x, y))
                return false; // only possible if the page is smaller than one cell
        }

        Blit(data.pages[layer], size, img, x, y);

        AtlasEntry e;
        e.corner = glm::vec2((float)(x + PAD) / size, (float)(y + PAD) / size);
        e.size   = glm::vec2((float)img.w / size, (float)img.h / size);
        e.layer  = (uint32_t)layer;

        if (!img.name.empty())
            indexMap[img.name] = (uint32_t)data.entries.size();
        data.entries.push_back(e);
    }
    return true;
}

uint32_t AtlasLibrary::Find(const std::string &key) const
{
    auto it = indexMap.find(key);
    if (it != indexMap.end())
        return it->second;

    std::cerr << "Atlas: no texture \"" << key << "\"\n";
    return ATLAS_MISSING;
}

void AtlasLibrary::ReleasePixels()
{
    data.pages.clear();
    data.pages.shrink_to_fit();
}

bool AtlasLibrary::WriteDebugImages(const std::string &outputDir) const
{
    fs::create_directories(outputDir);
    const int size = (int)data.pageSize;
    bool ok = true;
    for (size_t i = 0; i < data.pages.size(); i++)
    {
        const std::string file = (fs::path(outputDir) / (std::to_string(i) + ".png")).string();
        if (!stbi_write_png(file.c_str(), size, size, 4, data.pages[i].data(), size * 4))
        {
            std::cerr << "Atlas: failed to write " << file << "\n";
            ok = false;
        }
    }
    return ok;
}
