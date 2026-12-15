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
#include <memory>
#include <vector>
#if defined(__AVX2__)
#include <immintrin.h>

#if defined(__AVXVNNI__) || (defined(__AVX512VNNI__) && defined(__AVX512VL__))
#define NNUE_VNNI 1
#endif
#endif


namespace nnue_rt {

bool g_active = false;

namespace {

constexpr int QA = 127;
constexpr int MAX_FEATURES_ON = 30;    // non king pieces on the board: the most features one perspective can have

#if defined(__AVX2__)
// acc += sum of 4 neighbouring (u8 x i8) products per 32 bit lane
inline __m256i dotU8I8(__m256i acc, __m256i xu8, __m256i wi8) {
#if defined(NNUE_VNNI) && defined(__AVXVNNI__)
    return _mm256_dpbusd_avx_epi32(acc, xu8, wi8);
#elif defined(NNUE_VNNI)
    return _mm256_dpbusd_epi32(acc, xu8, wi8);
#else
    return _mm256_add_epi32(acc, _mm256_madd_epi16(_mm256_maddubs_epi16(xu8, wi8), _mm256_set1_epi16(1)));
#endif
}
#endif

// array whose first element is 64-byte aligned (vector only guarantees 16) the simd code still uses unaligned
// loads so alignment is a speed matter never a correctness one
template <class T>
struct AlignedArray {
    std::unique_ptr<unsigned char[]> raw;
    T* p = nullptr;
    size_t n = 0;
    void alloc(size_t count) {
        n = count;
        raw.reset(new unsigned char[count * sizeof(T) + 64]());
        const uintptr_t a = reinterpret_cast<uintptr_t>(raw.get());
        p = reinterpret_cast<T*>((a + 63) & ~static_cast<uintptr_t>(63));
    }
};

struct Network {
    AlignedArray<int16_t> ftW;         // FEATURES x L1, scale QA, one contiguous row per feature
    std::array<int16_t, L1> ftB{};
    AlignedArray<int8_t> w1;           // L2 x DENSE_IN per row scale
    std::array<int32_t, L2> b1{};
    std::array<float, L2> rowScale{};  // 1 / (QA * qb_i)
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

inline const int16_t* ftRow(int feature) { 
    return g_net.ftW.p + static_cast<size_t>(feature) * L1; 
}
inline void prefetchRow(const int16_t* r) {
#if defined(__GNUC__)
    for (int t = 0; t < L1 * 2; t += 64) 
        __builtin_prefetch(reinterpret_cast<const char*>(r) + t, 0, 3);
#else
    (void)r;
#endif
}

#if defined(__AVX2__)

inline void updateAccumulator(int16_t* dst, const int16_t* src, const int* add, int nAdd, const int* sub, int nSub) {
    const int16_t* addRow[4];
    const int16_t* subRow[4];
    for (int k = 0; k < nAdd; k++) { 
        addRow[k] = ftRow(add[k]); 
        prefetchRow(addRow[k]); 
    }
    for (int k = 0; k < nSub; k++) { 
        subRow[k] = ftRow(sub[k]); 
        prefetchRow(subRow[k]); 
    }
    for (int j = 0; j < L1; j += 64) {
        __m256i r0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(src + j));
        __m256i r1 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(src + j + 16));
        __m256i r2 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(src + j + 32));
        __m256i r3 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(src + j + 48));
        for (int k = 0; k < nAdd; k++) {
            const int16_t* r = addRow[k] + j;
            r0 = _mm256_add_epi16(r0, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r)));
            r1 = _mm256_add_epi16(r1, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r + 16)));
            r2 = _mm256_add_epi16(r2, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r + 32)));
            r3 = _mm256_add_epi16(r3, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r + 48)));
        }
        for (int k = 0; k < nSub; k++) {
            const int16_t* r = subRow[k] + j;
            r0 = _mm256_sub_epi16(r0, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r)));
            r1 = _mm256_sub_epi16(r1, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r + 16)));
            r2 = _mm256_sub_epi16(r2, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r + 32)));
            r3 = _mm256_sub_epi16(r3, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r + 48)));
        }
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + j), r0);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + j + 16), r1);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + j + 32), r2);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + j + 48), r3);
    }
}

