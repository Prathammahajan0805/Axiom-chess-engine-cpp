#pragma once

#include "board.hpp"
#include "moves.h"

#include <array>
#include <cstdint>
#include <string>

namespace nnue_rt {

constexpr int FEATURES = 40960;
constexpr int L1 = 256;            // accumulator units per perspective
constexpr int DENSE_IN = 2 * L1;   // stm and nstm
constexpr int L2 = 128;            // hidden units
constexpr int STACK_SIZE = 136;    
constexpr float CP_SCALE = 400.0f; // network output * CP_SCALE = centipawns
constexpr int MAX_EVAL_CP = 3000;  // safety clamp stays far away from mate scores

// Quantized (integer) inference, see evaluation_nnue.cpp:
//   accumulator: int16, scale 127 (float 1.0 == 127). The net.bin file stays float; it is quantized when it is loaded.
struct alignas(32) Accumulator {
    int16_t v[2][L1];              // color and it accm
};

struct Stack {
    std::array<Accumulator, STACK_SIZE> acc;
};

// true only if a network is loaded AND the UseNNUE option is on written only while no search is running
extern bool g_active;
inline bool active() { return g_active; }
bool loadFile(const std::string& path, std::string& message);
const std::string& startupMessage();
const std::string& loadedPath();                                 // path of the loaded net empty if none
bool autoLoad(const char* argv0);
void setEnabled(bool on);
bool isLoaded();
bool isEnabled();

// per search
void refreshRoot(Stack& s, const Board& board);                          
void push(Stack& s, const Board& afterMove, const Move& move, int rootPly); //after make make
void pushNull(Stack& s, const Board& afterNull, int rootPly);             // make null move
int evaluate(const Stack& s, const Board& board, int rootPly);            // main evaluate func

// helpers
void refreshAccumulator(Accumulator& a, const Board& board);              // both perspectives from scratch
float forwardCp(const Accumulator& a, int sideToMove);                    // unclamped unrounded in cp (from the quantized net)
const char* kernelName();                                                 // "avx2" or "scalar": which code path was compiled in

}  // namespace nnue_rt