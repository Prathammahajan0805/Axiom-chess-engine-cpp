#pragma once

#include "board.hpp"
#include "evaluation.h"
#include "evaluation_nnue.hpp"
#include "types.h"
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>

constexpr int MAX_PLY = 128;
// monotonic clock in nanoseconds
inline int64_t nowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct SharedState {
    std::atomic<bool> stopSearch{false};
    // when the clock the time limits are measured from started; atomic because `ponderhit` (UCI thread)
    // restarts it while search thread 0 reads it
    std::atomic<int64_t> startNs{0};
    int64_t timeLimitMs   = 0;
    int64_t optimalTimeMs = 0;
    std::atomic<int64_t> softLimitMs{0};
    // nodes searched so far by every thread, published every 2048 nodes, so thread 0 can report the total
    std::array<std::atomic<uint64_t>, 256> nodeCounts{};
    std::atomic<int> activeThreads{1};
    // node limits of the current search (0 = none) for go nodes and go softnodes
    std::atomic<uint64_t> nodeLimit{0};
    std::atomic<uint64_t> softNodeLimit{0};
    std::mutex outputMutex;
    bool useSoftLimit = true; // false for movetime
    bool infinite = false;
    std::atomic<bool> isPondering{false};
};

struct SearchThread {
    int id = 0;
    int rootPly = 0; // board.ply at the root of the current search
    Board board;
    PawnHashTable pht; // own instance per thread - eval() takes this by reference, never shared
    nnue_rt::Stack nnueStack; // incrementally updated NNUE accumulators, indexed by board.ply - rootPly

    // killer moves
    std::array<std::array<Move, 2>, 200> killer{};
    // move history
    std::array<std::array<std::array<int, 64>, 64>, 2> historyHeuristic{};
    // continuation history: [prevPiece][prevTo][movedPiece][to]
    std::array<std::array<std::array<std::array<int, 64>, 6>, 64>, 6> contHistory{};
    // (movedPiece%6, to) of the move just played at each ply
    std::array<std::pair<int, int>, 200> moveStack{};
    // pawn correction history
    std::array<std::array<int, 16384>, 2> pawnCorrHist{};
    // capture history: [movedPiece][to][capturedPiece]
    std::array<std::array<std::array<int, 6>, 64>, 6> captureHistory{};
    // counter moves: [prevMovedPiece][prevTo]
    std::array<std::array<Move, 64>, 6> counterMove{};

    // triangular PV table
    std::array<std::array<Move, MAX_PLY>, MAX_PLY> pvTable{};
    std::array<int, MAX_PLY> pvLength{};
    std::array<int, MAX_PLY> evalHistory{};

    uint64_t nodes = 0;

    // time management (only meaningful / used for thread 0's copy)
    int bestMoveStability = 0;
    Move prevBestMove{0};
    std::array<int, MAX_PLY> scoreHistory{};
    uint64_t rootBestMoveNodes = 0;
    uint64_t rootTotalNodes   = 0;
    int rootBestScore       = -32000;
    int rootSecondBestScore = -32000;

    // result of this thread's iterative deepening, read after join()
    Move bestMove{0};
    int lastScore     = 0;
    int completedDepth = 0;
};

// milliseconds since the search clock (re)started
inline int64_t searchElapsedMs(const SharedState &shared) {
    return (nowNs() - shared.startNs.load(std::memory_order_relaxed)) / 1000000;
}

// setup / lifecycle
void initLMR();                                // clears TT etc, call once at engine start / ucinewgame
void initSearchThread(SearchThread &ctx, const Board &board); // per-search state only; keeps learned tables

// entry points used by uci.cpp
void threadLoop(SearchThread &ctx, SharedState &shared, int maxDepth);
SearchThread &pickBestThread(std::vector<SearchThread> &contexts);
uint64_t sumNodes(const std::vector<SearchThread> &contexts);

// misc helpers used elsewhere (uci.cpp move printing etc. stay in uci.cpp)
uint64_t getNodes(const SearchThread &ctx);