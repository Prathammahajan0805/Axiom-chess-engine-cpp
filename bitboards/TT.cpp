
#include "TT.h"

#include <algorithm>
#include <cstdint>

TTCluster* TT_Table = nullptr;
uint64_t TT_CLUSTER_COUNT = 0;
static std::atomic<uint8_t> TT_GENERATION{0};


// Acquire exclusive access to one entry.
//
// Even sequence = unlocked.
// Odd sequence  = locked.
//
// This lock is acquired by BOTH readers and writers
// This will prevent shitty concurrent writes basically what you studied similarly in dbms

static uint64_t lockEntry(TTEntry& e)
{
    uint64_t seq = e.sequence.load(std::memory_order_relaxed);

    while (true)
    {
        if (seq & 1)
        {
            seq = e.sequence.load(std::memory_order_relaxed);
            continue;
        }

        if (e.sequence.compare_exchange_weak(
                seq,
                seq + 1,
                std::memory_order_acquire,
                std::memory_order_relaxed))
        {
            return seq;
        }
    }
}


// Release exclusive access.

static void unlockEntry(TTEntry& e, uint64_t seq)
{
    e.sequence.store(seq + 2, std::memory_order_release);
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

    if (maxClusters == 0)//if some bitchy stuff occurs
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
    if (TT_Table == nullptr || TT_CLUSTER_COUNT == 0)
        return false;

    TTCluster& cluster = getCluster(hash);

    // Search every entry in this cluster.
    for (uint32_t i = 0; i < CLUSTER_SIZE; i++)
    {
        TTEntry& e = cluster.entries[i];

        // Readers also acquire the entry lock.
        uint64_t seq = lockEntry(e);

        bool valid = e.isValid.load(std::memory_order_relaxed);
        uint64_t key = e.key.load(std::memory_order_relaxed);

        if (valid && key == hash)
        {
            uint32_t move =
                e.bestMove.load(std::memory_order_relaxed);

            int depth =
                e.depth.load(std::memory_order_relaxed);

            int score =
                e.score.load(std::memory_order_relaxed);

            TTFlag flag =
                e.flag.load(std::memory_order_relaxed);

            // Copy into a local snapshot before unlocking.
            out.bestMove = Move{move};
            out.depth = depth;
            out.score = score;
            out.flag = flag;

            unlockEntry(e, seq);

            return true;
        }

        unlockEntry(e, seq);
    }

    return false;
}


void store(
    uint64_t hash,
    Move bestMove,
    int depth,
    int score,
    TTFlag flag
)
{
    if (TT_Table == nullptr || TT_CLUSTER_COUNT == 0)
        return;

    TTCluster& cluster = getCluster(hash);

    // Lock every entry in a fixed order.
    //
    // This prevents two simultaneous stores from choosing
    // different victims based on inconsistent cluster states.

    uint64_t sequences[CLUSTER_SIZE];

    for (uint32_t i = 0; i < CLUSTER_SIZE; i++)
    {
        sequences[i] = lockEntry(cluster.entries[i]);
    }

    int matchingIndex = -1;
    int emptyIndex = -1;
    int weakestIndex = 0;
    const uint8_t currentGeneration =
    TT_GENERATION.load(std::memory_order_relaxed);

    int weakestScore = INT32_MAX;

    // Inspect the locked cluster.

    for (uint32_t i = 0; i < CLUSTER_SIZE; i++)
    {
        TTEntry& e = cluster.entries[i];

        bool valid = e.isValid.load(std::memory_order_relaxed);

        if (!valid)
        {
            if (emptyIndex == -1)
                emptyIndex = static_cast<int>(i);

            continue;
        }

        uint64_t oldKey =
            e.key.load(std::memory_order_relaxed);

        int oldDepth =
            e.depth.load(std::memory_order_relaxed);

        // Prefer updating an existing entry for this position.
        if (oldKey == hash)
        {
            matchingIndex = static_cast<int>(i);
            break;
        }

        uint8_t entryGeneration =
            e.generation.load(std::memory_order_relaxed);

        uint8_t age =
            currentGeneration - entryGeneration;

        int replacementScore =
            oldDepth - 8 * static_cast<int>(age);

        if (replacementScore < weakestScore)
        {
            weakestScore = replacementScore;
            weakestIndex = static_cast<int>(i);
        }
    }

    int targetIndex;

    if (matchingIndex != -1)
    {
        targetIndex = matchingIndex;
    }
    else if (emptyIndex != -1)
    {
        targetIndex = emptyIndex;
    }
    else
    {
        targetIndex = weakestIndex;
    }

    TTEntry& target = cluster.entries[targetIndex];

    bool oldValid =
        target.isValid.load(std::memory_order_relaxed);

    uint64_t oldKey =
        target.key.load(std::memory_order_relaxed);

    int oldDepth =
        target.depth.load(std::memory_order_relaxed);

    // Preserve a deeper entry for the same position.
    if (oldValid && oldKey == hash && oldDepth > depth)
    {
            target.generation.store(
                currentGeneration,
                std::memory_order_relaxed
            );
        for (int i = CLUSTER_SIZE - 1; i >= 0; i--)
        {
            unlockEntry(
                cluster.entries[i],
                sequences[i]
            );
        }

        return;
    }

    // Write the new entry.
    target.key.store(hash, std::memory_order_relaxed);

    target.bestMove.store(
        bestMove.moveInfo,
        std::memory_order_relaxed
    );

    target.depth.store(depth, std::memory_order_relaxed);
    target.score.store(score, std::memory_order_relaxed);
    target.flag.store(flag, std::memory_order_relaxed);
    target.isValid.store(true, std::memory_order_relaxed);
    target.generation.store(currentGeneration,std::memory_order_relaxed);

    // Unlock in reverse order 
    for (int i = CLUSTER_SIZE - 1; i >= 0; i--)
    {
        unlockEntry(
            cluster.entries[i],
            sequences[i]
        );
    }
}


void clearTT()
{
    if (TT_Table == nullptr)
        return;

    for (uint64_t i = 0; i < TT_CLUSTER_COUNT; i++)
    {
        TTCluster& cluster = TT_Table[i];

        for (uint32_t j = 0; j < CLUSTER_SIZE; j++)
        {
            TTEntry& e = cluster.entries[j];

            uint64_t seq = lockEntry(e);

            e.key.store(0, std::memory_order_relaxed);
            e.bestMove.store(0, std::memory_order_relaxed);
            e.depth.store(0, std::memory_order_relaxed);
            e.score.store(0, std::memory_order_relaxed);
            e.flag.store(EXACT, std::memory_order_relaxed);
            e.isValid.store(false, std::memory_order_relaxed);
            e.generation.store(0, std::memory_order_relaxed);
            unlockEntry(e, seq);
        }
    }
    TT_GENERATION.store(0, std::memory_order_relaxed);
}
