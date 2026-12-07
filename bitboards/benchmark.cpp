#include "board.hpp"
#include"perft.h"
#include "TT.h"
#include "search.h"
#include<memory>
#include <cstdint>
#include<chrono>
using namespace std;
void bench(Board& board,int depth){
    auto start = std::chrono::high_resolution_clock::now();
    uint64_t nodes=perftRoot(board, depth);
    auto end = std::chrono::high_resolution_clock::now();
    double seconds = std::chrono::duration<double>(end - start).count();
    double nps = seconds > 0.0 ? (double)nodes / seconds : 0.0;
    cout<<"\n nps = "<<nps;
    cout<<"\nnodes : "<<nodes;
    cout<<"\n";
}
void runSearchBench(int depth) {
    static const char* BENCH_FENS[] = {
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
        "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
        "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1",
        "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1",
        "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8",
        "r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10",
        "2rr2k1/1p2qppp/p1n1pn2/8/3P4/1BN1PN2/PP2QPPP/2RR2K1 w - - 0 14",
        "8/5pk1/4p2p/3pP1pP/3P2P1/4K3/8/8 w - - 0 40"
    };

    Board board; // initializes attacks, magics, zobrist, eval, and LMR tables
    resizeTT(16);
    clearTT();

    auto ctx = make_unique<SearchThread>();
    SharedState shared;
    shared.useSoftLimit = false;
    shared.infinite = false;
    shared.timeLimitMs = 1LL << 40;
    shared.optimalTimeMs = 1LL << 40;

    uint64_t totalNodes = 0;
    auto start = chrono::steady_clock::now();

    for (const char* fen : BENCH_FENS) {
        board.loadFEN(fen);
        newTTSearch();
        shared.stopSearch.store(false);
        shared.startNs.store(nowNs(), memory_order_relaxed);
        shared.nodeCounts[0].store(0, memory_order_relaxed);
        shared.activeThreads.store(1, memory_order_relaxed);

        initSearchThread(*ctx, board);
        threadLoop(*ctx, shared, depth);
        totalNodes += ctx->nodes;
    }

    auto end = chrono::steady_clock::now();
    double secs = chrono::duration<double>(end - start).count();
    uint64_t nps = secs > 0.0 ? static_cast<uint64_t>(totalNodes / secs) : 0;
    cout << totalNodes << " nodes " << nps << " nps\n";
}