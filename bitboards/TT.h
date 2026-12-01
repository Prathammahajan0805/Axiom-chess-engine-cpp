
#pragma once

#include <cstdint>
#include <atomic>

#include "moves.h"
#include "types.h"

constexpr uint32_t CLUSTER_SIZE = 3;

struct TTEntry {
    // Even = unlocked, odd = locked.
    std::atomic<uint64_t> sequence{0};

    std::atomic<uint64_t> key{0};
    std::atomic<uint32_t> bestMove{0};

    std::atomic<int> depth{0};
    std::atomic<int> score{0};

    std::atomic<TTFlag> flag{EXACT};
    std::atomic<bool> isValid{false};
    std::atomic<uint8_t> generation{0};
};
void newTTSearch();

struct TTCluster {
    TTEntry entries[CLUSTER_SIZE];
};

// Local, non-atomic snapshot returned by probe().
struct TTData {
    Move bestMove{};
    int depth = 0;
    int score = 0;
    TTFlag flag{};
};

extern TTCluster* TT_Table;
extern uint64_t TT_CLUSTER_COUNT;

bool probe(uint64_t hash, TTData& out);

void store(
    uint64_t hash,
    Move bestMove,
    int depth,
    int score,
    TTFlag flag
);

void clearTT();
void resizeTT(int mb);
