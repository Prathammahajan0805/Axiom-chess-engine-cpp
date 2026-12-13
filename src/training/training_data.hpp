#pragma once

#include "features.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace nnue {

struct TrainingSample {
    FeatureSet stmFeatures;
    FeatureSet nstmFeatures;
    float target = 0.0f;
};

constexpr float CP_SCALE = 400.0f;   // target = cp / 400
constexpr int   CP_CLAMP = 1000;     // cp is clamped to this before scaling

inline Color otherColor(Color c) { return c == WHITE ? BLACK : WHITE; }

inline TrainingSample makeSample(const Board& board, int cpStm) {
    TrainingSample s;
    const Color stm = static_cast<Color>(board.sideToMove);
    s.stmFeatures  = extractHalfKP(board, stm);
    s.nstmFeatures = extractHalfKP(board, otherColor(stm));
    s.target = static_cast<float>(std::clamp(cpStm, -CP_CLAMP, CP_CLAMP)) / CP_SCALE;
    return s;
}

inline std::vector<TrainingSample> loadTrainingFile(const std::string& path, size_t maxSamples = 0) {
    std::vector<TrainingSample> out;
    std::ifstream in(path);
    if (!in) { std::cerr << "cannot open " << path << "\n"; return out; }

    Board board;
    std::string line;
    while (std::getline(in, line)) {
        const size_t a = line.find(';');
        if (a == std::string::npos) continue;
        const size_t b = line.find(';', a + 1);
        const std::string fen = line.substr(0, a);
        const int cp = std::atoi(line.substr(a + 1, b == std::string::npos ? std::string::npos : b - a - 1).c_str());

        if (!isValidFEN(fen)) continue;
        board.loadFEN(fen);
        out.push_back(makeSample(board, cp));
        if (maxSamples && out.size() >= maxSamples) break;
    }
    return out;
}

}  // namespace nnue
