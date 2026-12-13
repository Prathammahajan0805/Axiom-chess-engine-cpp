#include "nnue/trainer.hpp"
#include <algorithm>
#include <chrono>
#include <numeric>
#include <random>
#include <sstream>
using namespace nnue;

// mirror ranks, swap colours, swap side to move / castling / ep
static std::string flipFEN(const std::string& fen) {
    std::istringstream ss(fen);
    std::string pl, side, cas, ep, rest; ss >> pl >> side >> cas >> ep; std::getline(ss, rest);
    std::vector<std::string> rows; std::string r;
    for (char c : pl) { if (c == '/') { rows.push_back(r); r.clear(); } else r += c; }
    rows.push_back(r);
    std::reverse(rows.begin(), rows.end());
    std::string np;
    for (size_t i = 0; i < rows.size(); i++) {
        for (char c : rows[i]) np += isalpha(c) ? (isupper(c) ? (char)tolower(c) : (char)toupper(c)) : c;
        if (i + 1 < rows.size()) np += '/';
    }
    std::string nc;
    for (char c : cas) nc += c == '-' ? c : (isupper(c) ? (char)tolower(c) : (char)toupper(c));
    std::sort(nc.begin(), nc.end());
    std::string nep = ep;
    if (ep != "-") nep[1] = (ep[1] == '3') ? '6' : '3';
    return np + (side == "w" ? " b " : " w ") + nc + " " + nep + rest;
}

static std::vector<int> sorted(const FeatureSet& f) {
    std::vector<int> v(f.indices.begin(), f.indices.begin() + f.count);
    std::sort(v.begin(), v.end()); return v;
}

int main(int argc, char** argv) {
    const char* path = argc > 1 ? argv[1] : "train.txt";
    float lr = argc > 2 ? std::atof(argv[2]) : 1.0f;
    int epochs = argc > 3 ? std::atoi(argv[3]) : 30;

    // 1) colour-flip symmetry: stm/nstm features of a position == those of its colour-flipped twin
    Board a, b; int bad = 0, n = 0;
    {
        std::ifstream in(path); std::string line;
        while (std::getline(in, line) && n < 2000) {
            std::string fen = line.substr(0, line.find(';'));
            a.loadFEN(fen); b.loadFEN(flipFEN(fen));
            TrainingSample sa = makeSample(a, 0), sb = makeSample(b, 0);
            if (sorted(sa.stmFeatures) != sorted(sb.stmFeatures) || sorted(sa.nstmFeatures) != sorted(sb.nstmFeatures)) {
                if (bad++ < 3) std::printf("MISMATCH %s\n", fen.c_str());
            }
            n++;
        }
    }
    std::printf("symmetry: %d / %d mismatches\n", bad, n);

    // 2) training
    auto data = loadTrainingFile(path);
    std::printf("loaded %zu samples\n", data.size());
    std::mt19937 rng(1); std::shuffle(data.begin(), data.end(), rng);
    size_t nVal = data.size() / 10, nTrain = data.size() - nVal;

    FeatureTransformer ft; DenseNetwork dense; Trainer tr(ft, dense);
    double mean = 0; for (size_t i = 0; i < nTrain; i++) mean += data[i].target; mean /= nTrain;
    double var = 0; for (size_t i = 0; i < nVal; i++) { double e = data[nTrain+i].target - mean; var += 0.5*e*e; } var /= nVal;
    std::printf("baseline (predict train mean) val loss: %.4f   untrained val: %.4f\n", var, tr.evaluateMSE(data, nTrain, data.size()));

    const size_t B = 128;
    for (int e = 1; e <= epochs; e++) {
        float tl = 0; int nb = 0;
        for (size_t i = 0; i < nTrain; i += B) { tl += tr.trainBatch(data, i, std::min(i + B, nTrain), lr); nb++; }
        if (e == 1 || e % 5 == 0 || e == epochs)
            std::printf("epoch %2d  train %.4f  val %.4f\n", e, tl / nb, tr.evaluateMSE(data, nTrain, data.size()));
    }
}