// dst = bias + sum of the rows in idx[0..n)
inline void sumRows(int16_t* dst, const int* idx, int n) {
    const int16_t* row[MAX_FEATURES_ON];
    for (int k = 0; k < n; k++) { row[k] = ftRow(idx[k]); prefetchRow(row[k]); }
    for (int j = 0; j < L1; j += 64) {
        __m256i r0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(g_net.ftB.data() + j));
        __m256i r1 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(g_net.ftB.data() + j + 16));
        __m256i r2 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(g_net.ftB.data() + j + 32));
        __m256i r3 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(g_net.ftB.data() + j + 48));
        for (int k = 0; k < n; k++) {
            const int16_t* r = row[k] + j;
            r0 = _mm256_add_epi16(r0, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r)));
            r1 = _mm256_add_epi16(r1, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r + 16)));
            r2 = _mm256_add_epi16(r2, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r + 32)));
            r3 = _mm256_add_epi16(r3, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r + 48)));
        }
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + j), r0);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + j + 16), r1);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + j + 32), r2);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + j + 48), r3);
    }
}
#else//fallback code if avx2 is unsupported
inline void updateAccumulator(int16_t* dst, const int16_t* src, const int* add, int nAdd, const int* sub, int nSub) {
    for (int j = 0; j < L1; j++) dst[j] = src[j];
    for (int k = 0; k < nAdd; k++) { 
        const int16_t* r = ftRow(add[k]); 
        for (int j = 0; j < L1; j++) 
            dst[j] = static_cast<int16_t>(dst[j] + r[j]); 
    }
    for (int k = 0; k < nSub; k++) { 
        const int16_t* r = ftRow(sub[k]); 
        for (int j = 0; j < L1; j++) 
            dst[j] = static_cast<int16_t>(dst[j] - r[j]); 
    }
}
inline void sumRows(int16_t* dst, const int* idx, int n) {
    for (int j = 0; j < L1; j++) dst[j] = g_net.ftB[j];
    for (int k = 0; k < n; k++) { 
        const int16_t* r = ftRow(idx[k]); 
        for (int j = 0; j < L1; j++) 
            dst[j] = static_cast<int16_t>(dst[j] + r[j]); 
    }
}
#endif

// one perspective from scratch bias + the row of every nonking piece
void refreshPerspective(int16_t* a, const Board& b, int perspective) {
    const int ksq = kingSquare(b, perspective);
    int idx[MAX_FEATURES_ON];
    int n = 0;
    for (int sq = 0; sq < 64; sq++) {
        const Piece p = b.pieceOn[sq];
        if (p == NO_PIECE || p == WK || p == BK) continue;   // kings are not features
        idx[n++] = featureIndex(ksq, p, sq, perspective);
    }
    sumRows(a, idx, n);
}

}  // namespace

