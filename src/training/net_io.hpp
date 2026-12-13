#pragma once

#include "feature_transformer.hpp"
#include "dense_network.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

namespace nnue {

// File layout AXNN int32 version then FEATURE_COUNT ACCUMULATOR_SIZE DENSE_INPUT HIDDEN_SIZE
inline bool saveNet(const std::string& path, const FeatureTransformer& ft, const DenseNetwork& dense) {
    const std::string tmp = path + ".tmp";   // write to a temp file first a crash midsave keeps the old file
    {
        std::ofstream os(tmp, std::ios::binary);
        if (!os) return false;
        const char magic[4] = {'A', 'X', 'N', 'N'};
        const int32_t header[5] = {1, FEATURE_COUNT, ACCUMULATOR_SIZE, DENSE_INPUT, HIDDEN_SIZE};
        os.write(magic, 4);
        os.write(reinterpret_cast<const char*>(header), sizeof(header));
        ft.save(os);
        dense.save(os);
        if (!os.good()) return false;
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);   // replaces an existing file
    return !ec;
}

inline bool loadNet(const std::string& path, FeatureTransformer& ft, DenseNetwork& dense) {
    std::ifstream is(path, std::ios::binary);
    if (!is) return false;
    char magic[4];
    int32_t header[5];
    is.read(magic, 4);
    is.read(reinterpret_cast<char*>(header), sizeof(header));
    if (!is || magic[0] != 'A' || magic[1] != 'X' || magic[2] != 'N' || magic[3] != 'N') return false;
    if (header[0] != 1 || 
        header[1] != FEATURE_COUNT || 
        header[2] != ACCUMULATOR_SIZE ||
        header[3] != DENSE_INPUT || 
        header[4] != HIDDEN_SIZE) return false;
    ft.load(is);//retrieve in same order as writing
    dense.load(is);
    return is.good();
}

}  // namespace nnue