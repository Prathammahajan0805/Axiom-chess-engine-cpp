#include "TT.h"

#include <algorithm>
#include <cstdint>

TTCluster* TT_Table = nullptr;
uint64_t TT_CLUSTER_COUNT = 0;
static std::atomic<uint8_t> TT_GENERATION{0};


// data layout: move 0-27 | score 28-43 | depth 44-51 | flag+1 52-53 | generation 54-61
static uint64_t pack(Move move, int score, int depth, TTFlag flag, uint8_t generation)
{
    return  static_cast<uint64_t>(move.moveInfo & 0x0FFFFFFF)
          | static_cast<uint64_t>(static_cast<uint16_t>(score)) << 28
          | static_cast<uint64_t>(std::clamp(depth, 0, 255))    << 44
          | static_cast<uint64_t>(flag + 1)                     << 52
          | static_cast<uint64_t>(generation)                   << 54;
}

static Move    unpackMove(uint64_t d)  { return Move{static_cast<uint32_t>(d & 0x0FFFFFFF)}; }
static int     unpackScore(uint64_t d) { return static_cast<int16_t>(d >> 28); }
static int     unpackDepth(uint64_t d) { return (d >> 44) & 0xFF; }
static TTFlag  unpackFlag(uint64_t d)  { return static_cast<TTFlag>(((d >> 52) & 3) - 1); }
static uint8_t unpackGen(uint64_t d)   { return (d >> 54) & 0xFF; }

static void writeEntry(TTEntry& e, uint64_t key, uint64_t data)
{
    e.data.store(data, std::memory_order_relaxed);
    e.check.store(key ^ data, std::memory_order_relaxed);
}

void newTTSearch()
{
    TT_GENERATION.fetch_add(1, std::memory_order_relaxed);
}

static TTCluster& getCluster(uint64_t hash)
{
    return TT_Table[hash & (TT_CLUSTER_COUNT - 1)];
}



void resizeTT(int mb)
{
    // UCI Hash limits.
    mb = std::clamp(mb, 1, 4096);

    const uint64_t bytes = static_cast<uint64_t>(mb) * 1024ULL * 1024ULL;

    // Calculate how many complete clusters fit.
    uint64_t maxClusters = bytes / sizeof(TTCluster);

    if (maxClusters == 0) // guard against a zero-sized table
        maxClusters = 1;

    // we need a poweroftwo cluster count because indexing uses hash masks 

    uint64_t clusterCount = 1;

    while ((clusterCount << 1) <= maxClusters)
        clusterCount <<= 1;

    // Allocate before deleting the old table.
    // This preserves the old table if allocation fails.

    TTCluster* newTable = new TTCluster[clusterCount];

    delete[] TT_Table;

    TT_Table = newTable;
    TT_CLUSTER_COUNT = clusterCount;

    clearTT();
}



bool probe(uint64_t hash, TTData& out)
{
    if (TT_Table == nullptr) return false;

    for (TTEntry& e : getCluster(hash).entries)
    {
        const uint64_t data  = e.data.load(std::memory_order_relaxed);
        const uint64_t check = e.check.load(std::memory_order_relaxed);

        // a torn pair (halves from different writes) fails this test
        if (data != 0 && (check ^ data) == hash)
        {
            out.bestMove = unpackMove(data);
            out.score    = unpackScore(data);
            out.depth    = unpackDepth(data);
            out.flag     = unpackFlag(data);
            return true;
        }
    }
    return false;
}

void store(uint64_t hash, Move bestMove, int depth, int score, TTFlag flag)
{
    if (TT_Table == nullptr) return;

    const uint8_t generation = TT_GENERATION.load(std::memory_order_relaxed);
    TTCluster& cluster = getCluster(hash);

    TTEntry* target = nullptr;
    int weakest = INT32_MAX;

    for (TTEntry& e : cluster.entries)
    {
        const uint64_t data  = e.data.load(std::memory_order_relaxed);
        const uint64_t check = e.check.load(std::memory_order_relaxed);

        if (data != 0 && (check ^ data) == hash)
        {
            // keep a deeper result, but mark it as still in use
            if (unpackDepth(data) > depth)
            {
                writeEntry(e, hash, pack(unpackMove(data), unpackScore(data),
                                         unpackDepth(data), unpackFlag(data), generation));
                return;
            }
            // a node without a best move (fail-low) must not wipe the move already stored for it
            if (bestMove.moveInfo == 0) bestMove = unpackMove(data);
            target = &e;
            break;
        }

        // empty slots first, then the shallowest and oldest
        const uint8_t age = static_cast<uint8_t>(generation - unpackGen(data));
        const int value = data == 0 ? INT32_MIN : unpackDepth(data) - 8 * age;

        if (target == nullptr || value < weakest)
        {
            weakest = value;
            target = &e;
        }
    }

    writeEntry(*target, hash, pack(bestMove, score, depth, flag, generation));
}

// Only call while no search is running.
void clearTT()
{
    if (TT_Table == nullptr) return;

    for (uint64_t i = 0; i < TT_CLUSTER_COUNT; i++)
        for (TTEntry& e : TT_Table[i].entries)
        {
            e.check.store(0, std::memory_order_relaxed);
            e.data.store(0, std::memory_order_relaxed);
        }

    TT_GENERATION.store(0, std::memory_order_relaxed);
}
int hashfull()
{
    if (TT_Table == nullptr) return 0;

    const uint8_t generation = TT_GENERATION.load(std::memory_order_relaxed);
    const uint64_t clusters = std::min<uint64_t>(TT_CLUSTER_COUNT, 250); // 250 clusters x 4 entries = 1000 entries
    int used = 0;
    for (uint64_t i = 0; i < clusters; i++)
        for (const TTEntry& e : TT_Table[i].entries)
        {
            const uint64_t data = e.data.load(std::memory_order_relaxed);
            if (data != 0 && unpackGen(data) == generation) used++;
        }
    return static_cast<int>(used * 1000 / (clusters * CLUSTER_SIZE));
}