//to load our weights (float file -> quantized network)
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

    auto truncated = [&]() { message = path + " is truncated"; return false; };
    auto notFinite = [&]() { message = path + " contains NaN/inf"; return false; };

    Network n;
    n.ftW.alloc(static_cast<size_t>(FEATURES) * L1);
    n.w1.alloc(static_cast<size_t>(L2) * DENSE_IN);

    // feature transformer: converted in blocks of rows, so the 42 MB float table is never held in memory at once
    std::array<float, L1> colMax{};   // largest |weight| per accumulator unit, for the overflow check below
    {
        constexpr int ROWS = 512;
        std::vector<float> block(static_cast<size_t>(ROWS) * L1);
        for (int r0 = 0; r0 < FEATURES; r0 += ROWS) {
            const int rows = std::min(ROWS, FEATURES - r0);
            in.read(reinterpret_cast<char*>(block.data()), static_cast<std::streamsize>(sizeof(float) * rows * L1));
            if (!in) return truncated();
            for (int r = 0; r < rows; r++)
                for (int j = 0; j < L1; j++) {
                    const float w = block[static_cast<size_t>(r) * L1 + j];
                    if (!std::isfinite(w)) return notFinite();
                    colMax[j] = std::max(colMax[j], std::fabs(w));
                    n.ftW.p[static_cast<size_t>(r0 + r) * L1 + j] = static_cast<int16_t>(std::lround(w * QA));
                }
        }
    }
    std::array<float, L1> ftB{};
    in.read(reinterpret_cast<char*>(ftB.data()), sizeof(float) * L1);//get feature transformer biases

    std::vector<float> w1(static_cast<size_t>(L2) * DENSE_IN);
    std::array<float, L2> b1{};
    in.read(reinterpret_cast<char*>(w1.data()), static_cast<std::streamsize>(w1.size() * sizeof(float)));//input layer x hidden layer weights
    in.read(reinterpret_cast<char*>(b1.data()), sizeof(float) * L2);
    in.read(reinterpret_cast<char*>(n.w2.data()), sizeof(float) * L2);
    in.read(reinterpret_cast<char*>(&n.b2), sizeof(float));
    if (!in) return truncated();

    in.peek();
    if (!in.eof()) {
        message = path + " has unexpected extra data"; return false; 
    }

    for (float v : ftB) if (!std::isfinite(v)) return notFinite();
    for (float v : w1) if (!std::isfinite(v)) return notFinite();
    for (float v : b1) if (!std::isfinite(v)) return notFinite();
    for (float v : n.w2) if (!std::isfinite(v)) return notFinite();
    if (!std::isfinite(n.b2)) return notFinite();

    // int16 accumulators must not overflow: worst case is the bias plus the 30 largest weights of one column
    for (int j = 0; j < L1; j++) {
        const float worst = (std::fabs(ftB[j]) + MAX_FEATURES_ON * colMax[j]) * QA;
        if (worst > 32000.0f) {
            message = path + " has weights too large for the int16 accumulator (unit " + std::to_string(j) +
                      "); retrain with smaller weights or lower the quantization scale";
            return false;
        }
        n.ftB[j] = static_cast<int16_t>(std::lround(ftB[j] * QA));
    }

    // dense layer 1 every hidden unit (row) gets its own scale so its largest weight uses the whole int8 range
    for (int i = 0; i < L2; i++) {
        const float* row = w1.data() + static_cast<size_t>(i) * DENSE_IN;
        float mx = 0.0f;
        for (int j = 0; j < DENSE_IN; j++) mx = std::max(mx, std::fabs(row[j]));
        const float qb = mx > 1e-9f ? 127.0f / mx : 1.0f;
        for (int j = 0; j < DENSE_IN; j++)
            n.w1.p[static_cast<size_t>(i) * DENSE_IN + j] = static_cast<int8_t>(std::clamp<long>(std::lround(row[j] * qb), -127, 127));
        n.b1[i] = static_cast<int32_t>(std::lround(static_cast<double>(b1[i]) * QA * qb));
        n.rowScale[i] = 1.0f / (static_cast<float>(QA) * qb);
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
    const Accumulator& par = s.acc[i - 1];

    const int from = getFrom(m);
    const int to = getTo(m);
    const int moved = getMovedPiece(m);
    const int us = moved >= BP ? BLACK : WHITE;
    const bool kingMove = (moved == WK || moved == BK);
    const int promo = getPromotionPiece(m);

    for (int P = 0; P < 2; P++) {
        if (kingMove && P == us) {           // this side king square changed every feature index changes rebuild
            refreshPerspective(cur.v[P], b, P);   // postmove board castling rook and captures already applied
            continue;
        }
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

        updateAccumulator(cur.v[P], par.v[P], add, na, sub, ns);   // copy of the parent and the update in one pass
    }
}

const char* kernelName() {
#if defined(__AVX2__) && defined(NNUE_VNNI)
    return "avx2+vnni";
#elif defined(__AVX2__)
    return "avx2";
#else
    return "scalar";
#endif
}

