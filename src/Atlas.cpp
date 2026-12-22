#include "Atlas.h"

#include <stb_image.h>
#include <stb_image_write.h>
#include <json/json.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace
{
    constexpr int PAD = 1; // gutter around every texture to stop bleeding when sampling/mipmapping

    struct Image
    {
        std::string name; // the index map key
        int w = 0, h = 0;
        std::vector<uint8_t> pixels; // RGBA8
    };

    struct Shelf { int y, height, cursorX; };

    struct Page
    {
        std::vector<uint8_t> pixels;
        std::vector<Shelf> shelves;
        int nextShelfY = 0;
    };

    bool IsImageFile(const fs::path &p)
    {
        std::string ext = p.extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return std::tolower(c); });
        return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tga" || ext == ".bmp";
    }

    // true if `path` is `dir` or lives somewhere underneath it
    bool IsInside(const fs::path &path, const fs::path &dir)
    {
        auto [a, b] = std::mismatch(dir.begin(), dir.end(), path.begin(), path.end());
        return a == dir.end();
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

    // Shelf packing. Returns top-left of the padded rect, or false if it doesn't fit on this page.
    bool TryPlace(Page &page, int size, int rw, int rh, int &outX, int &outY)
    {
        for (Shelf &s : page.shelves)
        {
            if (rh <= s.height && s.cursorX + rw <= size)
            {
                outX = s.cursorX;
                outY = s.y;
                s.cursorX += rw;
                return true;
            }
        }
        if (page.nextShelfY + rh <= size && rw <= size)
        {
            page.shelves.push_back({page.nextShelfY, rh, rw});
            outX = 0;
            outY = page.nextShelfY;
            page.nextShelfY += rh;
            return true;
        }
        return false;
    }

    // Copies the image into the page and extrudes its edge pixels into the padding
    void Blit(Page &page, int size, const Image &img, int px, int py)
    {
        for (int y = -PAD; y < img.h + PAD; y++)
        {
            int sy = std::clamp(y, 0, img.h - 1);
            for (int x = -PAD; x < img.w + PAD; x++)
            {
                int sx = std::clamp(x, 0, img.w - 1);
                const uint8_t *src = &img.pixels[((size_t)sy * img.w + sx) * 4];
                uint8_t *dst = &page.pixels[((size_t)(py + PAD + y) * size + (px + PAD + x)) * 4];
                std::copy(src, src + 4, dst);
            }
        }
    }
}

void AtlasLibrary::BuildAtlas(const char *texturePath, const char *outputPath, uint32_t atlasSize)
{
    indexMap.clear();
    entries.clear();

    const int size = (int)atlasSize;
    const fs::path root(texturePath);

    if (!fs::is_directory(root))
        throw std::runtime_error(std::string("Texture path is not a directory: ") + texturePath);

    // If the output folder is inside the texture folder, don't pick up our own atlases
    const fs::path outDir = fs::weakly_canonical(outputPath);

    // 1. recursively collect image files
    std::vector<fs::path> files;
    for (const auto &entry : fs::recursive_directory_iterator(root))
    {
        if (!entry.is_regular_file() || !IsImageFile(entry.path())) continue;
        if (IsInside(fs::weakly_canonical(entry.path()), outDir)) continue;
        files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end()); // directory order is unspecified, sort for reproducible output

    // 2. load images. key = texturePath + subfolders + filename, with '/' separators
    std::vector<Image> images;
    for (const fs::path &p : files)
    {
        Image img;
        const std::string key = p.lexically_normal().generic_string();
        if (!LoadImage(p, key, img)) continue;

        if (img.w + 2 * PAD > size || img.h + 2 * PAD > size)
        {
            std::cerr << "Atlas: " << key << " is larger than the atlas, skipping\n";
            continue;
        }
        images.push_back(std::move(img));
    }

    // 3. sort tallest first (much better shelf packing). stable + name tiebreak keeps it deterministic
    std::sort(images.begin(), images.end(), [](const Image &a, const Image &b) {
        if (a.h != b.h) return a.h > b.h;
        if (a.w != b.w) return a.w > b.w;
        return a.name < b.name;
    });

    // 4. pack, opening a new page only when nothing fits on the existing ones
    std::vector<Page> pages;
    auto newPage = [&]() {
        pages.emplace_back();
        pages.back().pixels.assign((size_t)size * size * 4, 0);
    };

    for (const Image &img : images)
    {
        const int rw = img.w + 2 * PAD;
        const int rh = img.h + 2 * PAD;
        int x = 0, y = 0;
        size_t layer = 0;
        bool placed = false;

        for (; layer < pages.size(); layer++)
        {
            if (TryPlace(pages[layer], size, rw, rh, x, y)) { placed = true; break; }
        }
        if (!placed)
        {
            newPage();
            layer = pages.size() - 1;
            TryPlace(pages[layer], size, rw, rh, x, y); // always succeeds on an empty page
        }

        Blit(pages[layer], size, img, x, y);

        AtlasEntry e;
        e.corner = glm::vec2((float)(x + PAD) / size, (float)(y + PAD) / size);
        e.size = glm::vec2((float)img.w / size, (float)img.h / size);
        e.atlasLayer = (uint32_t)layer;

        indexMap[img.name] = (uint32_t)entries.size();
        entries.push_back(e);
    }

    // 5. write atlases as 0.png, 1.png, ...
    fs::create_directories(outputPath);
    for (size_t i = 0; i < pages.size(); i++)
    {
        const std::string file = (fs::path(outputPath) / (std::to_string(i) + ".png")).string();
        if (!stbi_write_png(file.c_str(), size, size, 4, pages[i].pixels.data(), size * 4))
            std::cerr << "Atlas: failed to write " << file << "\n";
    }

    // 6. write the index map alongside the atlases
    json out = json::object();
    for (const auto &[name, idx] : indexMap)
    {
        const AtlasEntry &e = entries[idx];
        out[name] = {{"index", idx},
                     {"layer", e.atlasLayer},
                     {"corner", {e.corner.x, e.corner.y}},
                     {"size", {e.size.x, e.size.y}}};
    }
    std::ofstream((fs::path(outputPath) / "index.json").string()) << out.dump(2);
}