#include "evaluation_nnue.hpp"
#include <filesystem>
#include "nnue/features.hpp"  

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <vector>


namespace nnue_rt {

bool g_active = false;

namespace {

struct Network {
    std::vector<float> ftW;            
    std::array<float, L1> ftB{};
    std::vector<float> w1;             
    std::array<float, L2> b1{};
    std::array<float, L2> w2{};
    float b2 = 0.0f;
    bool loaded = false;
};

Network g_net;
bool g_enabled = true;                 
std::string g_startupMessage = "NNUE: not initialised";
std::string g_loadedPath;

//a beutiful helper instead of the ugly one
inline int featureIndex(int kingSq, int piece, int sq, int perspective) {
    return nnue::getFeatureIndex(kingSq, static_cast<Piece>(piece), sq, static_cast<Color>(perspective));
}

inline int kingSquare(const Board& b, int perspective) {
    return perspective == WHITE ? b.whiteKingSquare : b.blackKingSquare;
}
//incremental accumulator type shi
inline void applyDelta(float* __restrict a, const int* add, int nAdd, const int* sub, int nSub) {
    const float* W = g_net.ftW.data();//point to the feature transformer

    for (int k = 0; k < nAdd; k++) {
        //get the row of weights associated with that feature
        const float* __restrict r = W + static_cast<size_t>(add[k]) * L1;
        for (int j = 0; j < L1; j++) 
            a[j] += r[j];
    }
    for (int k = 0; k < nSub; k++) {
        const float* __restrict r = W + static_cast<size_t>(sub[k]) * L1;
        for (int j = 0; j < L1; j++) 
            a[j] -= r[j];
    }
}

// one perspective from scratch bias + the row of every nonking piece
void refreshPerspective(float* a, const Board& b, int perspective) {
    std::memcpy(a, g_net.ftB.data(), sizeof(float) * L1);
    const int ksq = kingSquare(b, perspective);
    const float* W = g_net.ftW.data();
    for (int sq = 0; sq < 64; sq++) {
        const Piece p = b.pieceOn[sq];
        if (p == NO_PIECE || p == WK || p == BK) continue;   // kings are not features
        const float* r = W + static_cast<size_t>(featureIndex(ksq, p, sq, perspective)) * L1;
        for (int j = 0; j < L1; j++) a[j] += r[j];
    }
}

}  // namespace

//to load our weights
bool loadFile(const std::string& path, std::string& message) {
    std::ifstream in(path, std::ios::binary);
    if (!in) { 
        message = "cannot open " + path; return false;
    }

    char magic[4];//check our format
    int32_t h[5];
    in.read(magic, 4);
    in.read(reinterpret_cast<char*>(h), sizeof(h));

    if (!in || std::memcmp(magic, "AXNN", 4) != 0) { 
        message = path + " is not an Axiom NNUE file"; return false; 
    }

    if (h[0] != 1 || h[1] != FEATURES || h[2] != L1 || h[3] != DENSE_IN || h[4] != L2) {//error checking
        message = "network shape in " + path + " does not match this build";
        return false;
    }

    Network n;
    n.ftW.resize(static_cast<size_t>(FEATURES) * L1);
    n.w1.resize(static_cast<size_t>(L2) * DENSE_IN);
    in.read(reinterpret_cast<char*>(n.ftW.data()), static_cast<std::streamsize>(n.ftW.size() * sizeof(float)));//get feature trans wieghts
    in.read(reinterpret_cast<char*>(n.ftB.data()), sizeof(float) * L1);//get feature transformer biases
    in.read(reinterpret_cast<char*>(n.w1.data()), static_cast<std::streamsize>(n.w1.size() * sizeof(float)));//get input layerx hidden layer weights
    in.read(reinterpret_cast<char*>(n.b1.data()), sizeof(float) * L2);//get input layerx hidden layer biases
    in.read(reinterpret_cast<char*>(n.w2.data()), sizeof(float) * L2);//get output laye x hidden layer biases
    in.read(reinterpret_cast<char*>(&n.b2), sizeof(float));//get output layer bias

    if (!in) { 
        message = path + " is truncated"; 
        return false; 
    }

    in.peek();
    if (!in.eof()) {
        message = path + " has unexpected extra data"; return false; 
    }

    for (float w : n.ftW) if (!std::isfinite(w)) {
        message = path + " contains NaN/inf";
        return false;
    }
    //load the local network n into global net g
    n.loaded = true;
    g_net = std::move(n);
    g_active = g_enabled;
    g_loadedPath = path;
    message = "NNUE network loaded from " + path;
    return true;
}

void setEnabled(bool on) {
    g_enabled = on;
    g_active = g_net.loaded && g_enabled;
}

const std::string& startupMessage() { 
    return g_startupMessage; 
}
const std::string& loadedPath() { 
    return g_loadedPath; 
}

#ifdef _WIN32//check if we on windows
extern "C" __declspec(dllimport) unsigned long __stdcall GetModuleFileNameA(void*, char*, unsigned long);
#endif

namespace {
// directory that holds the running executable 
std::filesystem::path exeDirectory(const char* argv0) {
    namespace fs = std::filesystem;
    std::error_code ec;
#ifdef _WIN32
    char buf[4096];
    const unsigned long n = GetModuleFileNameA(nullptr, buf, sizeof(buf));
    if (n > 0 && n < sizeof(buf)) return fs::path(std::string(buf, n)).parent_path();
#elif defined(__linux__)
    const fs::path p = fs::read_symlink("/proc/self/exe", ec);
    if (!ec && !p.empty()) return p.parent_path();
#endif
    if (argv0 && *argv0) {
        const fs::path p = fs::absolute(fs::path(argv0), ec);
        if (!ec) return p.parent_path();
    }
    return fs::current_path(ec);
}
}  // namespace

bool autoLoad(const char* argv0) {
    namespace fs = std::filesystem;
    std::error_code ec;
    std::vector<fs::path> candidates;
    candidates.push_back(exeDirectory(argv0) / "net.bin");
    candidates.push_back(fs::current_path(ec) / "net.bin");
    candidates.push_back(exeDirectory(argv0) / "src" / "nnue" / "net.bin");
    for (const fs::path& p : candidates) {
        if (!fs::exists(p, ec)) continue;
        std::string msg;
        if (loadFile(p.string(), msg)) {
            g_startupMessage = msg + " (UseNNUE is on)";
            return true;
        }
        g_startupMessage = "NNUE: found " + p.string() + " but could not use it: " + msg + ". Hand-written evaluation in use.";
        return false;
    }
    g_startupMessage = "NNUE: no net.bin next to " + candidates[0].parent_path().string() +
                       " (or in the working directory). Hand-written evaluation in use. Set EvalFile to use a net.";
    return false;
}

bool isLoaded() { 
    return g_net.loaded; 
}
bool isEnabled() { return g_enabled; }


void refreshAccumulator(Accumulator& a, const Board& board) {
    refreshPerspective(a.v[WHITE], board, WHITE);
    refreshPerspective(a.v[BLACK], board, BLACK);
}

void refreshRoot(Stack& s, const Board& board) {
    refreshAccumulator(s.acc[0], board);
}

void pushNull(Stack& s, const Board& b, int rootPly) {
    const int i = b.ply - rootPly;
    assert(i >= 1 && i < STACK_SIZE);
    s.acc[i] = s.acc[i - 1];   
}

void push(Stack& s, const Board& b, const Move& m, int rootPly) {
    const int i = b.ply - rootPly;
    assert(i >= 1 && i < STACK_SIZE);
    Accumulator& cur = s.acc[i];
    cur = s.acc[i - 1];

    const int from = getFrom(m);
    const int to = getTo(m);
    const int moved = getMovedPiece(m);
    const int us = moved >= BP ? BLACK : WHITE;
    const bool kingMove = (moved == WK || moved == BK);
    const int promo = getPromotionPiece(m);

    for (int P = 0; P < 2; P++) {
        if (kingMove && P == us) continue;   // this side king square changed rebuilt below
        const int ksq = kingSquare(b, P);    // this perspective king did not move

        int add[2], sub[3];
        int na = 0, ns = 0;

        if (!kingMove) {
            sub[ns++] = featureIndex(ksq, moved, from, P);
            add[na++] = featureIndex(ksq, promo != NO_PIECE ? promo : moved, to, P);   // a promotion changes the piece type
        } else if (isCastle(m)) {
            // the king itself is no feature, but the rook that jumps over it is (seen by the other side)
            const int rook = (us == WHITE) ? WR : BR;
            const int rookFrom = (to == from + 2) ? to + 1 : to - 2;
            const int rookTo = (to == from + 2) ? to - 1 : to + 1;
            sub[ns++] = featureIndex(ksq, rook, rookFrom, P);
            add[na++] = featureIndex(ksq, rook, rookTo, P);
        }

        if (isEnPassant(m)) {
            const int pawnSq = (us == WHITE) ? to - 8 : to + 8;   // the captured pawn is not on the destination square
            sub[ns++] = featureIndex(ksq, getCapturedPiece(m), pawnSq, P);
        } else if (isCapture(m)) {
            sub[ns++] = featureIndex(ksq, getCapturedPiece(m), to, P);
        }

        applyDelta(cur.v[P], add, na, sub, ns);
    }

    if (kingMove) refreshPerspective(cur.v[us], b, us);  
}


float forwardCp(const Accumulator& a, int sideToMove) {
    alignas(32) float x[DENSE_IN];
    const float* usAcc = a.v[sideToMove];
    const float* themAcc = a.v[sideToMove ^ 1];
    for (int j = 0; j < L1; j++) {   // clipped ReLU, side to move first (same order as the trainer)
        x[j] = std::min(std::max(usAcc[j], 0.0f), 1.0f);
        x[L1 + j] = std::min(std::max(themAcc[j], 0.0f), 1.0f);
    }


    constexpr int P = 32;
    float out = g_net.b2;
    for (int i = 0; i < L2; i++) {
        const float* w = g_net.w1.data() + static_cast<size_t>(i) * DENSE_IN;
        float part[P] = {};
        for (int j = 0; j < DENSE_IN; j += P)
            for (int k = 0; k < P; k++) part[k] += w[j + k] * x[j + k];
        float z = g_net.b1[i];
        for (int k = 0; k < P; k++) z += part[k];
        out += g_net.w2[i] * (z > 0.0f ? z : 0.0f);
    }
    return out * CP_SCALE;
}

int evaluate(const Stack& s, const Board& b, int rootPly) {
    const int i = b.ply - rootPly;
    assert(i >= 0 && i < STACK_SIZE);

#ifdef NNUE_VERIFY
    {
        Accumulator fresh;
        refreshAccumulator(fresh, b);
        float worst = 0.0f;
        for (int c = 0; c < 2; c++)
            for (int j = 0; j < L1; j++) worst = std::max(worst, std::fabs(fresh.v[c][j] - s.acc[i].v[c][j]));
        if (worst > 1e-3f) {
            std::fprintf(stderr, "NNUE_VERIFY: incremental accumulator differs by %g at ply index %d\n%s\n", worst, i,
                         b.toFEN().c_str());
            std::abort();
        }
    }
#endif

    const int cp = static_cast<int>(std::lround(forwardCp(s.acc[i], b.sideToMove)));
    return std::clamp(cp, -MAX_EVAL_CP, MAX_EVAL_CP);
}

}  // namespace nnue_rt