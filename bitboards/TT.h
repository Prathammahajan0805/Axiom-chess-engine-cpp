#pragma once

#include <cstdint>
#include <atomic>

#include "moves.h"
#include "types.h"

constexpr uint32_t CLUSTER_SIZE = 4;

struct TTEntry {
    std::atomic<uint64_t> check{0}; // key ^ data
    std::atomic<uint64_t> data{0};  // 0 means empty
};

void newTTSearch();

struct alignas(64) TTCluster {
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
// How full the table is, in permille, sampled from the first clusters (entries of older searches do not count)
int hashfull();
void resizeTT(int mb);