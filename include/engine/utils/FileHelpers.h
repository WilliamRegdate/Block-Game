
#pragma once

#include <cstdio>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace fh
{

    inline std::string get_file_contents(const char* filename)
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
    inline bool fileExists(const std::string& fileName)
    {
        std::ifstream infile(fileName);
        return infile.good();
    }
}