float forwardCp(const Accumulator& a, int sideToMove) {
    const int16_t* usAcc = a.v[sideToMove];
    const int16_t* themAcc = a.v[sideToMove ^ 1];
    alignas(32) uint8_t x[DENSE_IN];   // clipped ReLU: clamp(acc, 0, 127), side to move first (same order as the trainer)

#if defined(__AVX2__)
    {
        const __m256i hi = _mm256_set1_epi16(QA), zero = _mm256_setzero_si256();
        auto pack = [&](const int16_t* src, uint8_t* out) {
            for (int j = 0; j < L1; j += 32) {
                //basically parallel clipped relu
                const __m256i v0 = _mm256_min_epi16(_mm256_max_epi16(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(src + j)), zero), hi);
                const __m256i v1 = _mm256_min_epi16(_mm256_max_epi16(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(src + j + 16)), zero), hi);
                // packus works inside each 128 bit half, the permute puts the 32 bytes back into natural order
                _mm256_store_si256(reinterpret_cast<__m256i*>(out + j), _mm256_permute4x64_epi64(_mm256_packus_epi16(v0, v1), 0xD8));
            }
        };
        pack(usAcc, x);
        pack(themAcc, x + L1);

        // 4 hidden units at a time: u8 x i8 products summed into int32 lanes (cannot saturate, see QA)
        __m128 acc = _mm_setzero_ps();
        for (int i = 0; i < L2; i += 4) {
            __m256i a0 = zero, a1 = zero, a2 = zero, a3 = zero;
            const int8_t* w0 = g_net.w1.p + static_cast<size_t>(i) * DENSE_IN;
            const int8_t* w1 = w0 + DENSE_IN;
            const int8_t* w2 = w1 + DENSE_IN;
            const int8_t* w3 = w2 + DENSE_IN;
            for (int j = 0; j < DENSE_IN; j += 32) {
                const __m256i xv = _mm256_load_si256(reinterpret_cast<const __m256i*>(x + j));
                a0 = dotU8I8(a0, xv, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(w0 + j)));
                a1 = dotU8I8(a1, xv, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(w1 + j)));
                a2 = dotU8I8(a2, xv, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(w2 + j)));
                a3 = dotU8I8(a3, xv, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(w3 + j)));
            }
            // horizontal sums of the 4 accumulators -> the 4 hidden pre activations (int32)
            const __m256i s = _mm256_hadd_epi32(_mm256_hadd_epi32(a0, a1), _mm256_hadd_epi32(a2, a3));
            __m128i r = _mm_add_epi32(_mm256_castsi256_si128(s), _mm256_extracti128_si256(s, 1));
            r = _mm_add_epi32(r, _mm_loadu_si128(reinterpret_cast<const __m128i*>(g_net.b1.data() + i)));
            // back to float, ReLU, times the output weights
            __m128 f = _mm_mul_ps(_mm_cvtepi32_ps(r), _mm_loadu_ps(g_net.rowScale.data() + i));
            f = _mm_max_ps(f, _mm_setzero_ps());
            acc = _mm_add_ps(acc, _mm_mul_ps(f, _mm_loadu_ps(g_net.w2.data() + i)));
        }
        acc = _mm_hadd_ps(acc, acc);
        acc = _mm_hadd_ps(acc, acc);
        return (_mm_cvtss_f32(acc) + g_net.b2) * CP_SCALE;
    }
#else
    for (int j = 0; j < L1; j++) {
        x[j] = static_cast<uint8_t>(std::clamp<int>(usAcc[j], 0, QA));
        x[L1 + j] = static_cast<uint8_t>(std::clamp<int>(themAcc[j], 0, QA));
    }
    float lane[4] = {0.0f, 0.0f, 0.0f, 0.0f};   // same summation order as the AVX2 code
    for (int i = 0; i < L2; i++) {
        const int8_t* w = g_net.w1.p + static_cast<size_t>(i) * DENSE_IN;
        int32_t sum = g_net.b1[i];
        for (int j = 0; j < DENSE_IN; j++) sum += static_cast<int32_t>(x[j]) * static_cast<int32_t>(w[j]);
        const float f = std::max(0.0f, static_cast<float>(sum) * g_net.rowScale[i]);
        lane[i & 3] += f * g_net.w2[i];
    }
    return (((lane[0] + lane[1]) + (lane[2] + lane[3])) + g_net.b2) * CP_SCALE;
#endif
}

int evaluate(const Stack& s, const Board& b, int rootPly) {
    const int i = b.ply - rootPly;
    assert(i >= 0 && i < STACK_SIZE);

#ifdef NNUE_VERIFY
    {
        Accumulator fresh;
        refreshAccumulator(fresh, b);
        int worst = 0;
        for (int c = 0; c < 2; c++)
            for (int j = 0; j < L1; j++) worst = std::max(worst, std::abs(fresh.v[c][j] - s.acc[i].v[c][j]));
        if (worst != 0) {   // integer arithmetic: the incremental accumulator must equal the rebuilt one exactly
            std::fprintf(stderr, "NNUE_VERIFY: incremental accumulator differs by %d at ply index %d\n%s\n", worst, i,
                         b.toFEN().c_str());
            std::abort();
        }
    }
#endif

    const int cp = static_cast<int>(std::lround(forwardCp(s.acc[i], b.sideToMove)));
    return std::clamp(cp, -MAX_EVAL_CP, MAX_EVAL_CP);
}

}  // namespace nnue_rt